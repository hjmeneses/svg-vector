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

#include "text-shaper.h"
#include "font-index.h"

#include <hb-ot.h>
#include <hb.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static SRWLOCK shaper_lock = SRWLOCK_INIT;
#define SHAPER_LOCK() AcquireSRWLockExclusive(&shaper_lock)
#define SHAPER_UNLOCK() ReleaseSRWLockExclusive(&shaper_lock)
#else
#include <pthread.h>
static pthread_mutex_t shaper_lock = PTHREAD_MUTEX_INITIALIZER;
#define SHAPER_LOCK() pthread_mutex_lock(&shaper_lock)
#define SHAPER_UNLOCK() pthread_mutex_unlock(&shaper_lock)
#endif

#define MAX_CHAIN 20
#define SYNTH_OBLIQUE_SLOPE 0.21255656f /* tan(12 deg) */

/* ------------------------------------------------------------------------- */
/* Caché global de blobs y caras inmutables de HarfBuzz                      */

struct blob_entry {
	char *path;
	hb_blob_t *blob; // NULL si falló la lectura (no se reintenta)
};

struct face_entry {
	char *path;
	uint32_t ttc_index;
	hb_face_t *face; // inmutable y seguro entre hilos
};

static struct {
	struct blob_entry *blobs;
	size_t blob_count;
	struct face_entry *faces;
	size_t face_count;
	hb_draw_funcs_t *draw_funcs;
} cache;

static char *dup_str(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = malloc(n);
	if (d)
		memcpy(d, s, n);
	return d;
}

static void free_blob_data(void *ptr)
{
	free(ptr);
}

// Requiere shaper_lock
static hb_blob_t *get_blob_locked(const char *path)
{
	for (size_t i = 0; i < cache.blob_count; i++)
		if (strcmp(cache.blobs[i].path, path) == 0)
			return cache.blobs[i].blob;

	struct blob_entry *arr = realloc(cache.blobs, (cache.blob_count + 1) * sizeof(*arr));
	if (!arr)
		return NULL;
	cache.blobs = arr;

	struct blob_entry *e = &cache.blobs[cache.blob_count];
	e->path = dup_str(path);
	e->blob = NULL;
	if (!e->path)
		return NULL;

	size_t size = 0;
	uint8_t *data = fonts_read_file(path, &size);
	if (data && size <= UINT32_MAX) {
		e->blob = hb_blob_create((const char *)data, (unsigned int)size, HB_MEMORY_MODE_READONLY, data,
					 free_blob_data);
		hb_blob_make_immutable(e->blob);
	} else {
		free(data);
	}
	cache.blob_count++;
	return e->blob;
}

// Devuelve una referencia retenida a hb_face_t inmutable (el llamador hace hb_face_destroy)
static hb_face_t *acquire_face(const char *path, uint32_t ttc_index)
{
	SHAPER_LOCK();
	for (size_t i = 0; i < cache.face_count; i++) {
		if (cache.faces[i].ttc_index == ttc_index && strcmp(cache.faces[i].path, path) == 0) {
			hb_face_t *f = cache.faces[i].face ? hb_face_reference(cache.faces[i].face) : NULL;
			SHAPER_UNLOCK();
			return f;
		}
	}

	hb_blob_t *blob = get_blob_locked(path);
	hb_face_t *face = NULL;
	if (blob) {
		face = hb_face_create(blob, ttc_index);
		if (face == hb_face_get_empty()) {
			hb_face_destroy(face);
			face = NULL;
		} else {
			hb_face_make_immutable(face);
		}
	}

	struct face_entry *arr = realloc(cache.faces, (cache.face_count + 1) * sizeof(*arr));
	if (arr) {
		cache.faces = arr;
		char *p = dup_str(path);
		if (p) {
			cache.faces[cache.face_count].path = p;
			cache.faces[cache.face_count].ttc_index = ttc_index;
			cache.faces[cache.face_count].face = face ? hb_face_reference(face) : NULL;
			cache.face_count++;
		}
	}
	SHAPER_UNLOCK();
	return face;
}

/* ------------------------------------------------------------------------- */
/* Extracción de contornos (hb_draw_funcs_t -> svgv_path_sink)               */

struct draw_ctx {
	const struct svgv_path_sink *sink;
	float ox, oy;
	float scale;
	bool synth_italic;
};

static void xform(const struct draw_ctx *d, float fx, float fy, float *x, float *y)
{
	float lx = fx * d->scale;
	float ly = -fy * d->scale; // eje Y hacia abajo en SVG
	if (d->synth_italic)
		lx += (-ly) * SYNTH_OBLIQUE_SLOPE;
	*x = d->ox + lx;
	*y = d->oy + ly;
}

static void on_move_to(hb_draw_funcs_t *dfuncs, void *draw_data, hb_draw_state_t *st, float to_x, float to_y,
		       void *user_data)
{
	(void)dfuncs;
	(void)st;
	(void)user_data;
	struct draw_ctx *d = draw_data;
	float x, y;
	xform(d, to_x, to_y, &x, &y);
	d->sink->move_to(d->sink->ctx, x, y);
}

static void on_line_to(hb_draw_funcs_t *dfuncs, void *draw_data, hb_draw_state_t *st, float to_x, float to_y,
		       void *user_data)
{
	(void)dfuncs;
	(void)st;
	(void)user_data;
	struct draw_ctx *d = draw_data;
	float x, y;
	xform(d, to_x, to_y, &x, &y);
	d->sink->line_to(d->sink->ctx, x, y);
}

static void on_quadratic_to(hb_draw_funcs_t *dfuncs, void *draw_data, hb_draw_state_t *st, float control_x,
			    float control_y, float to_x, float to_y, void *user_data)
{
	(void)dfuncs;
	(void)user_data;
	struct draw_ctx *d = draw_data;
	float x0, y0, cx, cy, x, y;
	xform(d, st->current_x, st->current_y, &x0, &y0);
	xform(d, control_x, control_y, &cx, &cy);
	xform(d, to_x, to_y, &x, &y);
	// Conversión exacta de Bézier cuadrática a cúbica
	const float c1x = x0 + (2.0f / 3.0f) * (cx - x0);
	const float c1y = y0 + (2.0f / 3.0f) * (cy - y0);
	const float c2x = x + (2.0f / 3.0f) * (cx - x);
	const float c2y = y + (2.0f / 3.0f) * (cy - y);
	d->sink->cubic_to(d->sink->ctx, c1x, c1y, c2x, c2y, x, y);
}

static void on_cubic_to(hb_draw_funcs_t *dfuncs, void *draw_data, hb_draw_state_t *st, float control1_x,
			float control1_y, float control2_x, float control2_y, float to_x, float to_y, void *user_data)
{
	(void)dfuncs;
	(void)st;
	(void)user_data;
	struct draw_ctx *d = draw_data;
	float c1x, c1y, c2x, c2y, x, y;
	xform(d, control1_x, control1_y, &c1x, &c1y);
	xform(d, control2_x, control2_y, &c2x, &c2y);
	xform(d, to_x, to_y, &x, &y);
	d->sink->cubic_to(d->sink->ctx, c1x, c1y, c2x, c2y, x, y);
}

static void on_close_path(hb_draw_funcs_t *dfuncs, void *draw_data, hb_draw_state_t *st, void *user_data)
{
	(void)dfuncs;
	(void)st;
	(void)user_data;
	struct draw_ctx *d = draw_data;
	d->sink->close(d->sink->ctx);
}

static hb_draw_funcs_t *get_draw_funcs(void)
{
	SHAPER_LOCK();
	if (!cache.draw_funcs) {
		hb_draw_funcs_t *df = hb_draw_funcs_create();
		hb_draw_funcs_set_move_to_func(df, on_move_to, NULL, NULL);
		hb_draw_funcs_set_line_to_func(df, on_line_to, NULL, NULL);
		hb_draw_funcs_set_quadratic_to_func(df, on_quadratic_to, NULL, NULL);
		hb_draw_funcs_set_cubic_to_func(df, on_cubic_to, NULL, NULL);
		hb_draw_funcs_set_close_path_func(df, on_close_path, NULL, NULL);
		hb_draw_funcs_make_immutable(df);
		cache.draw_funcs = df;
	}
	hb_draw_funcs_t *res = hb_draw_funcs_reference(cache.draw_funcs);
	SHAPER_UNLOCK();
	return res;
}

/* ------------------------------------------------------------------------- */
/* UTF-8 y configuración de fuente variable                                  */

struct cp_item {
	uint32_t cp;
	uint32_t byte_off;
	int font_idx;
	hb_direction_t dir;
};

static size_t decode_utf8(const char *s, size_t len, struct cp_item *out)
{
	size_t n = 0;
	for (size_t i = 0; i < len;) {
		const uint8_t b0 = (uint8_t)s[i];
		uint32_t cp = 0xFFFD;
		size_t step = 1;
		if (b0 < 0x80) {
			cp = b0;
		} else if ((b0 & 0xE0) == 0xC0 && i + 1 < len) {
			cp = ((uint32_t)(b0 & 0x1F) << 6) | ((uint8_t)s[i + 1] & 0x3F);
			step = 2;
		} else if ((b0 & 0xF0) == 0xE0 && i + 2 < len) {
			cp = ((uint32_t)(b0 & 0x0F) << 12) | ((uint32_t)((uint8_t)s[i + 1] & 0x3F) << 6) |
			     ((uint8_t)s[i + 2] & 0x3F);
			step = 3;
		} else if ((b0 & 0xF8) == 0xF0 && i + 3 < len) {
			cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint32_t)((uint8_t)s[i + 1] & 0x3F) << 12) |
			     ((uint32_t)((uint8_t)s[i + 2] & 0x3F) << 6) | ((uint8_t)s[i + 3] & 0x3F);
			step = 4;
		}
		if (out) {
			out[n].cp = cp;
			out[n].byte_off = (uint32_t)i;
			out[n].font_idx = 0;
			out[n].dir = HB_DIRECTION_INVALID;
		}
		n++;
		i += step;
	}
	return n;
}

struct run_font {
	struct font_match match;
	hb_face_t *face;
	hb_font_t *font;
	float scale;
	bool synth_italic;
	bool tried;
};

static bool ensure_run_font(struct run_font *rf, float font_size, int req_weight, bool req_italic)
{
	if (rf->tried)
		return rf->font != NULL;
	rf->tried = true;

	rf->face = acquire_face(rf->match.path, rf->match.ttc_index);
	if (!rf->face)
		return false;

	rf->font = hb_font_create(rf->face);
	if (!rf->font) {
		hb_face_destroy(rf->face);
		rf->face = NULL;
		return false;
	}
	hb_ot_font_set_funcs(rf->font);

	bool has_italic_axis = false;
	if (rf->match.variable && hb_ot_var_has_data(rf->face)) {
		hb_variation_t vars[3];
		unsigned int nvars = 0;
		hb_ot_var_axis_info_t info;

		if (hb_ot_var_find_axis_info(rf->face, HB_TAG('w', 'g', 'h', 't'), &info)) {
			float v = (float)req_weight;
			if (v < info.min_value)
				v = info.min_value;
			if (v > info.max_value)
				v = info.max_value;
			vars[nvars].tag = HB_TAG('w', 'g', 'h', 't');
			vars[nvars].value = v;
			nvars++;
		}
		if (req_italic && !rf->match.italic) {
			if (hb_ot_var_find_axis_info(rf->face, HB_TAG('i', 't', 'a', 'l'), &info)) {
				vars[nvars].tag = HB_TAG('i', 't', 'a', 'l');
				vars[nvars].value = info.max_value;
				nvars++;
				has_italic_axis = true;
			} else if (hb_ot_var_find_axis_info(rf->face, HB_TAG('s', 'l', 'n', 't'), &info)) {
				float v = -12.0f;
				if (v < info.min_value)
					v = info.min_value;
				if (v > info.max_value)
					v = info.max_value;
				vars[nvars].tag = HB_TAG('s', 'l', 'n', 't');
				vars[nvars].value = v;
				nvars++;
				has_italic_axis = true;
			}
		}
		if (nvars > 0)
			hb_font_set_variations(rf->font, vars, nvars);
	}

	unsigned int upem = hb_face_get_upem(rf->face);
	if (!upem)
		upem = 1000;
	rf->scale = font_size / (float)upem;
	rf->synth_italic = req_italic && !rf->match.italic && !has_italic_axis;
	return true;
}

static bool is_combining_or_format(hb_unicode_funcs_t *uf, uint32_t cp)
{
	hb_unicode_general_category_t cat = hb_unicode_general_category(uf, cp);
	return cat == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
	       cat == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
	       cat == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK || cat == HB_UNICODE_GENERAL_CATEGORY_FORMAT;
}

static bool font_has_cp(struct run_font *rf, float font_size, int req_weight, bool req_italic, uint32_t cp)
{
	if (!ensure_run_font(rf, font_size, req_weight, req_italic))
		return false;
	hb_codepoint_t gid = 0;
	return hb_font_get_nominal_glyph(rf->font, cp, &gid) && gid != 0;
}

/* ------------------------------------------------------------------------- */
/* API pública                                                               */

bool svgv_shape_text(const char *utf8, const char *font_family, float font_size, int font_weight, int font_style,
		     const struct svgv_path_sink *sink, float *out_advance)
{
	if (out_advance)
		*out_advance = 0.0f;
	if (!utf8 || !*utf8 || !(font_size > 0.0f) || !sink)
		return false;

	if (font_weight < 100)
		font_weight = 400;
	if (font_weight > 900)
		font_weight = 900;
	const bool req_italic = font_style != 0;

	// Resuelve la cadena de fuentes candidatas bajo lock (fonts_* no es thread-safe)
	struct font_match chain[MAX_CHAIN];
	size_t nchain = 0;
	SHAPER_LOCK();
	fonts_build();
	nchain = fonts_resolve_chain(font_family, font_weight, req_italic, chain, MAX_CHAIN);
	SHAPER_UNLOCK();

	if (nchain == 0)
		return false;

	struct run_font rfonts[MAX_CHAIN];
	memset(rfonts, 0, sizeof(rfonts));
	for (size_t i = 0; i < nchain; i++)
		rfonts[i].match = chain[i];

	const size_t utf8_len = strlen(utf8);
	const size_t ncp = decode_utf8(utf8, utf8_len, NULL);
	if (ncp == 0)
		return false;

	struct cp_item *cps = malloc(ncp * sizeof(*cps));
	if (!cps)
		return false;
	decode_utf8(utf8, utf8_len, cps);

	hb_unicode_funcs_t *uf = hb_unicode_funcs_get_default();

	// 1. Asigna fuente por glifo (fallback) y dirección horizontal por script
	int prev_font = 0;
	hb_direction_t base_dir = HB_DIRECTION_LTR;
	for (size_t i = 0; i < ncp; i++) {
		hb_script_t sc = hb_unicode_script(uf, cps[i].cp);
		hb_direction_t d = hb_script_get_horizontal_direction(sc);
		if (d == HB_DIRECTION_RTL || d == HB_DIRECTION_LTR) {
			if (base_dir == HB_DIRECTION_LTR && i == 0)
				base_dir = d;
			cps[i].dir = d;
		} else {
			cps[i].dir = i > 0 ? cps[i - 1].dir : base_dir;
		}

		// Marcas combinadas (diacríticos, ZWJ) se quedan con la fuente de su base
		if (i > 0 && is_combining_or_format(uf, cps[i].cp)) {
			cps[i].font_idx = prev_font;
			continue;
		}
		// Espacios se quedan en el tramo actual si esa fuente los tiene
		if (i > 0 && (cps[i].cp == ' ' || cps[i].cp == '\t') &&
		    font_has_cp(&rfonts[prev_font], font_size, font_weight, req_italic, cps[i].cp)) {
			cps[i].font_idx = prev_font;
			continue;
		}

		int chosen = 0;
		for (size_t k = 0; k < nchain; k++) {
			if (font_has_cp(&rfonts[k], font_size, font_weight, req_italic, cps[i].cp)) {
				chosen = (int)k;
				break;
			}
		}
		cps[i].font_idx = chosen;
		prev_font = chosen;
	}
	// Rellena dirección inicial para caracteres neutrales al principio
	hb_direction_t first_strong = HB_DIRECTION_LTR;
	for (size_t i = 0; i < ncp; i++) {
		hb_direction_t d = hb_script_get_horizontal_direction(hb_unicode_script(uf, cps[i].cp));
		if (d == HB_DIRECTION_RTL || d == HB_DIRECTION_LTR) {
			first_strong = d;
			break;
		}
	}
	for (size_t i = 0; i < ncp; i++) {
		if (cps[i].dir == HB_DIRECTION_INVALID)
			cps[i].dir = first_strong;
	}

	// 2. Agrupa en tramos contiguos por (font_idx, dir), hace shaping y dibuja contornos
	hb_draw_funcs_t *dfuncs = get_draw_funcs();
	float pen_x = 0.0f;
	float pen_y = 0.0f;

	for (size_t start = 0; start < ncp;) {
		size_t end = start + 1;
		while (end < ncp && cps[end].font_idx == cps[start].font_idx && cps[end].dir == cps[start].dir)
			end++;

		struct run_font *rf = &rfonts[cps[start].font_idx];
		if (ensure_run_font(rf, font_size, font_weight, req_italic)) {
			const unsigned int bstart = cps[start].byte_off;
			const unsigned int bend = end < ncp ? cps[end].byte_off : (unsigned int)utf8_len;

			hb_buffer_t *buf = hb_buffer_create();
			hb_buffer_add_utf8(buf, utf8, (int)utf8_len, bstart, (int)(bend - bstart));
			hb_buffer_set_direction(buf, cps[start].dir);
			hb_buffer_guess_segment_properties(buf);
			hb_shape(rf->font, buf, NULL, 0);

			unsigned int count = 0;
			hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &count);
			hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &count);

			for (unsigned int j = 0; j < count; j++) {
				struct draw_ctx d = {
					.sink = sink,
					.ox = pen_x + (float)pos[j].x_offset * rf->scale,
					.oy = pen_y - (float)pos[j].y_offset * rf->scale,
					.scale = rf->scale,
					.synth_italic = rf->synth_italic,
				};
				hb_font_draw_glyph(rf->font, info[j].codepoint, dfuncs, &d);
				pen_x += (float)pos[j].x_advance * rf->scale;
				pen_y -= (float)pos[j].y_advance * rf->scale;
			}
			hb_buffer_destroy(buf);
		}
		start = end;
	}

	hb_draw_funcs_destroy(dfuncs);
	for (size_t i = 0; i < nchain; i++) {
		if (rfonts[i].font)
			hb_font_destroy(rfonts[i].font);
		if (rfonts[i].face)
			hb_face_destroy(rfonts[i].face);
	}
	free(cps);

	if (out_advance)
		*out_advance = pen_x;
	return true;
}

const char *svgv_shaper_version(void)
{
	return hb_version_string();
}

void svgv_shaper_add_font_dir(const char *dir)
{
	SHAPER_LOCK();
	fonts_add_dir(dir);
	SHAPER_UNLOCK();
}

size_t svgv_shaper_font_count(void)
{
	SHAPER_LOCK();
	size_t n = fonts_count();
	SHAPER_UNLOCK();
	return n;
}

void svgv_shaper_term(void)
{
	SHAPER_LOCK();
	if (cache.draw_funcs)
		hb_draw_funcs_destroy(cache.draw_funcs);
	for (size_t i = 0; i < cache.face_count; i++) {
		free(cache.faces[i].path);
		if (cache.faces[i].face)
			hb_face_destroy(cache.faces[i].face);
	}
	free(cache.faces);
	for (size_t i = 0; i < cache.blob_count; i++) {
		free(cache.blobs[i].path);
		if (cache.blobs[i].blob)
			hb_blob_destroy(cache.blobs[i].blob);
	}
	free(cache.blobs);
	memset(&cache, 0, sizeof(cache));
	fonts_free();
	SHAPER_UNLOCK();
}
