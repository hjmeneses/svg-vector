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
 * Índice de las fuentes instaladas, en C portable: recorre las carpetas de fuentes del sistema
 * y del usuario y lee las tablas 'name', 'OS/2', 'head' y 'fvar' de cada .ttf/.otf/.ttc (sin
 * fontconfig, CoreText ni el registro de Windows). No es seguro entre hilos: quien lo use debe
 * serializar las llamadas.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct font_match {
	const char *path;   // archivo de la fuente (UTF-8)
	uint32_t ttc_index; // subfuente dentro de un .ttc (0 en .ttf/.otf)
	uint16_t weight;    // peso real de la cara elegida (100..900)
	bool italic;        // true si la cara ya es cursiva/oblicua
	bool variable;      // true si tiene tabla fvar (fuente variable)
};

// Carpeta extra donde buscar (antes de construir el índice). Copia la cadena.
void fonts_add_dir(const char *dir);

// Recorre las carpetas del sistema y las agregadas. Solo trabaja la primera vez.
void fonts_build(void);

// Familias indexadas (nombres distintos)
size_t fonts_count(void);

// Busca una familia por nombre, sin distinguir mayúsculas (ASCII), eligiendo el mejor peso/estilo.
bool fonts_find_styled(const char *family, int weight, bool italic, struct font_match *out);

// Busca una familia con peso 400 y estilo normal.
bool fonts_find(const char *family, struct font_match *out);

/*
 * Resuelve una lista de CSS como "'Open Sans', Arial, sans-serif" a una cadena ordenada de fuentes
 * candidatas (para fallback por glifo), añadiendo fuentes de respaldo del sistema al final sin
 * duplicar (path, ttc_index). Devuelve cuántas entradas se escribieron en 'out' (hasta max_out).
 */
size_t fonts_resolve_chain(const char *css_list, int weight, bool italic, struct font_match *out, size_t max_out);

// Primer candidato de la lista CSS (peso 400, normal).
bool fonts_resolve_list(const char *css_list, struct font_match *out);

// Lee el archivo completo en memoria (liberar con free). Útil para hb_blob_create (soporta .ttc).
uint8_t *fonts_read_file(const char *path, size_t *size);

/*
 * Lee la fuente como un sfnt suelto: de un .ttc saca la subfuente pedida.
 * Devuelve un buffer de malloc (liberar con free) o NULL.
 */
uint8_t *fonts_read_sfnt(const struct font_match *m, size_t *size);

void fonts_free(void);

#ifdef __cplusplus
}
#endif
