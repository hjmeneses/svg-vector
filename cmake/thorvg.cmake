# ThorVG compilado desde sus fuentes (submódulo deps/thorvg, fijado en v1.1.0).
#
# ThorVG usa meson, pero sus fuentes son C++14 plano y solo necesitan un config.h, así que lo
# compilamos aquí como biblioteca estática: los tres CI quedan con una sola herramienta (CMake)
# y no hay que instalar meson ni activar el entorno de MSVC para él.
#
# Solo se compila lo que usa el plugin: motor de CPU, cargadores SVG, raw y sfnt (TTF/OTF, para
# <text>) y la API en C. Para agregar Lottie, sumar su carpeta de src/loaders y su THORVG_*_SUPPORT.

include_guard(GLOBAL)

set(THORVG_DIR "${CMAKE_CURRENT_LIST_DIR}/../deps/thorvg")
cmake_path(NORMAL_PATH THORVG_DIR)

if(NOT EXISTS "${THORVG_DIR}/inc/thorvg.h")
  message(
    FATAL_ERROR
    "No encuentro ThorVG en ${THORVG_DIR}.\n"
    "Inicializa el submódulo: git submodule update --init --recursive"
  )
endif()

# Versión desde meson.build, para no duplicarla
file(STRINGS "${THORVG_DIR}/meson.build" _tvg_version_line REGEX "^[ \t]*version[ \t]*:")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" THORVG_VERSION "${_tvg_version_line}")

option(THORVG_THREADS "ThorVG: rasterizar con varios hilos" ON)

set(_tvg_config "${CMAKE_CURRENT_BINARY_DIR}/thorvg/config.h")
set(_tvg_config_content "#pragma once\n#define THORVG_VERSION_STRING \"${THORVG_VERSION}\"\n")
string(APPEND _tvg_config_content "#define THORVG_CPU_ENGINE_SUPPORT 1\n")
string(APPEND _tvg_config_content "#define THORVG_PARTIAL_RENDER_SUPPORT 1\n")
string(APPEND _tvg_config_content "#define THORVG_SVG_LOADER_SUPPORT 1\n")
string(APPEND _tvg_config_content "#define THORVG_CAPI_BINDING_SUPPORT 1\n")
string(APPEND _tvg_config_content "#define THORVG_FILE_IO_SUPPORT 1\n")
# Fuentes TrueType y OpenType, para <text> en SVG
string(APPEND _tvg_config_content "#define THORVG_SFNT_LOADER_SUPPORT 1\n")
string(APPEND _tvg_config_content "#define THORVG_TTF_LOADER_SUPPORT 1\n")
string(APPEND _tvg_config_content "#define THORVG_OTF_LOADER_SUPPORT 1\n")
if(THORVG_THREADS)
  string(APPEND _tvg_config_content "#define THORVG_THREAD_SUPPORT 1\n")
endif()
file(CONFIGURE OUTPUT "${_tvg_config}" CONTENT "${_tvg_config_content}")

# Parches propios sobre el cargador SVG (patches/thorvg-svg-text.patch): font-family y font-size
# en style="" y CSS, y entidades XML en el texto. Se aplican a una copia en la carpeta de build;
# el submódulo queda intacto.
set(_tvg_patch "${CMAKE_CURRENT_LIST_DIR}/../patches/thorvg-svg-text.patch")
cmake_path(NORMAL_PATH _tvg_patch)
set(_tvg_patched "${CMAKE_CURRENT_BINARY_DIR}/thorvg-patched")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_tvg_patch}")

file(REMOVE_RECURSE "${_tvg_patched}")
file(COPY "${THORVG_DIR}/src/loaders/svg" DESTINATION "${_tvg_patched}/src/loaders")
# En Windows el checkout puede traer CRLF; el parche es LF
file(GLOB _tvg_svg_files "${_tvg_patched}/src/loaders/svg/*")
foreach(_f IN LISTS _tvg_svg_files)
  file(READ "${_f}" _content)
  string(REPLACE "\r\n" "\n" _content "${_content}")
  file(WRITE "${_f}" "${_content}")
endforeach()

find_package(Git REQUIRED)
# Sin GIT_CEILING_DIRECTORIES, git apply detectaría el repo del plugin y aplicaría las rutas desde su raíz
execute_process(
  COMMAND
    "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_CURRENT_BINARY_DIR}" "${GIT_EXECUTABLE}" apply
    --whitespace=nowarn "${_tvg_patch}"
  WORKING_DIRECTORY "${_tvg_patched}"
  RESULT_VARIABLE _tvg_patch_result
  ERROR_VARIABLE _tvg_patch_error
)
if(NOT _tvg_patch_result EQUAL 0)
  message(FATAL_ERROR "No se pudo aplicar ${_tvg_patch} a ThorVG ${THORVG_VERSION}:\n${_tvg_patch_error}")
endif()

file(
  GLOB _tvg_sources
  CONFIGURE_DEPENDS
  "${THORVG_DIR}/src/common/*.cpp"
  "${THORVG_DIR}/src/renderer/*.cpp"
  "${THORVG_DIR}/src/renderer/cpu_engine/*.cpp"
  "${_tvg_patched}/src/loaders/svg/*.cpp"
  "${THORVG_DIR}/src/loaders/raw/*.cpp"
  "${THORVG_DIR}/src/loaders/sfnt/*.cpp"
  "${THORVG_DIR}/src/bindings/capi/*.cpp"
)

add_library(thorvg STATIC ${_tvg_sources})
add_library(ThorVG::thorvg ALIAS thorvg)

# SYSTEM: sus headers públicos no deben disparar los warnings-como-errores del plugin
target_include_directories(thorvg SYSTEM PUBLIC "${THORVG_DIR}/inc" "${THORVG_DIR}/src/bindings/capi")
target_include_directories(
  thorvg
  PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/thorvg"
    "${THORVG_DIR}/src/common"
    "${THORVG_DIR}/src/renderer"
    "${THORVG_DIR}/src/renderer/cpu_engine"
    "${THORVG_DIR}/src/loaders"
    "${_tvg_patched}/src/loaders/svg"
    "${THORVG_DIR}/src/loaders/raw"
    "${THORVG_DIR}/src/loaders/sfnt"
)

target_compile_definitions(thorvg PUBLIC TVG_STATIC PRIVATE $<$<PLATFORM_ID:Windows>:NOMINMAX>)

target_compile_features(thorvg PRIVATE cxx_std_14)

# Código de terceros: no hereda los warnings-como-errores de la plantilla de OBS
set_target_properties(
  thorvg
  PROPERTIES
    COMPILE_WARNING_AS_ERROR OFF
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    XCODE_ATTRIBUTE_GCC_TREAT_WARNINGS_AS_ERRORS NO
    XCODE_ATTRIBUTE_WARNING_CFLAGS ""
    FOLDER "deps"
)
target_compile_options(
  thorvg
  PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W0>
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-w>
    # Igual que su meson.build: sin excepciones ni RTTI, matemática rápida
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions;-fno-rtti;-fno-math-errno>
)

if(THORVG_THREADS AND NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(thorvg PUBLIC Threads::Threads)
endif()
