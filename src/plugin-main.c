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

#include <obs-module.h>
#include <plugin-support.h>

#include "svg-raster.h"
#include "text-shaper.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

extern struct obs_source_info svg_vector_source;

const char *obs_module_description(void)
{
	return obs_module_text("Description");
}

bool obs_module_load(void)
{
	// Sin hilos extra por ahora: cada SVG se rasteriza en el hilo que llama
	if (!svgv_init(0)) {
		obs_log(LOG_ERROR, "no se pudo iniciar ThorVG");
		return false;
	}
	obs_register_source(&svg_vector_source);
	obs_log(LOG_INFO, "plugin loaded successfully (version %s, ThorVG %s, HarfBuzz %s)", PLUGIN_VERSION,
		svgv_engine_version(), svgv_shaper_version());
	return true;
}

void obs_module_unload(void)
{
	svgv_term();
	obs_log(LOG_INFO, "plugin unloaded");
}
