# SwitchXMB.nro (devkitA64 / libnx). See AGENTS.md for the build command.
cmake_minimum_required(VERSION 3.28)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "NintendoSwitch")
  message(FATAL_ERROR "Configure with the devkitPro Switch toolchain file.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(SDL2IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
pkg_check_modules(SDL2MIXER REQUIRED IMPORTED_TARGET SDL2_mixer)
pkg_check_modules(GLES2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(JANSSON REQUIRED IMPORTED_TARGET jansson)
# --static: FFmpeg lists the libraries it needs as private ones.
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswresample libavutil)

include("${CMAKE_CURRENT_SOURCE_DIR}/launcher.cmake")

add_executable(SwitchXMB
  src/main.cpp
  src/platform_switch.cpp
  src/artwork.cpp
  src/gpu_timer.cpp
  src/memory_stats.cpp
  ${XMB_SOURCES}
)
target_sources(SwitchXMB PRIVATE FILE_SET CXX_MODULES FILES ${XMB_MODULES})
xmb_target_options(SwitchXMB)
target_link_libraries(SwitchXMB PRIVATE
  PkgConfig::SDL2MIXER PkgConfig::SDL2IMAGE PkgConfig::SDL2 PkgConfig::GLES2
  PkgConfig::HARFBUZZ PkgConfig::FREETYPE PkgConfig::CURL PkgConfig::JANSSON
  PkgConfig::FFMPEG)
set_target_properties(SwitchXMB PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

nx_generate_nacp(
  OUTPUT "${CMAKE_BINARY_DIR}/SwitchXMB.nacp"
  NAME "SwitchXMB"
  AUTHOR "rainhoop"
  VERSION "${XMB_VERSION}"
)
nx_create_nro(SwitchXMB
  OUTPUT "${CMAKE_BINARY_DIR}/SwitchXMB.nro"
  ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.jpg"
  NACP "${CMAKE_BINARY_DIR}/SwitchXMB.nacp"
  ROMFS "${CMAKE_CURRENT_SOURCE_DIR}/romfs"
)
