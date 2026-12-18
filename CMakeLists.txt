# SwitchXMB — a PS3-style launcher for Nintendo Switch homebrew.
#
# This file builds the .nro only. The Linux tests are a separate project:
#   cmake -S switch/tests -B build-switch-test -G Ninja
cmake_minimum_required(VERSION 3.28)
project(SwitchXMB LANGUAGES C CXX)

if(NOT CMAKE_TOOLCHAIN_FILE MATCHES "Switch[.]cmake$")
  message(FATAL_ERROR
    "Configure with -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake (see AGENTS.md).")
endif()

add_subdirectory(switch)
