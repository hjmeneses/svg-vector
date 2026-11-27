# Pruebas del rasterizado sin OBS:
#   cmake -S tests -B build_tests && cmake --build build_tests && ctest --test-dir build_tests
cmake_minimum_required(VERSION 3.28)
project(svg-vector-tests C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)

include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/thorvg.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/harfbuzz.cmake")

add_executable(test_render test_render.c ../src/svg-raster.c ../src/font-index.c ../src/text-shaper.c)
target_include_directories(test_render PRIVATE ../src)
target_link_libraries(test_render PRIVATE ThorVG::thorvg HarfBuzz::harfbuzz $<$<NOT:$<PLATFORM_ID:Windows>>:m>)
# ThorVG es C++: el ejecutable se enlaza con el enlazador de C++
set_target_properties(test_render PROPERTIES LINKER_LANGUAGE CXX)

enable_testing()
add_test(NAME render COMMAND test_render "${CMAKE_CURRENT_BINARY_DIR}")
