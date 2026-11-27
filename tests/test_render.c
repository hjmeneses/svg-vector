/*
 * Pruebas del rasterizado (src/svg-raster.c) sin OBS.
 * Uso: test_render [carpeta_salida]  -> si se da carpeta, guarda cada imagen como .pam
 */

#include "svg-raster.h"
#include "font-index.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static int failures = 0;

#define CHECK(cond, ...)                                     \
	do {                                                 \
		if (!(cond)) {                               \
			fprintf(stderr, "FALLA %s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__);        \
			fputc('\n', stderr);                 \
			failures++;                          \
		}                                            \
	} while (0)

static const char *out_dir = NULL;

// Una "O": anillo con hueco (evenodd), centrado en un lienzo de 100 × 50
static const char *ring_svg =
	"<svg xmlns='http://www.w3.org/2000/svg' width='100' height='50' viewBox='0 0 100 50'>"
	"<path fill='#ff8000' fill-rule='evenodd' d='M50 5 A20 20 0 1 1 49.99 5 Z M50 15 A10 10 0 1 0 50.01 15 Z'/>"
	"</svg>";

// Degradado + medio opaco, para revisar el premultiplicado
static const char *gradient_svg =
	"<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>"
	"<defs><linearGradient id='g'><stop offset='0' stop-color='#00f'/><stop offset='1' stop-color='#f0f'/>"
	"</linearGradient></defs>"
	"<rect width='64' height='64' rx='12' fill='url(#g)'/>"
	"<rect x='16' y='16' width='32' height='32' fill='#fff' fill-opacity='0.5'/>"
	"</svg>";

static uint8_t channel(const struct svgv_image *img, uint32_t x, uint32_t y, int c)
{
	const uint8_t *p = (const uint8_t *)(img->pixels + (size_t)y * img->width + x);
	return p[c];
}

static void save_pam(const struct svgv_image *img, const char *name)
{
	if (!out_dir)
		return;
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s.pam", out_dir, name);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", img->width,
		img->height);
	fwrite(img->pixels, 4, (size_t)img->width * img->height, f);
	fclose(f);
}

static void test_native(void)
{
	struct svgv_image img;
	enum svgv_status st = svgv_render(ring_svg, false, SVGV_FIT_NATIVE, 0, 0, 1.0f, &img);
	CHECK(st == SVGV_OK, "nativo: %s", svgv_status_text(st));
	if (st != SVGV_OK)
		return;
	CHECK(img.width == 100 && img.height == 50, "nativo: %ux%u, esperaba 100x50", img.width, img.height);
	CHECK(img.native_width == 100.0f && img.native_height == 50.0f, "tamaño propio %gx%g", img.native_width,
	      img.native_height);
	// En el anillo (x = 50 + 15) hay tinta opaca; en el hueco (centro) y fuera (esquina), nada
	CHECK(channel(&img, 65, 25, 3) == 255, "anillo: alfa %u", channel(&img, 65, 25, 3));
	CHECK(channel(&img, 65, 25, 0) == 255 && channel(&img, 65, 25, 1) == 128,
	      "anillo: color %u,%u,%u (esperaba naranja, R primero)", channel(&img, 65, 25, 0),
	      channel(&img, 65, 25, 1), channel(&img, 65, 25, 2));
	CHECK(channel(&img, 50, 25, 3) == 0, "hueco: alfa %u", channel(&img, 50, 25, 3));
	CHECK(channel(&img, 2, 2, 3) == 0, "fondo: alfa %u", channel(&img, 2, 2, 3));
	save_pam(&img, "ring-native");
	svgv_image_free(&img);
}

static void test_fit_modes(void)
{
	struct svgv_image img;

	// Por ancho: 400 de ancho -> 200 de alto
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_WIDTH, 400, 0, 1.0f, &img) == SVGV_OK, "por ancho");
	CHECK(img.width == 400 && img.height == 200, "por ancho: %ux%u", img.width, img.height);
	CHECK(channel(&img, 260, 100, 3) == 255 && channel(&img, 200, 100, 3) == 0, "por ancho: anillo/hueco");
	save_pam(&img, "ring-width400");
	svgv_image_free(&img);

	// Por alto: 30 de alto -> 60 de ancho
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_HEIGHT, 0, 30, 1.0f, &img) == SVGV_OK, "por alto");
	CHECK(img.width == 60 && img.height == 30, "por alto: %ux%u", img.width, img.height);
	svgv_image_free(&img);

	// Estirar: 100 × 100 deforma el anillo en óvalo vertical; el hueco sigue al centro
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_STRETCH, 100, 100, 1.0f, &img) == SVGV_OK, "estirar");
	CHECK(img.width == 100 && img.height == 100, "estirar: %ux%u", img.width, img.height);
	CHECK(channel(&img, 50, 50, 3) == 0, "estirar: hueco");
	CHECK(channel(&img, 50, 20, 3) == 255, "estirar: anillo arriba (y = 10 * 2)");
	save_pam(&img, "ring-stretch");
	svgv_image_free(&img);

	// Escala de calidad 2: el doble de píxeles
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_WIDTH, 200, 0, 2.0f, &img) == SVGV_OK, "calidad 2");
	CHECK(img.width == 400 && img.height == 200, "calidad 2: %ux%u", img.width, img.height);
	svgv_image_free(&img);

	// Tope de tamaño: no pasa de SVGV_MAX_SIDE y conserva la proporción
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_WIDTH, 40000, 0, 1.0f, &img) == SVGV_OK, "tope");
	CHECK(img.width == SVGV_MAX_SIDE && img.height == SVGV_MAX_SIDE / 2, "tope: %ux%u", img.width, img.height);
	svgv_image_free(&img);
}

static void test_output_size(void)
{
	// Debe coincidir con lo que rasteriza svgv_render, sin cargar nada
	uint32_t w, h;
	svgv_output_size(SVGV_FIT_WIDTH, 100.0f, 50.0f, 400, 0, 1.0f, &w, &h);
	CHECK(w == 400 && h == 200, "output_size por ancho: %ux%u", w, h);
	svgv_output_size(SVGV_FIT_HEIGHT, 100.0f, 50.0f, 0, 30, 2.0f, &w, &h);
	CHECK(w == 120 && h == 60, "output_size por alto ×2: %ux%u", w, h);
	svgv_output_size(SVGV_FIT_NATIVE, 100.0f, 50.0f, 0, 0, 1.0f, &w, &h);
	CHECK(w == 100 && h == 50, "output_size nativo: %ux%u", w, h);
	svgv_output_size(SVGV_FIT_STRETCH, 100.0f, 50.0f, 7, 9, 1.0f, &w, &h);
	CHECK(w == 7 && h == 9, "output_size estirar: %ux%u", w, h);

	struct svgv_image img;
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_WIDTH, 333, 0, 1.0f, &img) == SVGV_OK, "333");
	svgv_output_size(SVGV_FIT_WIDTH, img.native_width, img.native_height, 333, 0, 1.0f, &w, &h);
	CHECK(w == img.width && h == img.height, "output_size vs render: %ux%u vs %ux%u", w, h, img.width, img.height);
	svgv_image_free(&img);
}

static void test_premultiplied(void)
{
	struct svgv_image img;
	CHECK(svgv_render(gradient_svg, false, SVGV_FIT_NATIVE, 0, 0, 1.0f, &img) == SVGV_OK, "degradado");
	if (!img.pixels)
		return;
	// Ningún canal de color puede superar al alfa si está premultiplicado
	size_t bad = 0;
	for (size_t i = 0; i < (size_t)img.width * img.height; i++) {
		const uint8_t *p = (const uint8_t *)(img.pixels + i);
		if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3])
			bad++;
	}
	CHECK(bad == 0, "premultiplicado: %zu píxeles con color > alfa", bad);
	// Esquina redondeada: el píxel (0,0) queda fuera del rx = 12
	CHECK(channel(&img, 0, 0, 3) == 0, "esquina redondeada: alfa %u", channel(&img, 0, 0, 3));
	// Izquierda azul, derecha magenta
	CHECK(channel(&img, 4, 32, 2) > 200 && channel(&img, 4, 32, 0) < 40, "degradado izquierda");
	CHECK(channel(&img, 59, 32, 0) > 200 && channel(&img, 59, 32, 2) > 200, "degradado derecha");
	save_pam(&img, "gradient");
	svgv_image_free(&img);
}

/* ------------------------------------------------------------------------- */
/* Texto                                                                     */

// Píxeles con tinta de un SVG de 160 × 60; con hash para comparar dos dibujos
static size_t render_ink(const char *svg, uint32_t *hash, const char *save_as)
{
	struct svgv_image img;
	enum svgv_status st = svgv_render(svg, false, SVGV_FIT_NATIVE, 0, 0, 1.0f, &img);
	if (st != SVGV_OK)
		return 0;
	size_t ink = 0;
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < (size_t)img.width * img.height; i++) {
		const uint8_t a = ((const uint8_t *)(img.pixels + i))[3];
		ink += a > 0;
		h = (h ^ a) * 16777619u;
	}
	if (hash)
		*hash = h;
	if (save_as)
		save_pam(&img, save_as);
	svgv_image_free(&img);
	return ink;
}

#define TEXT_SVG(attrs) \
	"<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>" \
	"<text x='4' y='44' font-size='36' fill='#000' " attrs ">Ag&amp;1</text></svg>"

static void test_text(void)
{
	uint32_t h_sans = 0, h_serif = 0, h_mono = 0, h_css = 0;

	size_t ink = render_ink(TEXT_SVG(""), NULL, "text-default");
	CHECK(ink > 300, "texto sin font-family: %zu píxeles con tinta", ink);
	printf("fuentes indexadas: %zu\n", svgv_font_count());
	CHECK(svgv_font_count() > 0, "no se encontró ninguna fuente en el sistema");

	ink = render_ink(TEXT_SVG("font-family='sans-serif'"), &h_sans, "text-sans");
	CHECK(ink > 300, "sans-serif: %zu", ink);
	ink = render_ink(TEXT_SVG("font-family='serif'"), &h_serif, "text-serif");
	CHECK(ink > 300, "serif: %zu", ink);
	ink = render_ink(TEXT_SVG("font-family=\"'Fuente Que No Existe', monospace\""), &h_mono, "text-mono");
	CHECK(ink > 300, "lista con comillas y genérico: %zu", ink);
	CHECK(h_sans != h_serif && h_serif != h_mono && h_sans != h_mono,
	      "sans, serif y monospace se ven iguales: no se está eligiendo la fuente");

	// Una sola fuente desconocida cae en la sans-serif del sistema, no en cualquiera
	uint32_t h_unknown = 0;
	ink = render_ink(TEXT_SVG("font-family='NoExiste'"), &h_unknown, NULL);
	CHECK(ink > 300 && h_unknown == h_sans, "desconocida: %zu píxeles, igual a sans-serif: %d", ink,
	      h_unknown == h_sans);

	// CSS en <style> por clase
	ink = render_ink("<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>"
			 "<style>.t { font-family: monospace; }</style>"
			 "<text class='t' x='4' y='44' font-size='36' fill='#000'>Ag&amp;1</text></svg>",
			 &h_css, NULL);
	CHECK(ink > 300 && h_css == h_mono, "CSS por clase: %zu píxeles, igual a monospace: %d", ink, h_css == h_mono);

	// CSS en style=""
	uint32_t h_style = 0;
	ink = render_ink(TEXT_SVG("style='font-family: serif'"), &h_style, NULL);
	CHECK(ink > 300 && h_style == h_serif, "style=\"\": %zu, igual a serif: %d", ink, h_style == h_serif);

	// Entidades XML en el texto: "&amp;" debe dibujarse como "&", igual que &#x26;
	uint32_t h_ent = 0, h_lit = 0, h_short = 0;
	render_ink(TEXT_SVG("font-family='serif'"), &h_ent, "text-entity"); // contiene &amp;
	render_ink("<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>"
		   "<text x='4' y='44' font-size='36' fill='#000' font-family='serif'>Ag&#x26;1</text></svg>",
		   &h_lit, NULL);
	CHECK(h_ent == h_lit, "&amp; y &#x26; no se dibujan igual: alguna entidad no se decodificó");
	render_ink("<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>"
		   "<text x='4' y='44' font-size='36' fill='#000' font-family='serif'>Ag&amp;amp;1</text></svg>",
		   &h_short, NULL);
	CHECK(h_short != h_ent, "&amp;amp; se dibuja igual que &amp;: se decodificó dos veces");

	// Negritas y cursivas (HarfBuzz + OS/2)
	uint32_t h_bold = 0, h_italic = 0, h_bold_italic = 0;
	size_t ink_norm = render_ink(TEXT_SVG("font-family='sans-serif'"), NULL, NULL);
	size_t ink_bold = render_ink(TEXT_SVG("font-family='sans-serif' font-weight='bold'"), &h_bold, "text-bold");
	size_t ink_italic =
		render_ink(TEXT_SVG("font-family='sans-serif' font-style='italic'"), &h_italic, "text-italic");
	size_t ink_bi = render_ink(TEXT_SVG("font-family='sans-serif' font-weight='700' font-style='italic'"),
				   &h_bold_italic, "text-bold-italic");
	CHECK(ink_bold > ink_norm && h_bold != h_sans, "negrita: tinta %zu vs normal %zu", ink_bold, ink_norm);
	CHECK(ink_italic > 300 && h_italic != h_sans, "cursiva: tinta %zu, distinta de normal", ink_italic);
	CHECK(ink_bi > 300 && h_bold_italic != h_bold && h_bold_italic != h_italic, "negrita cursiva: tinta %zu",
	      ink_bi);

	// Selector CSS por #id (con prioridad sobre clase)
	uint32_t h_id = 0;
	ink = render_ink("<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>"
			 "<style>.c { font-family: serif; } #titulo { font-family: monospace; }</style>"
			 "<text id='titulo' class='c' x='4' y='44' font-size='36' fill='#000'>Ag&amp;1</text></svg>",
			 &h_id, NULL);
	CHECK(ink > 300 && h_id == h_mono, "CSS #id sobre clase: tinta %zu, igual a monospace: %d", ink,
	      h_id == h_mono);

	// Trazo (stroke) en texto: al pasar por Shape, stroke funciona directo
	size_t ink_stroke = render_ink(
		"<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>"
		"<text x='4' y='44' font-size='36' fill='none' stroke='#f00' stroke-width='2'>Ag1</text></svg>",
		NULL, "text-stroke");
	CHECK(ink_stroke > 200, "texto con stroke y fill=none: %zu píxeles", ink_stroke);

	// Fallback por glifo: mezcla de latín + estrella Unicode (U+2605)
	size_t ink_base =
		render_ink("<svg xmlns='http://www.w3.org/2000/svg' width='200' height='60'>"
			   "<text x='4' y='44' font-size='36' fill='#000' font-family='sans-serif'>Hi</text></svg>",
			   NULL, NULL);
	size_t ink_sym = render_ink(
		"<svg xmlns='http://www.w3.org/2000/svg' width='200' height='60'>"
		"<text x='4' y='44' font-size='36' fill='#000' font-family='sans-serif'>Hi \xE2\x98\x85</text></svg>",
		NULL, "text-fallback");
	CHECK(ink_sym > ink_base + 50, "fallback de glifo (★): %zu vs %zu", ink_sym, ink_base);
}

// Colecciones .ttc: solo si el sistema tiene alguna conocida
static void test_ttc(void)
{
	static const char *const candidates[] = {"wenquanyi zen hei", "helvetica",         "cambria",
						 "noto sans cjk jp",  "noto serif cjk jp", NULL};
	for (const char *const *c = candidates; *c; c++) {
		struct font_match m;
		if (!fonts_find(*c, &m) || !strstr(m.path, ".ttc"))
			continue;
		size_t size;
		uint8_t *data = fonts_read_sfnt(&m, &size);
		CHECK(data && size > 12, ".ttc '%s' (%s #%u): no se pudo extraer", *c, m.path, m.ttc_index);
		if (data) {
			const uint32_t v = ((uint32_t)data[0] << 24) | (data[1] << 16) | (data[2] << 8) | data[3];
			CHECK(v == 0x00010000 || v == 0x4F54544F || v == 0x74727565, ".ttc '%s': cabecera %08x", *c, v);
			free(data);
		}
		char svg[512];
		snprintf(svg, sizeof(svg),
			 "<svg xmlns='http://www.w3.org/2000/svg' width='160' height='60'>"
			 "<text x='4' y='44' font-size='36' font-family='%s'>Ag1</text></svg>",
			 *c);
		size_t ink = render_ink(svg, NULL, "text-ttc");
		CHECK(ink > 300, ".ttc '%s': %zu píxeles con tinta", *c, ink);
		printf(".ttc probado: %s (%s #%u)\n", *c, m.path, m.ttc_index);
		return;
	}
	printf(".ttc: ninguna colección conocida en este sistema, se omite\n");
}

static void test_errors(void)
{
	struct svgv_image img;
	CHECK(svgv_render("", false, SVGV_FIT_NATIVE, 0, 0, 1.0f, &img) == SVGV_ERR_ARGS, "vacío");
	CHECK(svgv_render("<svg", false, SVGV_FIT_NATIVE, 0, 0, 1.0f, &img) != SVGV_OK, "XML roto");
	CHECK(img.pixels == NULL, "XML roto: sin buffer");
	CHECK(svgv_render("/no/existe.svg", true, SVGV_FIT_NATIVE, 0, 0, 1.0f, &img) == SVGV_ERR_LOAD,
	      "archivo inexistente");
	CHECK(svgv_render(ring_svg, false, SVGV_FIT_WIDTH, 0, 0, 1.0f, &img) == SVGV_ERR_ARGS, "ancho en cero");
}

static FILE *open_write_utf8(const char *path)
{
#ifdef _WIN32
	int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
	wchar_t *w = n > 0 ? malloc(sizeof(wchar_t) * (size_t)n) : NULL;
	if (!w)
		return NULL;
	MultiByteToWideChar(CP_UTF8, 0, path, -1, w, n);
	FILE *f = _wfopen(w, L"wb");
	free(w);
	return f;
#else
	return fopen(path, "wb");
#endif
}

static void test_file(const char *dir)
{
	if (!dir)
		return;
	static const char *const names[] = {"ring.svg", "dise\xC3\xB1o-\xC3\xA1\xC3\xA9.svg", NULL};
	for (const char *const *n = names; *n; n++) {
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", dir, *n);
		FILE *f = open_write_utf8(path);
		CHECK(f != NULL, "no se pudo crear archivo de prueba: %s", *n);
		if (!f)
			continue;
		fputs(ring_svg, f);
		fclose(f);
		struct svgv_image img;
		enum svgv_status st = svgv_render(path, true, SVGV_FIT_HEIGHT, 0, 100, 1.0f, &img);
		CHECK(st == SVGV_OK, "desde archivo (%s): %s", *n, svgv_status_text(st));
		CHECK(img.width == 200 && img.height == 100, "desde archivo (%s): %ux%u", *n, img.width, img.height);
		svgv_image_free(&img);
	}
}

int main(int argc, char **argv)
{
	if (argc > 1)
		out_dir = argv[1];
	if (!svgv_init(2)) {
		fprintf(stderr, "no arrancó ThorVG\n");
		return 2;
	}
	printf("ThorVG %s\n", svgv_engine_version());

	test_native();
	test_fit_modes();
	test_output_size();
	test_premultiplied();
	test_errors();
	test_text();
	test_ttc();
	test_file(out_dir);

	svgv_term();
	if (failures) {
		fprintf(stderr, "%d fallas\n", failures);
		return 1;
	}
	printf("todo bien\n");
	return 0;
}
