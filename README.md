# SVG Vector

*An OBS source for SVG files and SVG text, drawn with ThorVG at the exact size it is shown.*

Fuente para **OBS Studio** que dibuja archivos SVG (o XML pegado) con [ThorVG](https://github.com/thorvg/thorvg). En lugar de guardar una pirámide de texturas, rasteriza el SVG al tamaño exacto en que se muestra, con una opción de calidad para que siga nítido si lo agrandas en la escena.

> **Estado: temprano (0.1.0).** Compila en los tres sistemas, carga en OBS, rasteriza en un hilo aparte y dibuja `<text>` con las fuentes instaladas; faltan los contornos vectoriales para [Light Trace](https://github.com/hjmeneses/light-trace). Ver [Pendiente](#pendiente).

*[English below](#english)*

![images/demo.svg dibujado por la fuente en OBS: título con degradado y contorno, pesos y cursiva de una fuente instalada, ligaduras y árabe](images/svg-vector.png)

<sub>[`images/demo.svg`](images/demo.svg) en OBS, calidad 2×.</sub>

## Descarga e instalación

Descarga el último [release](https://github.com/hjmeneses/svg-vector/releases/latest) (compilado para OBS 33):

- **Windows:** con OBS cerrado, descomprime `svg-vector-<versión>-windows-x64.zip` en `C:\ProgramData\obs-studio\plugins`.
- **Ubuntu:** `sudo apt install ./svg-vector-<versión>-x86_64-linux-gnu.deb`.
- **macOS:** instala `svg-vector-<versión>-macos-universal.pkg`.

En una escena: **+ → SVG vectorial** (en inglés, **SVG (vector)**).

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
5. Solo vuelve a rasterizar si cambió la entrada, el modo, el tamaño que aplica o la calidad. Si la entrada es un archivo `.svg`, se recarga automáticamente al guardarlo en disco sin parpadear.

Con un SVG pesado (1500 curvas con degradados, 100–400 ms por rasterizado) y una animación de ancho a 30 fps, el arnés de integración mide 0 frames perdidos; rasterizando en el hilo de video se perdían 65 de 156.

### Texto

El texto (`<text>` y `<tspan>`) se procesa con [HarfBuzz](https://harfbuzz.github.io/) (`hb-ot`: shaping OpenType con kerning, ligaduras, scripts complejos/RTL, fuentes variables `wght`/`ital`/`slnt`, CFF/CFF2/CID-keyed y extracción directa de contornos vectoriales a `tvg::Shape`). Al pasar como curvas vectoriales, `<text>` también hereda `stroke`, degradados, máscaras y escalado sin pérdida.

La primera vez que un SVG trae texto, `src/font-index.c` recorre las carpetas de fuentes del sistema y del usuario (incluidas las del anfitrión si OBS corre en Flatpak) y lee las tablas `name`, `OS/2`, `head` y `fvar` de cada `.ttf`, `.otf` y `.ttc`, en C portable, sin fontconfig, CoreText ni el registro de Windows. El índice se guarda en un caché binario en disco validado por fecha y tamaño de las fuentes, así que en arranques siguientes carga en unos milisegundos y se reconstruye solo si instalas o quitas fuentes. Para cada texto se resuelve la lista `font-family` eligiendo el peso (`font-weight`) y estilo (`font-style`) más cercanos, con respaldo por glifo (*fallback*) para caracteres que falten en la fuente principal y cursiva sintética si la familia no tiene cara oblicua.

Funciona con `font-family`, `font-size`, `font-weight` y `font-style` como atributo, en `style=""`, en reglas CSS de `<style>` (por etiqueta, `.clase` y `#id`) y heredados de un `<g>`, y con entidades XML en el texto (`&amp;`, `&#x26;`…). Eso y el enlace con el shaper los agrega `patches/thorvg-svg-text.patch`, que CMake aplica a una copia del cargador SVG en la carpeta de build (el submódulo queda intacto).

Limitaciones:
- Solo `.ttf`, `.otf` y `.ttc`; no Type 1 (`.pfb`) ni `.woff`.
- Mezcla compleja bidireccional (BiDi) dentro de un mismo párrafo usa la dirección por escritura de cada tramo (sin algoritmo UAX #9 completo todavía).

### ThorVG y HarfBuzz

ThorVG (`deps/thorvg`, fijado en v1.1.0) y HarfBuzz (`deps/harfbuzz`, fijado en 15.2.0) van como submódulos y se compilan desde CMake con `cmake/thorvg.cmake` y `cmake/harfbuzz.cmake`: motor de CPU y cargador SVG de ThorVG + unidad amalgamada `src/harfbuzz.cc` con `hb-ot`. No hace falta meson; sí git, para aplicar el parche.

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

- Proponer upstream los cambios de `patches/thorvg-svg-text.patch`.
- Exponer los contornos vectoriales (`proc_handler` `get_vector_contours`) para Light Trace.
- Lottie: mismo motor, otro cargador (`src/loaders/lottie`).

## Transparencia y uso de IA

Siguiendo las [directrices de recursos de OBS](https://obsproject.com/forum/resources/) y la [política de IA de OBS Studio](https://github.com/obsproject/obs-studio/blob/master/CONTRIBUTING.md#aimachine-learning-policy):

- **Asistencia de IA:** Este plugin se desarrolló con apoyo de asistentes de programación de IA para la implementación en C, los parches sobre el cargador SVG de ThorVG, la integración de HarfBuzz, las pruebas, el CI multiplataforma y la documentación, bajo dirección, revisión y pruebas del autor.
- **Verificación y pruebas:** El código se compila y valida en cada push en Windows, macOS (Universal) y Ubuntu 26.04, incluye pruebas unitarias de rasterizado y tipografía (`tests/test_render.c`) que corren en los tres sistemas, un arnés de integración contra `libobs` real (`tests/obs_harness.c`) y pruebas en vivo en OBS Studio 33.

---

## English

A source for **OBS Studio** that draws SVG files (or pasted XML) with [ThorVG](https://github.com/thorvg/thorvg). Instead of keeping a pyramid of textures, it rasterizes the SVG at the exact size it is shown, with a quality option so it stays sharp if you enlarge it in the scene.

![images/demo.svg drawn by the source in OBS: a title with a gradient and stroke, weights and italics from an installed font, ligatures and Arabic](images/svg-vector.png)

<sub>[`images/demo.svg`](images/demo.svg) in OBS, 2× quality.</sub>

> **Status: early (0.1.0).** It builds on all three systems, loads in OBS, rasterizes on a separate thread and draws `<text>` with the installed fonts; the vector outlines for [Light Trace](https://github.com/hjmeneses/light-trace) are still missing. See [To do](#to-do).

### Download and install

Download the latest [release](https://github.com/hjmeneses/svg-vector/releases/latest) (built for OBS 33):

- **Windows:** with OBS closed, unzip `svg-vector-<version>-windows-x64.zip` into `C:\ProgramData\obs-studio\plugins`.
- **Ubuntu:** `sudo apt install ./svg-vector-<version>-x86_64-linux-gnu.deb`.
- **macOS:** install `svg-vector-<version>-macos-universal.pkg`.

In a scene: **+ → SVG (vector)** (in Spanish, **SVG vectorial**).

### Properties

| Property | What it does |
|---|---|
| Input | `.svg` file or text (the SVG's XML, pasted) |
| Size | The SVG's own, by width (proportional height), by height (proportional width) or width and height (stretch) |
| Width / Height | In pixels, depending on the size mode |
| Quality | 1×, 2× or 4×: rasterizes with more pixels than the shown size |

### How it works

1. `src/svg-raster.c` (plain C, no OBS) loads the SVG with ThorVG's C API, scales it with a per-axis matrix and draws it with the CPU engine into a premultiplied RGBA buffer.
2. `src/svg-vector-source.c` rasterizes on each source's own task queue (`os_task_queue`), never on the video thread. Each request carries a number; if several arrive in a row (animating the width with Move), the old ones are skipped without doing any work.
3. In `video_tick` it takes the latest finished result and uploads it to a `GS_RGBA` texture, which it draws just like OBS's image source: premultiplied alpha and sRGB.
4. When only the size changes, the source takes the new size immediately by stretching the previous texture, and gets sharp when the rasterization finishes. If the SVG changes, the previous one is not shown.
5. It only rasterizes again if the input, the mode, the size that applies or the quality changed. If the input is a `.svg` file, it reloads automatically when you save it on disk, without flickering.

With a heavy SVG (1500 curves with gradients, 100–400 ms per rasterization) and a width animation at 30 fps, the integration harness measures 0 dropped frames; rasterizing on the video thread dropped 65 of 156.

#### Text

Text (`<text>` and `<tspan>`) is processed with [HarfBuzz](https://harfbuzz.github.io/) (`hb-ot`: OpenType shaping with kerning, ligatures, complex/RTL scripts, variable fonts `wght`/`ital`/`slnt`, CFF/CFF2/CID-keyed and direct extraction of vector outlines into `tvg::Shape`). Since it goes through as vector curves, `<text>` also inherits `stroke`, gradients, masks and lossless scaling.

The first time an SVG has text, `src/font-index.c` walks the system and user font folders (including the host's if OBS runs in Flatpak) and reads the `name`, `OS/2`, `head` and `fvar` tables of every `.ttf`, `.otf` and `.ttc`, in portable C, without fontconfig, CoreText or the Windows registry. The index is saved in a binary cache on disk validated by the fonts' date and size, so on later starts it loads in a few milliseconds and is rebuilt only if you install or remove fonts. For each text it resolves the `font-family` list by picking the closest weight (`font-weight`) and style (`font-style`), with per-glyph fallback for characters missing from the main font and synthetic italics if the family has no oblique face.

It works with `font-family`, `font-size`, `font-weight` and `font-style` as attributes, in `style=""`, in CSS rules in `<style>` (by tag, `.class` and `#id`) and inherited from a `<g>`, and with XML entities in the text (`&amp;`, `&#x26;`…). That and the link to the shaper are added by `patches/thorvg-svg-text.patch`, which CMake applies to a copy of the SVG loader in the build folder (the submodule stays untouched).

Limitations:
- Only `.ttf`, `.otf` and `.ttc`; no Type 1 (`.pfb`) or `.woff`.
- Complex bidirectional (BiDi) mixing within a single paragraph uses the direction of each run's script (no full UAX #9 algorithm yet).

#### ThorVG and HarfBuzz

ThorVG (`deps/thorvg`, pinned at v1.1.0) and HarfBuzz (`deps/harfbuzz`, pinned at 15.2.0) are submodules and are built from CMake with `cmake/thorvg.cmake` and `cmake/harfbuzz.cmake`: ThorVG's CPU engine and SVG loader + the amalgamated `src/harfbuzz.cc` unit with `hb-ot`. No meson needed; git is, to apply the patch.

### Build

```sh
git clone --recursive https://github.com/hjmeneses/svg-vector
# or, if you already cloned it: git submodule update --init --recursive
```

Like the official [OBS plugin template](https://github.com/obsproject/obs-plugintemplate): `cmake --preset windows-x64` and `cmake --build build_x64 --config RelWithDebInfo`.

#### Tests

The rasterization tests do not need OBS:

```sh
cmake -S tests -B build_tests && cmake --build build_tests && ctest --test-dir build_tests
```

`tests/obs_harness.c` is an integration test with real libobs (it loads the plugin, creates the source, draws it to a texture and checks the pixels). On Linux it runs headless:

```sh
gcc -std=gnu17 -o obs_harness tests/obs_harness.c -I/usr/include/obs -lobs -lX11
xvfb-run -a ./obs_harness "$PWD/build_x86_64/svg-vector.so" "$PWD/data" /tmp [heavy.svg]
```

### To do

- Propose the changes in `patches/thorvg-svg-text.patch` upstream.
- Expose the vector outlines (`proc_handler` `get_vector_contours`) for Light Trace.
- Lottie: same engine, another loader (`src/loaders/lottie`).

### Development Transparency & AI Disclosure

In compliance with the [OBS Project Resource Guidelines](https://obsproject.com/forum/resources/) and the [OBS AI/Machine Learning Policy](https://github.com/obsproject/obs-studio/blob/master/CONTRIBUTING.md#aimachine-learning-policy):

- **AI Assistance:** This plugin was developed with the assistance of AI coding tools for C implementation, the ThorVG SVG loader patch, HarfBuzz integration, test suites, cross-platform CI configuration, and documentation, under the author's direction, review, and testing.
- **Verification & Testing:** Every push is built and verified on Windows, macOS (Universal), and Ubuntu 26.04, with standalone rendering and typography unit tests (`tests/test_render.c`) across all three platforms, a headless `libobs` integration harness (`tests/obs_harness.c`), and live testing in OBS Studio 33.

## License

GPL-2.0-or-later. ThorVG and HarfBuzz are MIT.
