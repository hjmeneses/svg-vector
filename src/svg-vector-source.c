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
 * Andamiaje: el rasterizado corre en update(), en el hilo que la llama. Siguiente paso:
 * pasarlo a un hilo de trabajo para no congelar la interfaz con SVG enormes.
 */

#include <obs-module.h>
#include <util/platform.h>
#include <plugin-support.h>

#include "svg-raster.h"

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

struct svg_vector {
	obs_source_t *source;

	// Lo que se rasterizó la última vez, para no repetir si nada cambió
	int input;
	char *file;
	char *text;
	int fit;
	uint32_t width, height;
	double quality;
	bool loaded_once;

	gs_texture_t *texture;
	uint32_t cx, cy; // tamaño con que se muestra (la textura puede ser mayor por la calidad)
	enum svgv_status last_status;
};

static const char *svgv_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("SvgVector");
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

static void rasterize(struct svg_vector *s)
{
	const bool is_file = s->input == INPUT_FILE;
	const char *src = is_file ? s->file : s->text;

	if (!src || !*src) {
		clear_texture(s);
		s->cx = s->cy = 0;
		s->last_status = SVGV_ERR_ARGS;
		return;
	}

	const float q = (float)s->quality;
	const uint64_t t0 = os_gettime_ns();
	struct svgv_image img;
	enum svgv_status st = svgv_render(src, is_file, (enum svgv_fit)s->fit, s->width, s->height, q, &img);
	s->last_status = st;

	if (st != SVGV_OK) {
		obs_log(LOG_WARNING, "'%s': %s", obs_source_get_name(s->source), svgv_status_text(st));
		clear_texture(s);
		s->cx = s->cy = 0;
		return;
	}

	// Tamaño visible: el de la textura sin la calidad
	s->cx = (uint32_t)(img.width / q + 0.5f);
	s->cy = (uint32_t)(img.height / q + 0.5f);
	if (!s->cx)
		s->cx = 1;
	if (!s->cy)
		s->cy = 1;

	const uint8_t *data = (const uint8_t *)img.pixels;
	obs_enter_graphics();
	if (s->texture && gs_texture_get_width(s->texture) == img.width &&
	    gs_texture_get_height(s->texture) == img.height) {
		gs_texture_set_image(s->texture, data, img.width * 4, false);
	} else {
		if (s->texture)
			gs_texture_destroy(s->texture);
		s->texture = gs_texture_create(img.width, img.height, GS_RGBA, 1, &data, 0);
	}
	obs_leave_graphics();

	obs_log(LOG_DEBUG, "'%s': %ux%u en %.1f ms", obs_source_get_name(s->source), img.width, img.height,
		(double)(os_gettime_ns() - t0) / 1e6);
	svgv_image_free(&img);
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
	const double quality = obs_data_get_double(settings, S_QUALITY);

	bool changed = !s->loaded_once;
	changed |= str_changed(&s->file, obs_data_get_string(settings, S_FILE)) && input == INPUT_FILE;
	changed |= str_changed(&s->text, obs_data_get_string(settings, S_TEXT)) && input == INPUT_TEXT;
	changed |= input != s->input || fit != s->fit || quality != s->quality;
	changed |= (fit == SVGV_FIT_WIDTH || fit == SVGV_FIT_STRETCH) && width != s->width;
	changed |= (fit == SVGV_FIT_HEIGHT || fit == SVGV_FIT_STRETCH) && height != s->height;

	s->input = input;
	s->fit = fit;
	s->width = width;
	s->height = height;
	s->quality = quality > 0.0 ? quality : 1.0;
	s->loaded_once = true;

	if (changed)
		rasterize(s);
}

static void *svgv_create(obs_data_t *settings, obs_source_t *source)
{
	struct svg_vector *s = bzalloc(sizeof(*s));
	s->source = source;
	s->input = -1;
	svgv_update(s, settings);
	return s;
}

static void svgv_destroy(void *data)
{
	struct svg_vector *s = data;
	clear_texture(s);
	bfree(s->file);
	bfree(s->text);
	bfree(s);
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
	if (!s->texture)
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

	if (s && s->loaded_once && s->last_status != SVGV_OK && s->last_status != SVGV_ERR_ARGS)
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
	.video_render = svgv_render_video,
};
