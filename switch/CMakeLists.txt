# Nintendo Switch (devkitA64/libnx) build.
# Kept separate from the desktop target: no AuroreEngine, Vulkan or desktop
# integrations are referenced here.

cmake_minimum_required(VERSION 3.28)

project(MaXMBSwitch VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "NintendoSwitch")
  message(FATAL_ERROR
    "switch/CMakeLists.txt must be configured with the devkitPro Switch toolchain. "
    "Use: cmake --preset switch")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(GLES2 REQUIRED IMPORTED_TARGET glesv2)
# SDL2_image is the desktop project's loader (src/photos/photo_library.cpp)
# and is available as switch-sdl2_image in devkitPro portlibs.
pkg_check_modules(SDL2IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
# Stage V5: user-supplied per-game music (OGG/MP3/WAV/FLAC). The pc file is
# provided by switch-sdl2_mixer in portlibs.
pkg_check_modules(SDL2MIXER REQUIRED IMPORTED_TARGET SDL2_mixer)
# Stage V7: SteamGridDB artwork. switch-curl provides the libcurl package and
# switch-jansson provides the JSON parser.
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(JANSSON REQUIRED IMPORTED_TARGET jansson)
# Text: FreeType rasterizes glyphs, HarfBuzz shapes UTF-8 runs.
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)

# Embed the GLSL sources into the NRO. Fonts and textures load from romfs.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/fullscreen.vert"
  FULLSCREEN_VERTEX_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/wave.frag" WAVE_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/procedural_wave.vert"
  PROCEDURAL_WAVE_VERTEX_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/procedural_wave.frag"
  PROCEDURAL_WAVE_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ps3_wave.vert"
  PS3_WAVE_VERTEX_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ps3_wave.frag"
  PS3_WAVE_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/quad.vert" QUAD_VERTEX_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/texture.frag"
  TEXTURE_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/text.frag" TEXT_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/rounded_rect.vert"
  ROUNDED_RECT_VERTEX_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/rounded_rect.frag"
  ROUNDED_RECT_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.frag" GLASS_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass_frame.frag"
  GLASS_FRAME_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/blur.frag" BLUR_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/captured_wave.frag"
  CAPTURED_WAVE_FRAGMENT_SHADER)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/shaders/monthly.frag"
  MONTHLY_FRAGMENT_SHADER)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders.hpp.in"
  "${CMAKE_BINARY_DIR}/generated/openxmb_switch_shaders.hpp"
  @ONLY
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/fullscreen.vert"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/wave.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/procedural_wave.vert"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/procedural_wave.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ps3_wave.vert"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ps3_wave.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/quad.vert"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/texture.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/text.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/rounded_rect.vert"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/rounded_rect.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass_frame.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/blur.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/captured_wave.frag"
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/monthly.frag"
)

add_executable(MaXMBSwitch
  src/main.cpp
  src/app_config.cpp
  src/log.cpp
  src/quad_batch.cpp
  src/image_texture.cpp
  src/text_renderer.cpp
  src/gpu_timer.cpp
  src/memory_stats.cpp
  src/render_gles.cpp
  src/procedural_wave.cpp
  src/ps3_wave.cpp
  src/ps3_lines.cpp
  src/rsx_cg.cpp
  src/qrc.cpp
  third_party/puff/puff.c
  src/xmb_layout.cpp
  src/xmb_screen_render.cpp
  src/boot_overlay_render.cpp
  src/theme_order.cpp
  src/status_bar_render.cpp
  src/title_provider.cpp
  src/title_media.cpp
  src/steamgriddb.cpp
  src/music_library.cpp
  src/music_player.cpp
  src/ui_sound.cpp
  src/maxmb/content.cpp
  src/maxmb/xmb_model.cpp
  src/maxmb/xmb_layout.cpp
  src/maxmb/xmb_view_model.cpp
  src/maxmb/xmb_view_render.cpp
)

# The backend-neutral renderer and the XMB screen are C++23 modules.
# render_gles.cpp and xmb_screen_render.cpp are their implementation units and
# stay in the normal source list. The implementation unit deliberately does not
# share a stem with its module interface: CMake/GCC would otherwise emit two
# rules for the same xmb_screen.o.ddi.
target_sources(MaXMBSwitch PRIVATE
  FILE_SET CXX_MODULES FILES
    src/render.cppm
    src/theme.cppm
    src/xmb_scene.cppm
    src/xmb_screen.cppm
    src/boot_overlay.cppm
    src/status_bar.cppm
    src/maxmb/xmb_view.cppm
)

target_compile_features(MaXMBSwitch PRIVATE cxx_std_23)
target_compile_options(MaXMBSwitch PRIVATE
  -Wall -Wextra -Wpedantic
  $<$<COMPILE_LANGUAGE:CXX>:-fmodules-ts>
)
target_include_directories(MaXMBSwitch PRIVATE "${CMAKE_BINARY_DIR}/generated"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/puff")
target_link_libraries(MaXMBSwitch PRIVATE
  PkgConfig::SDL2
  PkgConfig::GLES2
  PkgConfig::SDL2IMAGE
  PkgConfig::SDL2MIXER
  PkgConfig::CURL
  PkgConfig::JANSSON
  PkgConfig::FREETYPE
  PkgConfig::HARFBUZZ
)

set_target_properties(MaXMBSwitch PROPERTIES
  OUTPUT_NAME "MaXMBSwitch"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

nx_generate_nacp(
  OUTPUT "${CMAKE_BINARY_DIR}/MaXMBSwitch.nacp"
  NAME "MaXMBSwitch"
  AUTHOR "rainhoop"
  VERSION "0.1.0"
)

nx_create_nro(MaXMBSwitch
  OUTPUT "${CMAKE_BINARY_DIR}/MaXMBSwitch.nro"
  ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.jpg"
  NACP "${CMAKE_BINARY_DIR}/MaXMBSwitch.nacp"
  ROMFS "${CMAKE_CURRENT_SOURCE_DIR}/romfs"
)
