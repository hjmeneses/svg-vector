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

#include "svg-raster.h"
#include "font-index.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <thorvg_capi.h>

/* ------------------------------------------------------------------------- */
/* Fuentes para <text>                                                       */

/*
 * ThorVG busca la fuente de un <text> por el valor exacto de font-family entre las que tenga
 * cargadas, y si no la encuentra usa la primera que haya. No conoce las fuentes del sistema.
 * Por eso, antes de cargar un SVG con texto, se leen sus font-family, se resuelven con el
 * índice de fuentes del sistema y se registran en ThorVG con ese nombre exacto.
 *
 * El registro es global (ThorVG también lo es) y lo comparten todas las fuentes de OBS, que
 * rasterizan en hilos distintos: todo pasa bajo fonts_lock.
 */

#ifdef _WIN32
static SRWLOCK fonts_lock = SRWLOCK_INIT;
#define FONTS_LOCK() AcquireSRWLockExclusive(&fonts_lock)
#define FONTS_UNLOCK() ReleaseSRWLockExclusive(&fonts_lock)
#else
static pthread_mutex_t fonts_lock = PTHREAD_MUTEX_INITIALIZER;
#define FONTS_LOCK() pthread_mutex_lock(&fonts_lock)
#define FONTS_UNLOCK() pthread_mutex_unlock(&fonts_lock)
#endif

struct font_data {
	char *path;
	uint32_t ttc_index;
	uint8_t *data; // ThorVG lo usa sin copiar: vive hasta svgv_term
	size_t size;
};

static struct {
	char **names; // nombres ya registrados en ThorVG
	size_t names_count;
	struct font_data *data;
	size_t data_count;
	bool default_registered;
} fonts;

static bool name_registered(const char *name)
{
	for (size_t i = 0; i < fonts.names_count; i++)
		if (!strcmp(fonts.names[i], name))
			return true;
	return false;
}

static void remember_name(const char *name)
{
	char **names = realloc(fonts.names, (fonts.names_count + 1) * sizeof(*names));
	if (!names)
		return;
	fonts.names = names;
	size_t n = strlen(name) + 1;
	char *copy = malloc(n);
	if (!copy)
		return;
	memcpy(copy, name, n);
	fonts.names[fonts.names_count++] = copy;
}

// Datos de la fuente, leídos una sola vez por archivo y subfuente
static const struct font_data *font_bytes(const struct font_match *m)
{
	for (size_t i = 0; i < fonts.data_count; i++)
		if (fonts.data[i].ttc_index == m->ttc_index && !strcmp(fonts.data[i].path, m->path))
			return fonts.data[i].data ? &fonts.data[i] : NULL;

	struct font_data *arr = realloc(fonts.data, (fonts.data_count + 1) * sizeof(*arr));
	if (!arr)
		return NULL;
	fonts.data = arr;
	struct font_data *fd = &fonts.data[fonts.data_count];
	memset(fd, 0, sizeof(*fd));
	size_t n = strlen(m->path) + 1;
	fd->path = malloc(n);
	if (!fd->path)
		return NULL;
	memcpy(fd->path, m->path, n);
	fd->ttc_index = m->ttc_index;
	fd->data = fonts_read_sfnt(m, &fd->size); // si falla, queda en NULL y no se reintenta
	fonts.data_count++;
	return fd->data ? fd : NULL;
}

// Registra 'name' en ThorVG con la fuente que resuelva la lista 'css_list'
static void register_font(const char *name, const char *css_list)
{
	if (!*name || name_registered(name))
		return;
	remember_name(name); // aunque falle: no reintentar en cada rasterizado

	struct font_match m;
	if (!fonts_resolve_list(css_list, &m))
		return;
	const struct font_data *fd = font_bytes(&m);
	if (!fd || fd->size > UINT32_MAX)
		return;
	const char *mime = memcmp(fd->data, "OTTO", 4) == 0 ? "otf" : "ttf";
	tvg_font_load_data(name, (const char *)fd->data, (uint32_t)fd->size, mime, false);
}

static bool is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Copia [p, p+len) sin espacios al inicio ni al final
static char *dup_trim(const char *p, size_t len)
{
	while (len && is_space(*p)) {
		p++;
		len--;
	}
	while (len && is_space(p[len - 1]))
		len--;
	char *s = malloc(len + 1);
	if (s) {
		memcpy(s, p, len);
		s[len] = 0;
	}
	return s;
}

/*
 * Busca cada font-family del SVG, sea atributo (font-family="...") o CSS (font-family: ...;
 * en style="" o en <style>), y registra el valor tal cual y recortado: así coincide con lo
 * que ThorVG vaya a buscar venga de donde venga.
 */
static void prepare_fonts(const char *svg)
{
	if (!strstr(svg, "<text"))
		return;

	FONTS_LOCK();
	fonts_build();

	// La primera fuente registrada es la que ThorVG usa para <text> sin font-family
	if (!fonts.default_registered) {
		fonts.default_registered = true;
		register_font("sans-serif", "sans-serif");
	}

	for (const char *p = strstr(svg, "font-family"); p; p = strstr(p + 1, "font-family")) {
		const char *q = p + 11;
		while (is_space(*q))
			q++;

		const char *start, *end;
		if (*q == '=') {
			q++;
			while (is_space(*q))
				q++;
			const char quote = *q;
			if (quote != '"' && quote != '\'')
				continue;
			start = q + 1;
			end = strchr(start, quote);
			if (!end)
				continue;
		} else if (*q == ':') {
			start = q + 1;
			end = start;
			while (*end && !strchr(";}<>\n", *end))
				end++;
			// Dentro de style="..." el valor termina en la comilla de cierre del atributo:
			// si un tipo de comilla queda impar, se corta en la última
			for (const char *qc = "\"'"; *qc; qc++) {
				int count = 0;
				const char *last = NULL;
				for (const char *c = start; c < end; c++)
					if (*c == *qc) {
						count++;
						last = c;
					}
				if (count % 2 && last)
					end = last;
			}
		} else {
			continue;
		}

		const size_t len = (size_t)(end - start);
		char *raw = malloc(len + 1);
		char *trimmed = dup_trim(start, len);
		if (raw && trimmed) {
			memcpy(raw, start, len);
			raw[len] = 0;
			register_font(raw, trimmed);
			register_font(trimmed, trimmed);
		}
		free(raw);
		free(trimmed);
	}
	FONTS_UNLOCK();
}

// Lee un archivo completo como texto (para buscar las fuentes de un SVG en disco)
static char *read_text_file(const char *path)
{
#ifdef _WIN32
	int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
	wchar_t *w = n > 0 ? malloc(sizeof(wchar_t) * (size_t)n) : NULL;
	if (!w)
		return NULL;
	MultiByteToWideChar(CP_UTF8, 0, path, -1, w, n);
	FILE *f = _wfopen(w, L"rb");
	free(w);
#else
	FILE *f = fopen(path, "rb");
#endif
	if (!f)
		return NULL;
	char *buf = NULL;
	if (fseek(f, 0, SEEK_END) == 0) {
		long len = ftell(f);
		if (len >= 0 && len < (64L << 20) && fseek(f, 0, SEEK_SET) == 0) {
			buf = malloc((size_t)len + 1);
			if (buf) {
				size_t got = fread(buf, 1, (size_t)len, f);
				buf[got] = 0;
			}
		}
	}
	fclose(f);
	return buf;
}

void svgv_add_font_dir(const char *dir)
{
	FONTS_LOCK();
	fonts_add_dir(dir);
	FONTS_UNLOCK();
}

size_t svgv_font_count(void)
{
	FONTS_LOCK();
	size_t n = fonts_count();
	FONTS_UNLOCK();
	return n;
}

/* ------------------------------------------------------------------------- */

bool svgv_init(unsigned threads)
{
	return tvg_engine_init(threads) == TVG_RESULT_SUCCESS;
}

void svgv_term(void)
{
	tvg_engine_term(); // primero ThorVG: usa los datos de las fuentes sin copiarlos

	FONTS_LOCK();
	for (size_t i = 0; i < fonts.names_count; i++)
		free(fonts.names[i]);
	free(fonts.names);
	for (size_t i = 0; i < fonts.data_count; i++) {
		free(fonts.data[i].path);
		free(fonts.data[i].data);
	}
	free(fonts.data);
	memset(&fonts, 0, sizeof(fonts));
	fonts_free();
	FONTS_UNLOCK();
}

const char *svgv_engine_version(void)
{
	const char *version = NULL;
	if (tvg_engine_version(NULL, NULL, NULL, &version) != TVG_RESULT_SUCCESS || !version)
		return "?";
	return version;
}

static uint32_t to_side(float v)
{
	if (!(v >= 1.0f)) // también atrapa NaN
		return 1;
	if (v >= (float)SVGV_MAX_SIDE)
		return SVGV_MAX_SIDE;
	return (uint32_t)lroundf(v);
}

// Tamaño final (en píxeles, ya con scale) a partir del tamaño propio del SVG
static void output_size_f(enum svgv_fit fit, float nw, float nh, uint32_t width, uint32_t height, float scale,
			  float *ow, float *oh)
{
	switch (fit) {
	case SVGV_FIT_WIDTH:
		*ow = (float)width;
		*oh = (float)width * nh / nw;
		break;
	case SVGV_FIT_HEIGHT:
		*oh = (float)height;
		*ow = (float)height * nw / nh;
		break;
	case SVGV_FIT_STRETCH:
		*ow = (float)width;
		*oh = (float)height;
		break;
	case SVGV_FIT_NATIVE:
	default:
		*ow = nw;
		*oh = nh;
		break;
	}
	*ow *= scale;
	*oh *= scale;

	// Si un lado se pasa del máximo, se reducen los dos para no deformar
	const float limit = (float)SVGV_MAX_SIDE;
	const float over = fmaxf(*ow / limit, *oh / limit);
	if (over > 1.0f) {
		*ow /= over;
		*oh /= over;
	}
}

void svgv_output_size(enum svgv_fit fit, float native_w, float native_h, uint32_t width, uint32_t height, float scale,
		      uint32_t *out_w, uint32_t *out_h)
{
	float fw, fh;
	output_size_f(fit, native_w, native_h, width, height, scale, &fw, &fh);
	*out_w = to_side(fw);
	*out_h = to_side(fh);
}

enum svgv_status svgv_render(const char *source, bool is_file, enum svgv_fit fit, uint32_t width, uint32_t height,
			     float scale, struct svgv_image *out)
{
	memset(out, 0, sizeof(*out));
	if (!source || !*source || !(scale > 0.0f))
		return SVGV_ERR_ARGS;
	if ((fit == SVGV_FIT_WIDTH || fit == SVGV_FIT_STRETCH) && width == 0)
		return SVGV_ERR_ARGS;
	if ((fit == SVGV_FIT_HEIGHT || fit == SVGV_FIT_STRETCH) && height == 0)
		return SVGV_ERR_ARGS;

	Tvg_Paint picture = tvg_picture_new();
	if (!picture)
		return SVGV_ERR_MEMORY;

	Tvg_Result r;
	if (is_file) {
		char *text = read_text_file(source);
		if (text) {
			prepare_fonts(text);
			free(text);
		}
		r = tvg_picture_load(picture, source);
	} else {
		prepare_fonts(source);
		size_t len = strlen(source);
		r = len > UINT32_MAX ? TVG_RESULT_INVALID_ARGUMENT
				     : tvg_picture_load_data(picture, source, (uint32_t)len, "svg", NULL, true);
	}
	if (r != TVG_RESULT_SUCCESS) {
		tvg_paint_rel(picture);
		return SVGV_ERR_LOAD;
	}

	float nw = 0.0f, nh = 0.0f;
	tvg_picture_get_size(picture, &nw, &nh);
	if (!(nw > 0.0f) || !(nh > 0.0f)) {
		tvg_paint_rel(picture);
		return SVGV_ERR_EMPTY;
	}

	uint32_t w, h;
	svgv_output_size(fit, nw, nh, width, height, scale, &w, &h);

	uint32_t *pixels = calloc((size_t)w * h, sizeof(uint32_t));
	if (!pixels) {
		tvg_paint_rel(picture);
		return SVGV_ERR_MEMORY;
	}

	// Escala por eje sobre el tamaño propio: así "estirar" deforma y los demás modos no
	const Tvg_Matrix m = {(float)w / nw, 0.0f, 0.0f, 0.0f, (float)h / nh, 0.0f, 0.0f, 0.0f, 1.0f};
	tvg_paint_set_transform(picture, &m);

	enum svgv_status status = SVGV_OK;
	Tvg_Canvas canvas = tvg_swcanvas_create(TVG_ENGINE_OPTION_DEFAULT);
	if (!canvas) {
		tvg_paint_rel(picture);
		free(pixels);
		return SVGV_ERR_MEMORY;
	}

	// ABGR8888 como entero = bytes R, G, B, A en memoria (little endian), que es GS_RGBA en OBS
	if (tvg_swcanvas_set_target(canvas, pixels, w, w, h, TVG_COLORSPACE_ABGR8888) != TVG_RESULT_SUCCESS ||
	    tvg_canvas_add(canvas, picture) != TVG_RESULT_SUCCESS) {
		tvg_paint_rel(picture);
		status = SVGV_ERR_RENDER;
	} else if (tvg_canvas_draw(canvas, true) != TVG_RESULT_SUCCESS ||
		   tvg_canvas_sync(canvas) != TVG_RESULT_SUCCESS) {
		status = SVGV_ERR_RENDER;
	}
	tvg_canvas_destroy(canvas); // libera también la imagen que se le agregó

	if (status != SVGV_OK) {
		free(pixels);
		return status;
	}

	out->pixels = pixels;
	out->width = w;
	out->height = h;
	out->native_width = nw;
	out->native_height = nh;
	return SVGV_OK;
}

void svgv_image_free(struct svgv_image *img)
{
	if (!img)
		return;
	free(img->pixels);
	memset(img, 0, sizeof(*img));
}

const char *svgv_status_text(enum svgv_status status)
{
	switch (status) {
	case SVGV_OK:
		return "ok";
	case SVGV_ERR_ARGS:
		return "entrada vacía o tamaño en cero";
	case SVGV_ERR_LOAD:
		return "no se pudo leer el SVG";
	case SVGV_ERR_EMPTY:
		return "el SVG no tiene tamaño";
	case SVGV_ERR_MEMORY:
		return "sin memoria";
	case SVGV_ERR_RENDER:
		return "falló el dibujo";
	}
	return "?";
}
