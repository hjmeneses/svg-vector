# HarfBuzz compilado desde sus fuentes (submódulo deps/harfbuzz, fijado en 15.2.0).
#
# HarfBuzz ofrece una sola unidad de compilación amalgamada (src/harfbuzz.cc) que compila
# directamente desde CMake sin meson ni dependencias externas (sin FreeType, glib ni ICU),
# usando su motor OpenType interno (hb-ot: shaping, GSUB/GPOS, CFF/CFF2/CID, Variable Fonts
# y extracción de contornos vectoriales vía hb_font_draw_glyph).

include_guard(GLOBAL)

set(HARFBUZZ_DIR "${CMAKE_CURRENT_LIST_DIR}/../deps/harfbuzz")
cmake_path(NORMAL_PATH HARFBUZZ_DIR)

if(NOT EXISTS "${HARFBUZZ_DIR}/src/harfbuzz.cc")
  message(
    FATAL_ERROR
    "No encuentro HarfBuzz en ${HARFBUZZ_DIR}.\n"
    "Inicializa el submódulo: git submodule update --init --recursive"
  )
endif()

add_library(harfbuzz STATIC "${HARFBUZZ_DIR}/src/harfbuzz.cc")
add_library(HarfBuzz::harfbuzz ALIAS harfbuzz)

# SYSTEM: sus headers públicos no deben disparar los warnings-como-errores del plugin
target_include_directories(harfbuzz SYSTEM PUBLIC "${HARFBUZZ_DIR}/src")

target_compile_definitions(
  harfbuzz
  PRIVATE
    HAVE_OT=1
    HB_NO_PRAGMA_GCC_DIAGNOSTIC_ERROR
    $<$<PLATFORM_ID:Windows>:NOMINMAX>
)

target_compile_features(harfbuzz PRIVATE cxx_std_17)

set_target_properties(
  harfbuzz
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
  harfbuzz
  PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W0;/bigobj>
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-w;-fno-exceptions;-fno-rtti>
)

if(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(harfbuzz PUBLIC Threads::Threads)
endif()
