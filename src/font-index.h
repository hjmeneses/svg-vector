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
 * y del usuario y lee la tabla 'name' de cada .ttf/.otf/.ttc (sin fontconfig, CoreText ni el
 * registro de Windows). No es seguro entre hilos: quien lo use debe serializar las llamadas.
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
};

// Carpeta extra donde buscar (antes de construir el índice). Copia la cadena.
void fonts_add_dir(const char *dir);

// Recorre las carpetas del sistema y las agregadas. Solo trabaja la primera vez.
void fonts_build(void);

// Familias indexadas (nombres distintos)
size_t fonts_count(void);

// Busca una familia por nombre, sin distinguir mayúsculas (ASCII). Prefiere el estilo normal.
bool fonts_find(const char *family, struct font_match *out);

/*
 * Resuelve una lista de CSS como "'Open Sans', Arial, sans-serif": la primera que exista,
 * con los genéricos (sans-serif, serif, monospace, cursive, fantasy, system-ui) traducidos a
 * fuentes comunes de cada sistema. Si nada existe, usa la sans-serif por defecto.
 */
bool fonts_resolve_list(const char *css_list, struct font_match *out);

/*
 * Lee la fuente como un sfnt suelto, listo para ThorVG: de un .ttc saca la subfuente pedida.
 * Devuelve un buffer de malloc (liberar con free) o NULL.
 */
uint8_t *fonts_read_sfnt(const struct font_match *m, size_t *size);

void fonts_free(void);

#ifdef __cplusplus
}
#endif
