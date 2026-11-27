# SVG Vector

*An OBS source for SVG files and SVG text, drawn with ThorVG at the exact size it is shown.*

Fuente para **OBS Studio** que dibuja archivos SVG (o XML pegado) con [ThorVG](https://github.com/thorvg/thorvg). En lugar de guardar una pirámide de texturas, rasteriza el SVG al tamaño exacto en que se muestra, con una opción de calidad para que siga nítido si lo agrandas en la escena.

> **Estado: temprano (0.1.0).** Compila en los tres sistemas, carga en OBS y rasteriza en un hilo aparte; faltan los contornos vectoriales para [Light Trace](https://github.com/hjmeneses/light-trace) y el texto. Ver [Pendiente](#pendiente).

*[English below](#english)*

## Propiedades

| Propiedad | Qué hace |
|---|---|
| Entrada | Archivo `.svg` o texto (el XML del SVG pegado) |
| Tamaño | El del SVG, por ancho (alto proporcional), por alto (ancho proporcional) o ancho y alto (estirar) |
| Ancho / Alto | En píxeles, según el modo de tamaño |
| Calidad | 1×, 2× o 4×: rasteriza con más píxeles que el tamaño mostrado |

## Cómo funciona

1. `src/svg-raster.c` (C puro, sin OBS) carga el SVG con la API en C de ThorVG, lo escala con una matriz por eje y lo dibuja con el motor de CPU a un buffer RGBA premultiplicado.
2. `src/svg-vector-source.c` rasteriza en una cola de tareas propia de cada fuente (`os_task_queue`), nunca en el hilo de video. Cada pedido lleva un número; si llegan varios seguidos (animar el ancho con Move), los viejos se saltan sin trabajar.
3. En `video_tick` toma el último resultado listo y lo sube a una textura `GS_RGBA`, que dibuja igual que la fuente de imagen de OBS: alfa premultiplicado y sRGB.
4. Al cambiar solo el tamaño, la fuente adopta el tamaño nuevo de inmediato estirando la textura anterior, y gana nitidez cuando termina el rasterizado. Si cambia el SVG, no se muestra el anterior.
5. Solo vuelve a rasterizar si cambió la entrada, el modo, el tamaño que aplica o la calidad.

Con un SVG pesado (1500 curvas con degradados, 100–400 ms por rasterizado) y una animación de ancho a 30 fps, el arnés de integración mide 0 frames perdidos; rasterizando en el hilo de video se perdían 65 de 156.

ThorVG va como submódulo en `deps/thorvg` (fijado en v1.1.0) y se compila desde CMake con `cmake/thorvg.cmake`: solo el motor de CPU, el cargador SVG y la API en C. No hace falta meson.

## Compilar

```sh
git clone --recursive https://github.com/hjmeneses/svg-vector
# o, si ya lo clonaste: git submodule update --init --recursive
```

Igual que la [plantilla oficial de plugins de OBS](https://github.com/obsproject/obs-plugintemplate): `cmake --preset windows-x64` y `cmake --build build_x64 --config RelWithDebInfo`.

### Pruebas

Las del rasterizado no necesitan OBS:

```sh
cmake -S tests -B build_tests && cmake --build build_tests && ctest --test-dir build_tests
```

`tests/obs_harness.c` es una prueba de integración con libobs real (carga el plugin, crea la fuente, la dibuja a una textura y revisa los píxeles). En Linux corre sin pantalla:

```sh
gcc -std=gnu17 -o obs_harness tests/obs_harness.c -I/usr/include/obs -lobs -lX11
xvfb-run -a ./obs_harness "$PWD/build_x86_64/svg-vector.so" "$PWD/data" /tmp [svg_pesado.svg]
```

## Pendiente

- Texto: ThorVG necesita su cargador TTF y que se le registren fuentes; hoy `<text>` sale vacío.
- CSS por id (`#algo { … }`) no lo aplica ThorVG 1.1; por clase sí.
- Exponer los contornos vectoriales (`proc_handler` `get_vector_contours`) para Light Trace.
- Recargar el archivo cuando cambia en disco.
- Lottie: mismo motor, otro cargador (`src/loaders/lottie`).

---

## English

An OBS Studio source for SVG files or pasted SVG XML, rendered with [ThorVG](https://github.com/thorvg/thorvg) at the exact size it is shown instead of a texture pyramid, with a 1×/2×/4× quality option for sources you enlarge in the scene. ThorVG is a git submodule (`deps/thorvg`, pinned to v1.1.0) built from CMake with only the CPU engine, the SVG loader and the C API. Clone with `--recursive`. Rasterization runs on a per-source worker queue, never on the video thread; size changes apply instantly (stretching the previous texture until the sharp one is ready). Not yet supported: `<text>` and CSS id selectors.

## License

GPL-2.0-or-later. ThorVG is MIT.
