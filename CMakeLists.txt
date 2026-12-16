# MaXMBSwitch — C++23 / OpenGL ES 3 port of MaXMB to Nintendo Switch homebrew.
#
# The only supported build is the devkitPro Switch toolchain (Switch.cmake);
# the desktop host build of upstream MaXMB/OpenXMB is intentionally not part of
# this repository. The whole application tree lives in switch/; the host Linux
# headless harness is a separate project in switch/tests (see AGENTS.md).
cmake_minimum_required(VERSION 3.28)

project(MaXMBSwitch VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_TOOLCHAIN_FILE MATCHES "Switch[.]cmake$")
  message(FATAL_ERROR
    "MaXMBSwitch targets Nintendo Switch only. Configure with "
    "-DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake "
    "(see AGENTS.md). Headless tests build separately: "
    "cmake -S switch/tests -B build-switch-test -G Ninja")
endif()

add_subdirectory(switch)
