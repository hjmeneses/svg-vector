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
 * Rasterizado de SVG con ThorVG (motor de CPU) a un buffer RGBA premultiplicado.
 * C puro, sin dependencias de OBS, para poder probarlo por separado.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Lado máximo de la imagen generada: arriba de esto la memoria se dispara (16384² × 4 = 1 GiB)
#define SVGV_MAX_SIDE 16384u

enum svgv_fit {
	SVGV_FIT_NATIVE = 0,  // tamaño propio del SVG (width/height o viewBox)
	SVGV_FIT_WIDTH = 1,   // ancho dado, alto proporcional
	SVGV_FIT_HEIGHT = 2,  // alto dado, ancho proporcional
	SVGV_FIT_STRETCH = 3, // ancho y alto dados, sin conservar la proporción
};

enum svgv_status {
	SVGV_OK = 0,
	SVGV_ERR_ARGS,   // entrada vacía o tamaño en cero
	SVGV_ERR_LOAD,   // ThorVG no pudo leer el SVG (archivo inexistente o XML inválido)
	SVGV_ERR_EMPTY,  // el SVG no tiene tamaño
	SVGV_ERR_MEMORY, // no hubo memoria para el buffer
	SVGV_ERR_RENDER, // falló el dibujo
};

struct svgv_image {
	uint32_t *pixels; // width × height, RGBA en memoria (R primero), alfa premultiplicado
	uint32_t width, height;
	float native_width, native_height; // tamaño propio del SVG, antes de escalar
};

// Una vez por proceso. threads = hilos extra de ThorVG (0 = solo el que llama).
bool svgv_init(unsigned threads);
void svgv_term(void);

/*
 * Fuentes para <text>: se buscan en las carpetas del sistema y del usuario la primera vez que
 * un SVG tiene texto. svgv_add_font_dir agrega una carpeta (antes de ese primer uso).
 */
void svgv_add_font_dir(const char *dir);
size_t svgv_font_count(void); // familias indexadas (0 si todavía no hubo texto)

// Versión de ThorVG, para el log
const char *svgv_engine_version(void);

/*
 * source: ruta al archivo si is_file, o el XML del SVG si no.
 * width/height se usan según fit; scale multiplica el resultado (1 = tal cual, 2 = el doble
 * de píxeles para que aguante un acercamiento en la escena).
 */
enum svgv_status svgv_render(const char *source, bool is_file, enum svgv_fit fit, uint32_t width, uint32_t height,
			     float scale, struct svgv_image *out);

void svgv_image_free(struct svgv_image *img);

/*
 * Tamaño en píxeles que svgv_render daría para un SVG de tamaño propio native_w × native_h,
 * sin rasterizar. Sirve para saber el tamaño visible antes de que termine el rasterizado.
 */
void svgv_output_size(enum svgv_fit fit, float native_w, float native_h, uint32_t width, uint32_t height, float scale,
		      uint32_t *out_w, uint32_t *out_h);

const char *svgv_status_text(enum svgv_status status);

#ifdef __cplusplus
}
#endif
