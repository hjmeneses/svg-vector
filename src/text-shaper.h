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
 * Motor de tipografía compleja con HarfBuzz (hb-ot): shaping OpenType (kerning, ligaduras,
 * scripts complejos/RTL), fuentes variables (wght/ital/slnt), CFF/CFF2/CID-keyed, fallback
 * por glifo y extracción directa de contornos vectoriales para ThorVG.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct svgv_path_sink {
	void (*move_to)(void *ctx, float x, float y);
	void (*line_to)(void *ctx, float x, float y);
	void (*cubic_to)(void *ctx, float cx1, float cy1, float cx2, float cy2, float x, float y);
	void (*close)(void *ctx);
	void *ctx;
};

typedef bool (*svgv_text_shaper_fn)(const char *utf8, const char *font_family, float font_size, int font_weight,
				    int font_style, const struct svgv_path_sink *sink, float *out_advance);

// Registrado en ThorVG (definido en tvgSvgBuilder.cpp por patches/thorvg-svg-text.patch)
void svgv_set_text_shaper(svgv_text_shaper_fn fn);

// Implementación principal con HarfBuzz; segura entre hilos.
bool svgv_shape_text(const char *utf8, const char *font_family, float font_size, int font_weight, int font_style,
		     const struct svgv_path_sink *sink, float *out_advance);

// Versión de HarfBuzz, para el log
const char *svgv_shaper_version(void);

// Libera cachés de HarfBuzz e índice de fuentes (llamar en svgv_term)
void svgv_shaper_term(void);

// Acceso serializado al índice de fuentes (usado por svgv_add_font_dir / svgv_font_count)
void svgv_shaper_add_font_dir(const char *dir);
size_t svgv_shaper_font_count(void);

#ifdef __cplusplus
}
#endif
