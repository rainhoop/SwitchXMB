# SwitchXMB.nro (devkitA64 / libnx). See README.md for the build command.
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
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(JPEG REQUIRED IMPORTED_TARGET libjpeg)
pkg_check_modules(SDL2MIXER REQUIRED IMPORTED_TARGET SDL2_mixer)
pkg_check_modules(GLES2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(JANSSON REQUIRED IMPORTED_TARGET jansson)
# --static: FFmpeg lists the libraries it needs as private ones.
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswresample libavutil)

include("${CMAKE_CURRENT_SOURCE_DIR}/launcher.cmake")

add_executable(SwitchXMB
  src/main.cpp
  src/crash.cpp
  src/platform_switch.cpp
  src/start_switch.cpp
  src/artwork.cpp
  src/updates.cpp
  src/ffmpeg_tables.c
  src/gpu_timer.cpp
  src/memory_stats.cpp
  src/memory_switch.cpp
  src/video_chip_switch.cpp
  ${XMB_SOURCES}
)
target_sources(SwitchXMB PRIVATE FILE_SET CXX_MODULES FILES ${XMB_MODULES})
xmb_target_options(SwitchXMB)
target_link_libraries(SwitchXMB PRIVATE
  PkgConfig::PNG PkgConfig::JPEG PkgConfig::SDL2MIXER PkgConfig::SDL2IMAGE PkgConfig::SDL2 PkgConfig::GLES2
  PkgConfig::HARFBUZZ PkgConfig::FREETYPE PkgConfig::CURL PkgConfig::JANSSON
  PkgConfig::FFMPEG PkgConfig::ZLIB)
target_link_options(SwitchXMB PRIVATE -Wl,-wrap,fatalThrow -Wl,-wrap,abort)  # crash.cpp
foreach(name _malloc_r _free_r _calloc_r _realloc_r _memalign_r nouveau_mm_allocate nouveau_bo_new)
  target_link_options(SwitchXMB PRIVATE "-Wl,-wrap,${name}")  # memory_switch.cpp
endforeach()
foreach(name timeInitialize __libnx_init_time timeGetCurrentTime diagAbortWithResult)
  target_link_options(SwitchXMB PRIVATE "-Wl,-wrap,${name}")  # start_switch.cpp
endforeach()
target_link_options(SwitchXMB PRIVATE -Wl,-wrap,ff_nvtegra_start_frame)  # video_chip_switch.cpp
set_target_properties(SwitchXMB PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# The HOME menu replacement: a service in place of qlaunch and the loader that
# opens SwitchXMB.nro for it. Both travel inside the .nro.
add_executable(xmb_home home/home_main.cpp home/supervisor.cpp home/install.cpp
  home/jukebox.cpp home/backdrop.cpp src/launcher/audio.cpp src/ffmpeg_tables.c)
target_compile_features(xmb_home PRIVATE cxx_std_23)
target_compile_options(xmb_home PRIVATE -Wall -Wextra)
target_compile_definitions(xmb_home PRIVATE XMB_VERSION="${XMB_VERSION}")
target_include_directories(xmb_home PRIVATE src home)
target_link_libraries(xmb_home PRIVATE PkgConfig::FFMPEG)
# See open_output() in home_main.cpp.
target_link_options(xmb_home PRIVATE -Wl,-wrap,appletGetAppletResourceUserId)
nx_create_exefs(xmb_home OUTPUT "${CMAKE_BINARY_DIR}/home.nsp"
  CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/home/home.json")

enable_language(ASM)
add_executable(xmb_loader home/loader/main.c home/loader/trampoline.s)
target_compile_definitions(xmb_loader PRIVATE VERSION="SwitchXMB ${XMB_VERSION}")
target_link_options(xmb_loader PRIVATE -Wl,-wrap,exit -Wl,-wrap,diagAbortWithResult)
nx_create_exefs(xmb_loader OUTPUT "${CMAKE_BINARY_DIR}/loader.nsp"
  CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/home/loader/loader.json")

# The same loader as an application: homebrew gets the memory of a game.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/home/loader/loader.json" XMB_LOADER_JSON)
string(REGEX REPLACE "(\"application_type\",[ \r\n\t]*\"value\": )2" "\\11" XMB_HOMEBREW_JSON "${XMB_LOADER_JSON}")
if(XMB_HOMEBREW_JSON STREQUAL XMB_LOADER_JSON)
  message(FATAL_ERROR "loader.json: application_type not found")
endif()
# 39 bits of addresses, as Atmosphere gives homebrew started with R. Cemu refuses to work with 36.
string(REPLACE "\"address_space_type\": 1" "\"address_space_type\": 3" XMB_HOMEBREW_WIDE "${XMB_HOMEBREW_JSON}")
if(XMB_HOMEBREW_WIDE STREQUAL XMB_HOMEBREW_JSON)
  message(FATAL_ERROR "loader.json: address_space_type not found")
endif()
set(XMB_HOMEBREW_JSON "${XMB_HOMEBREW_WIDE}")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/homebrew.json" CONTENT "${XMB_HOMEBREW_JSON}" @ONLY)
add_executable(xmb_homebrew home/loader/main.c home/loader/trampoline.s)
target_compile_definitions(xmb_homebrew PRIVATE VERSION="SwitchXMB ${XMB_VERSION}")
target_link_options(xmb_homebrew PRIVATE -Wl,-wrap,exit -Wl,-wrap,diagAbortWithResult)
nx_create_exefs(xmb_homebrew OUTPUT "${CMAKE_BINARY_DIR}/homebrew.nsp"
  CONFIG "${CMAKE_BINARY_DIR}/homebrew.json")

# The read-only files of the .nro plus the programs above.
set(XMB_ROMFS "${CMAKE_BINARY_DIR}/romfs")
file(GLOB_RECURSE XMB_ROMFS_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/romfs/*")
set(XMB_PROGRAMS "${CMAKE_BINARY_DIR}/home.nsp" "${CMAKE_BINARY_DIR}/loader.nsp"
  "${CMAKE_BINARY_DIR}/homebrew.nsp")
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/romfs.stamp"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${XMB_ROMFS}"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/romfs" "${XMB_ROMFS}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${XMB_ROMFS}/system"
  COMMAND ${CMAKE_COMMAND} -E copy ${XMB_PROGRAMS} "${XMB_ROMFS}/system"
  COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_BINARY_DIR}/romfs.stamp"
  DEPENDS ${XMB_ROMFS_FILES} ${XMB_PROGRAMS}
  VERBATIM)
add_custom_target(xmb_romfs DEPENDS "${CMAKE_BINARY_DIR}/romfs.stamp")
add_dependencies(xmb_romfs xmb_home_nsp xmb_loader_nsp xmb_homebrew_nsp)
set_target_properties(xmb_romfs PROPERTIES DKP_ASSET_FOLDER "${XMB_ROMFS}"
  DKP_ASSET_FILES "${CMAKE_BINARY_DIR}/romfs.stamp")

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
  ROMFS xmb_romfs
)
