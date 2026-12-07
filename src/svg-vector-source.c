/*
SVG Vector
Copyright (C) 2026 hjmeneses

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

/*
 * Fuente "SVG vectorial": rasteriza el SVG con ThorVG al tamaño exacto en que se muestra
 * (por la calidad elegida) en lugar de guardar una pirámide de texturas.
 *
 * Hilos:
 * - update() corre en el hilo de video (OBS lo difiere al siguiente tick). Solo arma un
 *   trabajo, lo numera y lo encola: no rasteriza ni lee el disco.
 * - El rasterizado corre en una cola de tareas propia de la fuente (un hilo). Si llegan
 *   varios pedidos seguidos (animar el ancho con Move), los viejos se saltan sin trabajar.
 * - video_tick toma el último resultado listo y lo sube a la GPU.
 * - Mientras tanto se sigue mostrando la textura anterior, estirada al tamaño nuevo:
 *   la fuente cambia de tamaño al instante y gana nitidez cuando termina el rasterizado.
 */

#include <obs-module.h>
#include <util/platform.h>
#include <util/task.h>
#include <util/threading.h>
#include <plugin-support.h>

#include "svg-raster.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#define FILE_CHECK_INTERVAL 0.5f

#define S_INPUT "input_type"
#define S_FILE "file"
#define S_TEXT "text"
#define S_FIT "fit"
#define S_WIDTH "width"
#define S_HEIGHT "height"
#define S_QUALITY "quality"
#define S_INFO "info"

enum input_type {
	INPUT_FILE = 0,
	INPUT_TEXT = 1,
};

struct svg_vector;

// Un pedido de rasterizado: copia de todo lo que necesita, porque corre en otro hilo
struct svg_job {
	struct svg_vector *s;
	long generation;
	char *name;
	bool is_file;
	char *source;
	enum svgv_fit fit;
	uint32_t width, height;
	float quality;
};

// Un rasterizado terminado, esperando a que video_tick lo suba
struct svg_result {
	long generation;
	enum svgv_status status;
	struct svgv_image img;
};

struct svg_vector {
	obs_source_t *source;
	os_task_queue_t *queue;

	// Número del último pedido. Un trabajo con otro número ya no sirve y se salta.
	volatile long requested;

	pthread_mutex_t ready_mutex;
	struct svg_result *ready; // protegido por ready_mutex

	// Configuración aplicada (hilo de video)
	int input;
	char *file;
	char *text;
	int fit;
	uint32_t width, height;
	double quality;
	bool loaded_once;

	// Detección de cambios en disco cuando la entrada es archivo
	float check_elapsed;
	bool file_valid;
	uint64_t file_mtime;
	uint64_t file_size;

	// Tamaño propio del SVG actual, conocido tras el primer rasterizado de esa entrada
	long source_generation; // pedido en que cambió la entrada (archivo, texto o tipo)
	float native_w, native_h;

	// Lo que se dibuja (hilo de video)
	gs_texture_t *texture;
	uint32_t cx, cy;           // tamaño visible; la textura puede ser mayor (calidad) o vieja
	volatile long last_status; // enum svgv_status; lo lee la interfaz en get_properties
};

static const char *svgv_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("SvgVector");
}

static void result_free(struct svg_result *res)
{
	if (!res)
		return;
	svgv_image_free(&res->img);
	bfree(res);
}

static void job_free(struct svg_job *job)
{
	bfree(job->name);
	bfree(job->source);
	bfree(job);
}

static void clear_texture(struct svg_vector *s)
{
	if (!s->texture)
		return;
	obs_enter_graphics();
	gs_texture_destroy(s->texture);
	obs_leave_graphics();
	s->texture = NULL;
}

/* ------------------------------------------------------------------------- */
/* Hilo de trabajo                                                           */

static void raster_task(void *param)
{
	struct svg_job *job = param;
	struct svg_vector *s = job->s;

	// Ya hay un pedido más nuevo: no vale la pena rasterizar este
	if (job->generation != os_atomic_load_long(&s->requested)) {
		job_free(job);
		return;
	}

	struct svg_result *res = bzalloc(sizeof(*res));
	res->generation = job->generation;

	const uint64_t t0 = os_gettime_ns();
	res->status =
		svgv_render(job->source, job->is_file, job->fit, job->width, job->height, job->quality, &res->img);
	const double ms = (double)(os_gettime_ns() - t0) / 1e6;

	if (res->status == SVGV_OK)
		obs_log(LOG_DEBUG, "'%s': %ux%u en %.1f ms", job->name, res->img.width, res->img.height, ms);
	else
		obs_log(LOG_WARNING, "'%s': %s", job->name, svgv_status_text(res->status));

	// Deja el resultado; si había otro sin recoger, gana el nuevo
	pthread_mutex_lock(&s->ready_mutex);
	struct svg_result *old = s->ready;
	s->ready = res;
	pthread_mutex_unlock(&s->ready_mutex);

	result_free(old);
	job_free(job);
}

/* ------------------------------------------------------------------------- */
/* Hilo de video                                                             */

// Tamaño visible para la configuración actual, si ya se conoce el tamaño propio del SVG
static bool display_size(const struct svg_vector *s, uint32_t *cx, uint32_t *cy)
{
	if (!(s->native_w > 0.0f) || !(s->native_h > 0.0f))
		return false;
	svgv_output_size((enum svgv_fit)s->fit, s->native_w, s->native_h, s->width, s->height, 1.0f, cx, cy);
	return true;
}

static void apply_result(struct svg_vector *s, struct svg_result *res)
{
	// Resultado de una entrada que ya cambió: mostrarlo sería un SVG que ya no va
	if (res->generation < s->source_generation)
		return;

	const bool latest = res->generation == os_atomic_load_long(&s->requested);

	if (res->status != SVGV_OK) {
		// Un error viejo no tapa a un pedido más nuevo que todavía está en camino
		if (latest) {
			os_atomic_set_long(&s->last_status, res->status);
			clear_texture(s);
			s->cx = s->cy = 0;
		}
		return;
	}

	os_atomic_set_long(&s->last_status, SVGV_OK);
	s->native_w = res->img.native_width;
	s->native_h = res->img.native_height;

	// Tamaño según la configuración de ahora, no la del pedido: si el ancho siguió
	// cambiando, la textura se estira hasta que llegue la siguiente
	display_size(s, &s->cx, &s->cy);

	const uint8_t *data = (const uint8_t *)res->img.pixels;
	obs_enter_graphics();
	if (s->texture && gs_texture_get_width(s->texture) == res->img.width &&
	    gs_texture_get_height(s->texture) == res->img.height) {
		gs_texture_set_image(s->texture, data, res->img.width * 4, false);
	} else {
		if (s->texture)
			gs_texture_destroy(s->texture);
		// Dinámica: al recargar el mismo tamaño se reescribe con gs_texture_set_image, que en
		// Direct3D 11 no hace nada (ni avisa) si la textura se creó estática
		s->texture = gs_texture_create(res->img.width, res->img.height, GS_RGBA, 1, &data, GS_DYNAMIC);
	}
	obs_leave_graphics();
}

static bool file_stamp(const char *path, uint64_t *mtime, uint64_t *size)
{
	*mtime = 0;
	*size = 0;
	if (!path || !*path)
		return false;
#ifdef _WIN32
	int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
	if (n <= 0)
		return false;
	wchar_t *w = bmalloc(sizeof(wchar_t) * (size_t)n);
	MultiByteToWideChar(CP_UTF8, 0, path, -1, w, n);
	WIN32_FILE_ATTRIBUTE_DATA data;
	BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &data);
	bfree(w);
	if (!ok || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
		return false;
	*mtime = ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
	*size = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
	return true;
#else
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return false;
	*mtime = (uint64_t)st.st_mtime;
	*size = (uint64_t)st.st_size;
	return true;
#endif
}

static void enqueue_job(struct svg_vector *s, long generation)
{
	const bool is_file = s->input == INPUT_FILE;
	const char *src = is_file ? s->file : s->text;
	if (!src || !*src)
		return;

	const char *name = obs_source_get_name(s->source);
	struct svg_job *job = bzalloc(sizeof(*job));
	job->s = s;
	job->generation = generation;
	job->name = bstrdup(name ? name : "");
	job->is_file = is_file;
	job->source = bstrdup(src);
	job->fit = (enum svgv_fit)s->fit;
	job->width = s->width;
	job->height = s->height;
	job->quality = (float)s->quality;

	if (!os_task_queue_queue_task(s->queue, raster_task, job))
		job_free(job);
}

static void svgv_tick(void *data, float seconds)
{
	struct svg_vector *s = data;

	pthread_mutex_lock(&s->ready_mutex);
	struct svg_result *res = s->ready;
	s->ready = NULL;
	pthread_mutex_unlock(&s->ready_mutex);

	if (res) {
		apply_result(s, res);
		result_free(res);
	}

	// Recarga automática al modificar el .svg en disco (sin borrar la textura actual mientras tanto)
	if (s->input == INPUT_FILE && s->file && *s->file) {
		s->check_elapsed += seconds;
		if (s->check_elapsed >= FILE_CHECK_INTERVAL) {
			s->check_elapsed = 0.0f;
			uint64_t mt = 0, sz = 0;
			if (file_stamp(s->file, &mt, &sz) &&
			    (!s->file_valid || mt != s->file_mtime || sz != s->file_size)) {
				s->file_valid = true;
				s->file_mtime = mt;
				s->file_size = sz;
				const long generation = os_atomic_inc_long(&s->requested);
				enqueue_job(s, generation);
			}
		}
	}
}

static bool str_changed(char **stored, const char *value)
{
	if (*stored && value && strcmp(*stored, value) == 0)
		return false;
	bfree(*stored);
	*stored = value ? bstrdup(value) : NULL;
	return true;
}

static void svgv_update(void *data, obs_data_t *settings)
{
	struct svg_vector *s = data;

	const int input = (int)obs_data_get_int(settings, S_INPUT);
	const int fit = (int)obs_data_get_int(settings, S_FIT);
	const uint32_t width = (uint32_t)obs_data_get_int(settings, S_WIDTH);
	const uint32_t height = (uint32_t)obs_data_get_int(settings, S_HEIGHT);
	double quality = obs_data_get_double(settings, S_QUALITY);
	if (!(quality > 0.0))
		quality = 1.0;

	const bool file_changed = str_changed(&s->file, obs_data_get_string(settings, S_FILE));
	const bool text_changed = str_changed(&s->text, obs_data_get_string(settings, S_TEXT));
	const bool source_changed = !s->loaded_once || input != s->input || (input == INPUT_FILE && file_changed) ||
				    (input == INPUT_TEXT && text_changed);

	bool changed = source_changed || fit != s->fit || quality != s->quality;
	changed |= (fit == SVGV_FIT_WIDTH || fit == SVGV_FIT_STRETCH) && width != s->width;
	changed |= (fit == SVGV_FIT_HEIGHT || fit == SVGV_FIT_STRETCH) && height != s->height;

	s->input = input;
	s->fit = fit;
	s->width = width;
	s->height = height;
	s->quality = quality;
	s->loaded_once = true;

	if (!changed)
		return;

	const long generation = os_atomic_inc_long(&s->requested);

	if (source_changed) {
		s->source_generation = generation;
		s->native_w = s->native_h = 0.0f;
		clear_texture(s);
		s->cx = s->cy = 0;
	} else {
		// Misma entrada: el tamaño visible cambia ya y la textura actual se estira mientras tanto
		display_size(s, &s->cx, &s->cy);
	}

	const bool is_file = input == INPUT_FILE;
	const char *src = is_file ? s->file : s->text;
	s->check_elapsed = 0.0f;
	s->file_valid = is_file && file_stamp(s->file, &s->file_mtime, &s->file_size);
	if (!src || !*src) {
		// Sin entrada no hay nada que rasterizar; el número nuevo descarta lo que estuviera en camino
		os_atomic_set_long(&s->last_status, SVGV_ERR_ARGS);
		clear_texture(s);
		s->cx = s->cy = 0;
		return;
	}

	enqueue_job(s, generation);
}

static void svgv_destroy(void *data)
{
	struct svg_vector *s = data;

	if (s->queue) {
		// Con un número que ningún trabajo tiene, los pendientes se saltan; la cola los
		// corre todos antes de detenerse, así que no queda memoria colgando
		os_atomic_set_long(&s->requested, -1);
		os_task_queue_destroy(s->queue);
	}
	result_free(s->ready);
	pthread_mutex_destroy(&s->ready_mutex);

	clear_texture(s);
	bfree(s->file);
	bfree(s->text);
	bfree(s);
}

static void *svgv_create(obs_data_t *settings, obs_source_t *source)
{
	struct svg_vector *s = bzalloc(sizeof(*s));
	s->source = source;
	s->input = -1;
	s->last_status = SVGV_ERR_ARGS;

	if (pthread_mutex_init(&s->ready_mutex, NULL) != 0) {
		bfree(s);
		return NULL;
	}
	s->queue = os_task_queue_create();
	if (!s->queue) {
		obs_log(LOG_ERROR, "no se pudo crear el hilo de rasterizado");
		svgv_destroy(s);
		return NULL;
	}

	svgv_update(s, settings);
	return s;
}

static void svgv_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, S_INPUT, INPUT_FILE);
	obs_data_set_default_int(settings, S_FIT, SVGV_FIT_NATIVE);
	obs_data_set_default_int(settings, S_WIDTH, 512);
	obs_data_set_default_int(settings, S_HEIGHT, 512);
	obs_data_set_default_double(settings, S_QUALITY, 1.0);
}

static uint32_t svgv_width(void *data)
{
	return ((struct svg_vector *)data)->cx;
}

static uint32_t svgv_height(void *data)
{
	return ((struct svg_vector *)data)->cy;
}

static void svgv_render_video(void *data, gs_effect_t *effect)
{
	struct svg_vector *s = data;
	if (!s->texture || !s->cx || !s->cy)
		return;

	// Igual que la fuente de imagen de OBS: textura premultiplicada, dibujo en sRGB
	const bool previous = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);

	gs_eparam_t *image = gs_effect_get_param_by_name(effect, "image");
	gs_effect_set_texture_srgb(image, s->texture);
	gs_draw_sprite(s->texture, 0, s->cx, s->cy);

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(previous);
}

static bool input_changed(obs_properties_t *props, obs_property_t *p, obs_data_t *settings)
{
	UNUSED_PARAMETER(p);
	const bool file = obs_data_get_int(settings, S_INPUT) == INPUT_FILE;
	obs_property_set_visible(obs_properties_get(props, S_FILE), file);
	obs_property_set_visible(obs_properties_get(props, S_TEXT), !file);
	return true;
}

static bool fit_changed(obs_properties_t *props, obs_property_t *p, obs_data_t *settings)
{
	UNUSED_PARAMETER(p);
	const int fit = (int)obs_data_get_int(settings, S_FIT);
	obs_property_set_visible(obs_properties_get(props, S_WIDTH), fit == SVGV_FIT_WIDTH || fit == SVGV_FIT_STRETCH);
	obs_property_set_visible(obs_properties_get(props, S_HEIGHT),
				 fit == SVGV_FIT_HEIGHT || fit == SVGV_FIT_STRETCH);
	return true;
}

static obs_properties_t *svgv_properties(void *data)
{
	struct svg_vector *s = data;
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p;

	p = obs_properties_add_list(props, S_INPUT, obs_module_text("Input"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, obs_module_text("Input.File"), INPUT_FILE);
	obs_property_list_add_int(p, obs_module_text("Input.Text"), INPUT_TEXT);
	obs_property_set_modified_callback(p, input_changed);

	obs_properties_add_path(props, S_FILE, obs_module_text("File"), OBS_PATH_FILE, "SVG (*.svg);;", NULL);
	obs_properties_add_text(props, S_TEXT, obs_module_text("Text"), OBS_TEXT_MULTILINE);

	p = obs_properties_add_list(props, S_FIT, obs_module_text("Fit"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, obs_module_text("Fit.Native"), SVGV_FIT_NATIVE);
	obs_property_list_add_int(p, obs_module_text("Fit.Width"), SVGV_FIT_WIDTH);
	obs_property_list_add_int(p, obs_module_text("Fit.Height"), SVGV_FIT_HEIGHT);
	obs_property_list_add_int(p, obs_module_text("Fit.Stretch"), SVGV_FIT_STRETCH);
	obs_property_set_modified_callback(p, fit_changed);

	p = obs_properties_add_int(props, S_WIDTH, obs_module_text("Width"), 1, (int)SVGV_MAX_SIDE, 1);
	obs_property_int_set_suffix(p, " px");
	p = obs_properties_add_int(props, S_HEIGHT, obs_module_text("Height"), 1, (int)SVGV_MAX_SIDE, 1);
	obs_property_int_set_suffix(p, " px");

	p = obs_properties_add_list(props, S_QUALITY, obs_module_text("Quality"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_FLOAT);
	obs_property_list_add_float(p, "1×", 1.0);
	obs_property_list_add_float(p, "2×", 2.0);
	obs_property_list_add_float(p, "4×", 4.0);
	obs_property_set_long_description(p, obs_module_text("Quality.Description"));

	const long status = s ? os_atomic_load_long(&s->last_status) : SVGV_OK;
	if (status != SVGV_OK && status != SVGV_ERR_ARGS)
		obs_properties_add_text(props, S_INFO, obs_module_text("LoadError"), OBS_TEXT_INFO);

	return props;
}

struct obs_source_info svg_vector_source = {
	.id = "svg_vector_source",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB,
	.icon_type = OBS_ICON_TYPE_IMAGE,
	.get_name = svgv_get_name,
	.create = svgv_create,
	.destroy = svgv_destroy,
	.update = svgv_update,
	.get_defaults = svgv_defaults,
	.get_properties = svgv_properties,
	.get_width = svgv_width,
	.get_height = svgv_height,
	.video_tick = svgv_tick,
	.video_render = svgv_render_video,
};
