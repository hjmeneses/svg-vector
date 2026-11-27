# SVG Vector

*An OBS source for SVG files and SVG text, drawn with ThorVG at the exact size it is shown.*

Fuente para **OBS Studio** que dibuja archivos SVG (o XML pegado) con [ThorVG](https://github.com/thorvg/thorvg). En lugar de guardar una pirámide de texturas, rasteriza el SVG al tamaño exacto en que se muestra, con una opción de calidad para que siga nítido si lo agrandas en la escena.

> **Estado: andamiaje (0.1.0).** Ya compila, carga en OBS y dibuja; faltan el rasterizado en un hilo aparte y los contornos vectoriales para [Light Trace](https://github.com/hjmeneses/light-trace). Ver [Pendiente](#pendiente).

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
2. `src/svg-vector-source.c` sube ese buffer a una textura `GS_RGBA` y la dibuja igual que la fuente de imagen de OBS: alfa premultiplicado y sRGB.
3. Solo vuelve a rasterizar si cambió la entrada, el modo, el tamaño que aplica o la calidad.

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
xvfb-run -a ./obs_harness "$PWD/build_x86_64/svg-vector.so" "$PWD/data"
```

## Pendiente

- Rasterizar en un hilo de trabajo: OBS llama a `update()` desde el hilo de video, así que un SVG enorme hoy detiene unos milisegundos el render.
- Exponer los contornos vectoriales (`proc_handler` `get_vector_contours`) para Light Trace.
- Recargar el archivo cuando cambia en disco.
- Lottie: mismo motor, otro cargador (`src/loaders/lottie`).

---

## English

An OBS Studio source for SVG files or pasted SVG XML, rendered with [ThorVG](https://github.com/thorvg/thorvg) at the exact size it is shown instead of a texture pyramid, with a 1×/2×/4× quality option for sources you enlarge in the scene. ThorVG is a git submodule (`deps/thorvg`, pinned to v1.1.0) built from CMake with only the CPU engine, the SVG loader and the C API. Clone with `--recursive`. Early scaffold: rendering still runs on the video thread, and vector contours for Light Trace are next.

## License

GPL-2.0-or-later. ThorVG is MIT.
