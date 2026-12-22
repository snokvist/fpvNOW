# SPDX-License-Identifier: GPL-2.0-only
# wsdr-fpv: low-latency analog FPV viewer. The decoder is wsdr-studio's (fpvDROID's, vendored there, and the merge
# modules beside it), the radio wifi-sdr: both from the pinned submodule external/wsdr-studio, not copied.
cmake_minimum_required(VERSION 3.21)
project(wsdr_fpv C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(STUDIO ${CMAKE_CURRENT_SOURCE_DIR}/external/wsdr-studio)
if(NOT EXISTS ${STUDIO}/external/wifi-sdr/CMakeLists.txt)
  message(FATAL_ERROR "submodules missing: git submodule update --init --recursive")
endif()
add_subdirectory(${STUDIO}/external/wifi-sdr wifi-sdr EXCLUDE_FROM_ALL)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client wayland-egl egl glesv2)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
pkg_check_modules(FONTS REQUIRED IMPORTED_TARGET freetype2 fontconfig)
pkg_get_variable(WL_PROTOCOLS wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

# fpvDROID's decoder and the merge modules, built as wsdr-studio builds them (-ffast-math, -O3)
file(GLOB FPVDROID_DSP ${STUDIO}/third_party/fpvdroid/*.cpp)
add_library(fpvdroid STATIC ${FPVDROID_DSP} ${STUDIO}/src/kp/line_quality.cpp ${STUDIO}/src/kp/field_merge.cpp)
target_compile_options(fpvdroid PRIVATE -ffast-math -O3)

# The Wayland protocols the window uses
set(PROTO_OUT ${CMAKE_CURRENT_BINARY_DIR}/proto)
file(MAKE_DIRECTORY ${PROTO_OUT})
set(PROTO_SOURCES)
foreach(p stable/xdg-shell/xdg-shell stable/presentation-time/presentation-time staging/tearing-control/tearing-control-v1)
  get_filename_component(name ${p} NAME)
  add_custom_command(OUTPUT ${PROTO_OUT}/${name}-client-protocol.h ${PROTO_OUT}/${name}-protocol.c
                     COMMAND ${WAYLAND_SCANNER} client-header ${WL_PROTOCOLS}/${p}.xml ${PROTO_OUT}/${name}-client-protocol.h
                     COMMAND ${WAYLAND_SCANNER} private-code ${WL_PROTOCOLS}/${p}.xml ${PROTO_OUT}/${name}-protocol.c
                     DEPENDS ${WL_PROTOCOLS}/${p}.xml)
  list(APPEND PROTO_SOURCES ${PROTO_OUT}/${name}-client-protocol.h ${PROTO_OUT}/${name}-protocol.c)
endforeach()

add_executable(wsdr-fpv src/main.cpp src/decode.cpp src/window.cpp src/painter.cpp third_party/fpvdroid-render/no_signal.cpp ${PROTO_SOURCES})
target_include_directories(wsdr-fpv PRIVATE ${PROTO_OUT})
target_link_libraries(wsdr-fpv PRIVATE wsdrcore fpvdroid PkgConfig::WAYLAND PkgConfig::LIBUSB PkgConfig::FONTS Threads::Threads)
target_compile_options(wsdr-fpv PRIVATE -Wall -Wextra)
