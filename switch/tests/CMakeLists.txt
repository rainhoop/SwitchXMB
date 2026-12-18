# Standalone Linux headless target for the Switch renderer.
#
# Configure inside the xmb-test container:
#   cmake -S switch/tests -B build-switch-test -G Ninja
#   cmake --build build-switch-test
# This project is deliberately not included from the desktop or .nro graph.

cmake_minimum_required(VERSION 3.28)

project(MaXMBSwitchHeadless LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(SDL2IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
pkg_check_modules(GLES2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)

set(SWITCH_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src")
set(SWITCH_SHADERS "${CMAKE_CURRENT_SOURCE_DIR}/../shaders")

file(READ "${SWITCH_SHADERS}/fullscreen.vert" FULLSCREEN_VERTEX_SHADER)
file(READ "${SWITCH_SHADERS}/wave.frag" WAVE_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/procedural_wave.vert" PROCEDURAL_WAVE_VERTEX_SHADER)
file(READ "${SWITCH_SHADERS}/procedural_wave.frag" PROCEDURAL_WAVE_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/ps3_wave.vert" PS3_WAVE_VERTEX_SHADER)
file(READ "${SWITCH_SHADERS}/ps3_wave.frag" PS3_WAVE_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/quad.vert" QUAD_VERTEX_SHADER)
file(READ "${SWITCH_SHADERS}/texture.frag" TEXTURE_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/text.frag" TEXT_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/rounded_rect.vert" ROUNDED_RECT_VERTEX_SHADER)
file(READ "${SWITCH_SHADERS}/rounded_rect.frag" ROUNDED_RECT_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/glass.frag" GLASS_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/glass_frame.frag" GLASS_FRAME_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/blur.frag" BLUR_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/captured_wave.frag" CAPTURED_WAVE_FRAGMENT_SHADER)
file(READ "${SWITCH_SHADERS}/monthly.frag" MONTHLY_FRAGMENT_SHADER)

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
configure_file(
  "${SWITCH_SRC}/shaders.hpp.in"
  "${CMAKE_BINARY_DIR}/generated/openxmb_switch_shaders.hpp"
  @ONLY
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${SWITCH_SHADERS}/fullscreen.vert"
  "${SWITCH_SHADERS}/wave.frag"
  "${SWITCH_SHADERS}/procedural_wave.vert"
  "${SWITCH_SHADERS}/procedural_wave.frag"
  "${SWITCH_SHADERS}/ps3_wave.vert"
  "${SWITCH_SHADERS}/ps3_wave.frag"
  "${SWITCH_SHADERS}/quad.vert"
  "${SWITCH_SHADERS}/texture.frag"
  "${SWITCH_SHADERS}/text.frag"
  "${SWITCH_SHADERS}/rounded_rect.vert"
  "${SWITCH_SHADERS}/rounded_rect.frag"
  "${SWITCH_SHADERS}/glass.frag"
  "${SWITCH_SHADERS}/glass_frame.frag"
  "${SWITCH_SHADERS}/blur.frag"
  "${SWITCH_SHADERS}/captured_wave.frag"
  "${SWITCH_SHADERS}/monthly.frag"
)

add_executable(xmb_headless
  headless_main.cpp
  "${SWITCH_SRC}/app_config.cpp"
  "${SWITCH_SRC}/log.cpp"
  "${SWITCH_SRC}/quad_batch.cpp"
  "${SWITCH_SRC}/image_texture.cpp"
  "${SWITCH_SRC}/text_renderer.cpp"
  "${SWITCH_SRC}/render_gles.cpp"
  "${SWITCH_SRC}/procedural_wave.cpp"
  "${SWITCH_SRC}/ps3_wave.cpp"
  "${SWITCH_SRC}/ps3_lines.cpp"
  "${SWITCH_SRC}/rsx_cg.cpp"
  "${SWITCH_SRC}/qrc.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff/puff.c"
  "${SWITCH_SRC}/xmb_layout.cpp"
  "${SWITCH_SRC}/xmb_screen_render.cpp"
  "${SWITCH_SRC}/boot_overlay_render.cpp"
  "${SWITCH_SRC}/theme_order.cpp"
  "${SWITCH_SRC}/status_bar_render.cpp"
  "${SWITCH_SRC}/title_media.cpp"
)

target_sources(xmb_headless PRIVATE
  FILE_SET CXX_MODULES BASE_DIRS "${SWITCH_SRC}" FILES
    "${SWITCH_SRC}/render.cppm"
    "${SWITCH_SRC}/theme.cppm"
    "${SWITCH_SRC}/xmb_scene.cppm"
    "${SWITCH_SRC}/xmb_screen.cppm"
    "${SWITCH_SRC}/boot_overlay.cppm"
    "${SWITCH_SRC}/status_bar.cppm"
)

target_compile_features(xmb_headless PRIVATE cxx_std_23)
target_compile_definitions(xmb_headless PRIVATE XMB_HEADLESS=1)
target_compile_options(xmb_headless PRIVATE
  -Wall -Wextra -Wpedantic
  # GCC needs -fmodules-ts for C++23 modules; Clang 19 gets the same support
  # from -std=c++23 and rejects the GCC-only flag.
  $<$<COMPILE_LANGUAGE:CXX>:$<$<CXX_COMPILER_ID:GNU>:-fmodules-ts>>
)
target_include_directories(xmb_headless PRIVATE
  "${CMAKE_BINARY_DIR}/generated"
  "${SWITCH_SRC}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff"
)
target_link_libraries(xmb_headless PRIVATE
  PkgConfig::SDL2
  PkgConfig::SDL2IMAGE
  PkgConfig::GLES2
  PkgConfig::FREETYPE
  PkgConfig::HARFBUZZ
)

set_target_properties(xmb_headless PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# MaXMB content model (section folder scanner) + XMB column/category model —
# dependency-free unit tests.
add_executable(maxmb_content_tests
  maxmb_content_tests.cpp
  "${SWITCH_SRC}/maxmb/content.cpp"
)
target_compile_features(maxmb_content_tests PRIVATE cxx_std_23)
target_compile_options(maxmb_content_tests PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(maxmb_content_tests PRIVATE "${SWITCH_SRC}")
set_target_properties(maxmb_content_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

add_executable(maxmb_xmb_model_tests
  maxmb_xmb_model_tests.cpp
  "${SWITCH_SRC}/maxmb/xmb_model.cpp"
)
target_compile_features(maxmb_xmb_model_tests PRIVATE cxx_std_23)
target_compile_options(maxmb_xmb_model_tests PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(maxmb_xmb_model_tests PRIVATE "${SWITCH_SRC}")
set_target_properties(maxmb_xmb_model_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# MaXMB XMB layout and navigation model (geometry, cursor, frame placements).
add_executable(maxmb_xmb_layout_tests
  maxmb_xmb_layout_tests.cpp
  "${SWITCH_SRC}/maxmb/xmb_layout.cpp"
)
target_compile_features(maxmb_xmb_layout_tests PRIVATE cxx_std_23)
target_compile_options(maxmb_xmb_layout_tests PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(maxmb_xmb_layout_tests PRIVATE "${SWITCH_SRC}")
set_target_properties(maxmb_xmb_layout_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# MaXMB XMB view model (display list: icon / label / grid / panel geometry).
add_executable(maxmb_xmb_view_model_tests
  maxmb_xmb_view_model_tests.cpp
  "${SWITCH_SRC}/maxmb/content.cpp"
  "${SWITCH_SRC}/maxmb/xmb_model.cpp"
  "${SWITCH_SRC}/maxmb/xmb_layout.cpp"
  "${SWITCH_SRC}/maxmb/xmb_view_model.cpp"
)
target_compile_features(maxmb_xmb_view_model_tests PRIVATE cxx_std_23)
target_compile_options(maxmb_xmb_view_model_tests PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(maxmb_xmb_view_model_tests PRIVATE "${SWITCH_SRC}")
set_target_properties(maxmb_xmb_view_model_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# MaXMB XMB view headless renderer (SDL/GLES under Xvfb; software only).
add_executable(maxmb_view_headless
  maxmb_view_headless.cpp
  "${SWITCH_SRC}/log.cpp"
  "${SWITCH_SRC}/quad_batch.cpp"
  "${SWITCH_SRC}/image_texture.cpp"
  "${SWITCH_SRC}/text_renderer.cpp"
  "${SWITCH_SRC}/render_gles.cpp"
  "${SWITCH_SRC}/procedural_wave.cpp"
  "${SWITCH_SRC}/ps3_wave.cpp"
  "${SWITCH_SRC}/ps3_lines.cpp"
  "${SWITCH_SRC}/rsx_cg.cpp"
  "${SWITCH_SRC}/qrc.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff/puff.c"
  "${SWITCH_SRC}/maxmb/content.cpp"
  "${SWITCH_SRC}/maxmb/xmb_model.cpp"
  "${SWITCH_SRC}/maxmb/xmb_layout.cpp"
  "${SWITCH_SRC}/maxmb/xmb_view_model.cpp"
  "${SWITCH_SRC}/maxmb/xmb_view_render.cpp"
)

target_sources(maxmb_view_headless PRIVATE
  FILE_SET CXX_MODULES BASE_DIRS "${SWITCH_SRC}" FILES
    "${SWITCH_SRC}/render.cppm"
    "${SWITCH_SRC}/maxmb/xmb_view.cppm"
)

target_compile_features(maxmb_view_headless PRIVATE cxx_std_23)
target_compile_definitions(maxmb_view_headless PRIVATE XMB_HEADLESS=1)
target_compile_options(maxmb_view_headless PRIVATE
  -Wall -Wextra -Wpedantic
  $<$<COMPILE_LANGUAGE:CXX>:$<$<CXX_COMPILER_ID:GNU>:-fmodules-ts>>
)
target_include_directories(maxmb_view_headless PRIVATE
  "${CMAKE_BINARY_DIR}/generated"
  "${SWITCH_SRC}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff"
)
target_link_libraries(maxmb_view_headless PRIVATE
  PkgConfig::SDL2
  PkgConfig::SDL2IMAGE
  PkgConfig::GLES2
  PkgConfig::FREETYPE
  PkgConfig::HARFBUZZ
)
set_target_properties(maxmb_view_headless PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# Step 6 app screen headless harness (xmb_app_screen = navigator + xmb_view;
# SDL/GLES under Xvfb, software only). Exercises base columns, drill/grid
# navigation, action results and resize through the real app boundary.
add_executable(maxmb_app_headless
  maxmb_app_headless.cpp
  "${SWITCH_SRC}/log.cpp"
  "${SWITCH_SRC}/quad_batch.cpp"
  "${SWITCH_SRC}/image_texture.cpp"
  "${SWITCH_SRC}/text_renderer.cpp"
  "${SWITCH_SRC}/render_gles.cpp"
  "${SWITCH_SRC}/procedural_wave.cpp"
  "${SWITCH_SRC}/ps3_wave.cpp"
  "${SWITCH_SRC}/ps3_lines.cpp"
  "${SWITCH_SRC}/rsx_cg.cpp"
  "${SWITCH_SRC}/qrc.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff/puff.c"
  "${SWITCH_SRC}/maxmb/content.cpp"
  "${SWITCH_SRC}/maxmb/xmb_model.cpp"
  "${SWITCH_SRC}/maxmb/xmb_layout.cpp"
  "${SWITCH_SRC}/maxmb/xmb_view_model.cpp"
  "${SWITCH_SRC}/maxmb/xmb_view_render.cpp"
)

target_sources(maxmb_app_headless PRIVATE
  FILE_SET CXX_MODULES BASE_DIRS "${SWITCH_SRC}" FILES
    "${SWITCH_SRC}/render.cppm"
    "${SWITCH_SRC}/maxmb/xmb_view.cppm"
    "${SWITCH_SRC}/maxmb/xmb_app.cppm"
)

target_compile_features(maxmb_app_headless PRIVATE cxx_std_23)
target_compile_definitions(maxmb_app_headless PRIVATE XMB_HEADLESS=1)
target_compile_options(maxmb_app_headless PRIVATE
  -Wall -Wextra -Wpedantic
  $<$<COMPILE_LANGUAGE:CXX>:$<$<CXX_COMPILER_ID:GNU>:-fmodules-ts>>
)
target_include_directories(maxmb_app_headless PRIVATE
  "${CMAKE_BINARY_DIR}/generated"
  "${SWITCH_SRC}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff"
)
target_link_libraries(maxmb_app_headless PRIVATE
  PkgConfig::SDL2
  PkgConfig::SDL2IMAGE
  PkgConfig::GLES2
  PkgConfig::FREETYPE
  PkgConfig::HARFBUZZ
)
set_target_properties(maxmb_app_headless PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
