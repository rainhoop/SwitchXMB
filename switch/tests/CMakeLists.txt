# Linux tests for the launcher: unit tests and the headless renderer harness.
#
#   cmake -S switch/tests -B build-switch-test -G Ninja
#   cmake --build build-switch-test
#
# Not part of the .nro build.

cmake_minimum_required(VERSION 3.28)
project(SwitchXMBTests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(SDL2IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(JPEG REQUIRED IMPORTED_TARGET libjpeg)
pkg_check_modules(GLES2 REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswresample libavutil)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(JANSSON REQUIRED IMPORTED_TARGET jansson)

include("${CMAKE_CURRENT_SOURCE_DIR}/../launcher.cmake")

add_executable(launcher_headless launcher_headless.cpp ${XMB_SOURCES})
target_sources(launcher_headless PRIVATE
  FILE_SET CXX_MODULES BASE_DIRS "${XMB_SRC}" FILES ${XMB_MODULES})
target_compile_definitions(launcher_headless PRIVATE XMB_HEADLESS=1)
xmb_target_options(launcher_headless)
target_link_options(launcher_headless PRIVATE -Wl,--wrap=glTexImage2D -Wl,--wrap=glFramebufferTexture2D
  -Wl,--wrap=opendir -Wl,--wrap=glTexSubImage2D -Wl,--wrap=glRenderbufferStorage -Wl,--wrap=glRenderbufferStorageMultisample)
target_link_libraries(launcher_headless PRIVATE
  PkgConfig::SDL2 PkgConfig::SDL2IMAGE PkgConfig::PNG PkgConfig::JPEG PkgConfig::GLES2
  PkgConfig::FREETYPE PkgConfig::HARFBUZZ PkgConfig::FFMPEG PkgConfig::ZLIB PkgConfig::JANSSON Threads::Threads)

# Asks the real sites; run by hand, not part of run_tests.sh.
add_executable(artwork_probe artwork_probe.cpp "${XMB_SRC}/artwork.cpp" "${XMB_SRC}/log.cpp"
  "${XMB_SRC}/launcher/roms.cpp" "${XMB_SRC}/launcher/library.cpp")
target_compile_options(artwork_probe PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(artwork_probe PRIVATE XMB_HEADLESS=1 XMB_VERSION="${XMB_VERSION}")
target_include_directories(artwork_probe PRIVATE "${XMB_SRC}" "${XMB_ROOT}/home")
target_link_libraries(artwork_probe PRIVATE PkgConfig::CURL PkgConfig::JANSSON Threads::Threads)

add_executable(launcher_tests launcher_tests.cpp
  "${XMB_SRC}/launcher/library.cpp" "${XMB_SRC}/launcher/settings.cpp" "${XMB_SRC}/launcher/roms.cpp"
  "${XMB_SRC}/launcher/theme.cpp" "${XMB_SRC}/launcher/text.cpp" "${XMB_SRC}/launcher/p3t.cpp" "${XMB_SRC}/log.cpp"
  "${XMB_SRC}/launcher/wallpaper_engine.cpp"
  "${XMB_SRC}/launcher/scene.cpp" "${XMB_SRC}/launcher/scene_script.cpp"
  "${XMB_SRC}/image_file.cpp" "${XMB_SRC}/image_texture.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff/puff.c")
target_compile_options(launcher_tests PRIVATE -Wall -Wextra -Wpedantic
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-mismatched-new-delete>)  # it counts memory with its own operator new
target_compile_definitions(launcher_tests PRIVATE XMB_HEADLESS=1)
target_link_libraries(launcher_tests PRIVATE PkgConfig::JANSSON PkgConfig::ZLIB PkgConfig::PNG PkgConfig::JPEG PkgConfig::SDL2 PkgConfig::SDL2IMAGE)
target_include_directories(launcher_tests PRIVATE "${XMB_SRC}" "${XMB_ROOT}/home"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/puff")

add_executable(home_tests home_tests.cpp "${XMB_ROOT}/home/supervisor.cpp" "${XMB_ROOT}/home/install.cpp")
target_compile_definitions(home_tests PRIVATE XMB_VERSION="${XMB_VERSION}")
target_compile_options(home_tests PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(home_tests PRIVATE "${XMB_ROOT}/home")

add_executable(updates_tests updates_tests.cpp "${XMB_SRC}/updates.cpp" "${XMB_SRC}/log.cpp" "${XMB_ROOT}/home/install.cpp")
target_compile_options(updates_tests PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(updates_tests PRIVATE XMB_HEADLESS=1 XMB_VERSION="${XMB_VERSION}" XMB_REPOSITORY="${XMB_REPOSITORY}")
target_include_directories(updates_tests PRIVATE "${XMB_SRC}" "${XMB_ROOT}/home")
target_link_libraries(updates_tests PRIVATE PkgConfig::CURL PkgConfig::JANSSON PkgConfig::FFMPEG Threads::Threads)

add_executable(maxmb_content_tests maxmb_content_tests.cpp "${XMB_SRC}/maxmb/content.cpp")
target_compile_options(maxmb_content_tests PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(maxmb_content_tests PRIVATE "${XMB_SRC}")

add_executable(video_tests video_tests.cpp "${XMB_SRC}/launcher/video.cpp" "${XMB_SRC}/video_chip_switch.cpp" "${XMB_SRC}/log.cpp")
target_compile_options(video_tests PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(video_tests PRIVATE XMB_HEADLESS=1 XMB_VERSION="${XMB_VERSION}")
target_include_directories(video_tests PRIVATE "${XMB_SRC}" "${XMB_ROOT}/home")
target_link_libraries(video_tests PRIVATE PkgConfig::FFMPEG Threads::Threads)
target_link_options(video_tests PRIVATE -Wl,--wrap=avcodec_send_packet)

add_executable(music_tests music_tests.cpp "${XMB_SRC}/launcher/audio.cpp" "${XMB_SRC}/launcher/music.cpp"
  "${XMB_SRC}/launcher/library.cpp" "${XMB_SRC}/log.cpp" "${XMB_ROOT}/home/jukebox.cpp")
target_compile_options(music_tests PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(music_tests PRIVATE XMB_HEADLESS=1)
target_include_directories(music_tests PRIVATE "${XMB_SRC}" "${XMB_ROOT}/home")
target_link_libraries(music_tests PRIVATE PkgConfig::FFMPEG Threads::Threads)
