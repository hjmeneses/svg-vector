/*
 * Prueba de integración con libobs real (no se distribuye): carga el plugin, crea la fuente,
 * la dibuja a una textura y revisa los píxeles. En Linux corre sin pantalla con:
 *   xvfb-run -a ./obs_harness ruta/a/svg-vector.so ruta/a/data [carpeta_salida]
 */

#include <obs.h>
#include <obs-nix-platform.h>
#include <graphics/graphics.h>
#include <util/platform.h>
#include <X11/Xlib.h>

#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, ...)                                              \
	do {                                                          \
		if (!(cond)) {                                        \
			fprintf(stderr, "FALLA %d: ", __LINE__);      \
			fprintf(stderr, __VA_ARGS__);                 \
			fputc('\n', stderr);                          \
			failures++;                                   \
		}                                                     \
	} while (0)

static const char *ring_svg =
	"<svg xmlns='http://www.w3.org/2000/svg' width='100' height='50' viewBox='0 0 100 50'>"
	"<path fill='#ff8000' fill-rule='evenodd' d='M50 5 A20 20 0 1 1 49.99 5 Z M50 15 A10 10 0 1 0 50.01 15 Z'/>"
	"</svg>";

// OBS difiere update() de las fuentes de video al siguiente tick del hilo de video
static void update_and_wait(obs_source_t *src, obs_data_t *s)
{
	obs_source_update(src, s);
	os_sleep_ms(200);
}

// Dibuja la fuente en una textura de su tamaño y la devuelve en memoria (RGBA). w*h*4 bytes.
static uint8_t *capture(obs_source_t *src, uint32_t *w, uint32_t *h)
{
	*w = obs_source_get_width(src);
	*h = obs_source_get_height(src);
	if (!*w || !*h)
		return NULL;

	uint8_t *out = NULL;
	obs_enter_graphics();
	gs_texrender_t *tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (gs_texrender_begin(tr, *w, *h)) {
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, (float)*w, 0.0f, (float)*h, -100.0f, 100.0f);
		obs_source_video_render(src);
		gs_texrender_end(tr);

		gs_stagesurf_t *stage = gs_stagesurface_create(*w, *h, GS_RGBA);
		gs_stage_texture(stage, gs_texrender_get_texture(tr));
		uint8_t *px;
		uint32_t linesize;
		if (gs_stagesurface_map(stage, &px, &linesize)) {
			out = bmalloc((size_t)*w * *h * 4);
			for (uint32_t y = 0; y < *h; y++)
				memcpy(out + (size_t)y * *w * 4, px + (size_t)y * linesize, (size_t)*w * 4);
			gs_stagesurface_unmap(stage);
		}
		gs_stagesurface_destroy(stage);
	}
	gs_texrender_destroy(tr);
	obs_leave_graphics();
	return out;
}

static const uint8_t *at(const uint8_t *px, uint32_t w, uint32_t x, uint32_t y)
{
	return px + ((size_t)y * w + x) * 4;
}

static void save_pam(const char *dir, const char *name, const uint8_t *px, uint32_t w, uint32_t h)
{
	if (!dir || !px)
		return;
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s.pam", dir, name);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
	fwrite(px, 4, (size_t)w * h, f);
	fclose(f);
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "uso: %s plugin.so carpeta_data [salida]\n", argv[0]);
		return 2;
	}
	const char *out_dir = argc > 3 ? argv[3] : NULL;

	Display *dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "sin pantalla X (¿xvfb-run?)\n");
		return 2;
	}
	obs_set_nix_platform(OBS_NIX_PLATFORM_X11_EGL);
	obs_set_nix_platform_display(dpy);

	if (!obs_startup("es-ES", NULL, NULL)) {
		fprintf(stderr, "obs_startup falló\n");
		return 2;
	}
	struct obs_video_info ovi = {
		.graphics_module = "libobs-opengl",
		.fps_num = 30,
		.fps_den = 1,
		.base_width = 640,
		.base_height = 360,
		.output_width = 640,
		.output_height = 360,
		.output_format = VIDEO_FORMAT_RGBA,
		.colorspace = VIDEO_CS_SRGB,
		.range = VIDEO_RANGE_FULL,
		.adapter = 0,
		.gpu_conversion = true,
		.scale_type = OBS_SCALE_BICUBIC,
	};
	int vr = obs_reset_video(&ovi);
	if (vr != OBS_VIDEO_SUCCESS) {
		fprintf(stderr, "obs_reset_video falló: %d\n", vr);
		return 2;
	}

	obs_module_t *mod = NULL;
	int mr = obs_open_module(&mod, argv[1], argv[2]);
	CHECK(mr == MODULE_SUCCESS, "obs_open_module: %d", mr);
	CHECK(mod && obs_init_module(mod), "obs_init_module");
	if (failures)
		goto done;

	// 1. Texto, por ancho 200 -> 200 × 100
	obs_data_t *s = obs_data_create();
	obs_data_set_int(s, "input_type", 1);
	obs_data_set_string(s, "text", ring_svg);
	obs_data_set_int(s, "fit", 1);
	obs_data_set_int(s, "width", 200);
	obs_source_t *src = obs_source_create_private("svg_vector_source", "prueba", s);
	CHECK(src != NULL, "no se creó la fuente");
	if (!src)
		goto done;
	CHECK(strcmp(obs_source_get_display_name("svg_vector_source"), "SVG vectorial") == 0, "nombre: %s",
	      obs_source_get_display_name("svg_vector_source"));

	uint32_t w, h;
	uint8_t *px = capture(src, &w, &h);
	CHECK(w == 200 && h == 100, "tamaño %ux%u", w, h);
	if (px) {
		const uint8_t *ring = at(px, w, 130, 50), *hole = at(px, w, 100, 50), *bg = at(px, w, 5, 5);
		CHECK(ring[3] == 255 && ring[0] == 255 && ring[1] > 100 && ring[1] < 160 && ring[2] == 0,
		      "anillo %u,%u,%u,%u", ring[0], ring[1], ring[2], ring[3]);
		CHECK(hole[3] == 0, "hueco alfa %u", hole[3]);
		CHECK(bg[3] == 0, "fondo alfa %u", bg[3]);
		save_pam(out_dir, "obs-width200", px, w, h);
		bfree(px);
	}

	// 2. Calidad 2×: mismo tamaño visible
	obs_data_set_double(s, "quality", 2.0);
	update_and_wait(src, s);
	px = capture(src, &w, &h);
	CHECK(w == 200 && h == 100, "calidad 2: tamaño %ux%u", w, h);
	if (px) {
		CHECK(at(px, w, 130, 50)[3] == 255 && at(px, w, 100, 50)[3] == 0, "calidad 2: anillo/hueco");
		save_pam(out_dir, "obs-width200-q2", px, w, h);
		bfree(px);
	}

	// 3. Estirar a 120 × 120
	obs_data_set_int(s, "fit", 3);
	obs_data_set_int(s, "width", 120);
	obs_data_set_int(s, "height", 120);
	obs_data_set_double(s, "quality", 1.0);
	update_and_wait(src, s);
	CHECK(obs_source_get_width(src) == 120 && obs_source_get_height(src) == 120, "estirar: %ux%u",
	      obs_source_get_width(src), obs_source_get_height(src));

	// 4. XML roto: la fuente queda en 0 × 0 y las propiedades avisan
	obs_data_set_string(s, "text", "<svg");
	update_and_wait(src, s);
	CHECK(obs_source_get_width(src) == 0, "roto: ancho %u", obs_source_get_width(src));
	obs_properties_t *props = obs_source_properties(src);
	CHECK(obs_properties_get(props, "info") != NULL, "roto: sin aviso en propiedades");
	obs_properties_destroy(props);

	// 5. Vuelve a un SVG válido
	obs_data_set_string(s, "text", ring_svg);
	update_and_wait(src, s);
	CHECK(obs_source_get_width(src) == 120, "recupera: ancho %u", obs_source_get_width(src));

	obs_data_release(s);
	obs_source_release(src);

done:
	obs_shutdown();
	XCloseDisplay(dpy);
	if (failures) {
		fprintf(stderr, "%d fallas\n", failures);
		return 1;
	}
	printf("integración con OBS: todo bien\n");
	return 0;
}
