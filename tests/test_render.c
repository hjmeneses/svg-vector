/*
 * Pruebas del rasterizado (src/svg-raster.c) sin OBS.
 * Uso: test_render [carpeta_salida]  -> si se da carpeta, guarda cada imagen como .pam
 */

#include "svg-raster.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void test_file(const char *dir)
{
	if (!dir)
		return;
	char path[1024];
	snprintf(path, sizeof(path), "%s/ring.svg", dir);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fputs(ring_svg, f);
	fclose(f);
	struct svgv_image img;
	enum svgv_status st = svgv_render(path, true, SVGV_FIT_HEIGHT, 0, 100, 1.0f, &img);
	CHECK(st == SVGV_OK, "desde archivo: %s", svgv_status_text(st));
	CHECK(img.width == 200 && img.height == 100, "desde archivo: %ux%u", img.width, img.height);
	svgv_image_free(&img);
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
	test_file(out_dir);

	svgv_term();
	if (failures) {
		fprintf(stderr, "%d fallas\n", failures);
		return 1;
	}
	printf("todo bien\n");
	return 0;
}
