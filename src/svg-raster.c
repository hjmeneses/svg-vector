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
#include "text-shaper.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <thorvg_capi.h>

// Lee un archivo completo como texto (soporta rutas UTF-8 en Windows sin depender de fopen)
static char *read_text_file(const char *path, size_t *out_len)
{
	if (out_len)
		*out_len = 0;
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
				if (out_len)
					*out_len = got;
			}
		}
	}
	fclose(f);
	return buf;
}

static char *parent_dir(const char *path)
{
	const char *sep = strrchr(path, '/');
#ifdef _WIN32
	const char *bsep = strrchr(path, '\\');
	if (bsep && (!sep || bsep > sep))
		sep = bsep;
#endif
	if (!sep || sep == path)
		return NULL;
	size_t n = (size_t)(sep - path);
	char *dir = malloc(n + 1);
	if (dir) {
		memcpy(dir, path, n);
		dir[n] = 0;
	}
	return dir;
}

void svgv_add_font_dir(const char *dir)
{
	svgv_shaper_add_font_dir(dir);
}

size_t svgv_font_count(void)
{
	return svgv_shaper_font_count();
}

/* ------------------------------------------------------------------------- */

bool svgv_init(unsigned threads)
{
	if (tvg_engine_init(threads) != TVG_RESULT_SUCCESS)
		return false;
	svgv_set_text_shaper(svgv_shape_text);
	return true;
}

void svgv_term(void)
{
	svgv_set_text_shaper(NULL);
	tvg_engine_term();
	svgv_shaper_term();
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
		size_t len = 0;
		char *text = read_text_file(source, &len);
		if (!text) {
			tvg_paint_rel(picture);
			return SVGV_ERR_LOAD;
		}
		char *rpath = parent_dir(source);
		r = len > UINT32_MAX ? TVG_RESULT_INVALID_ARGUMENT
				     : tvg_picture_load_data(picture, text, (uint32_t)len, "svg", rpath, true);
		free(rpath);
		free(text);
	} else {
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
