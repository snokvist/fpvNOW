# SPDX-License-Identifier: GPL-2.0-only
# fpvNOW: low-latency analog FPV viewer. The decoder is wsdr-studio's (fpvDROID's, vendored there, and the merge
# modules beside it), the radio wifi-sdr: both from the pinned submodule external/wsdr-studio, not copied.
cmake_minimum_required(VERSION 3.21)
project(fpvnow C CXX)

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

# fpvDROID's NO SIGNAL card and scan plan (third_party/fpvdroid-extra), against its decoder's spectrum.h
add_library(fpvdroid_extra STATIC third_party/fpvdroid-extra/no_signal.cpp third_party/fpvdroid-extra/scan.cpp)
target_include_directories(fpvdroid_extra PRIVATE ${STUDIO}/third_party/fpvdroid)
target_compile_options(fpvdroid_extra PRIVATE -O3)

# wsdr-studio's ExpressLRS decoder (src/elrs.cpp there), built as it builds it
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
add_library(elrs STATIC ${STUDIO}/src/elrs.cpp)
target_link_libraries(elrs PUBLIC wsdrcore iqdsp PkgConfig::FFTW3F)
target_compile_options(elrs PRIVATE -O3 -fcx-limited-range)

# Digital video (src/h265.cpp): waybeam-now's RTP H.265 receiver, by itself (its tree has a devourer of its own, another
# one than wifi-sdr's), and GStreamer around the graphics chip's decoder
set(WAYBEAM ${CMAKE_CURRENT_SOURCE_DIR}/external/waybeam-now)
add_library(now_h265 STATIC ${WAYBEAM}/src/h265_depay.cpp)
target_include_directories(now_h265 PRIVATE ${WAYBEAM}/include)
pkg_check_modules(GST REQUIRED IMPORTED_TARGET gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 gstreamer-allocators-1.0)

# ... and its link, now_link: a program of its own beside fpvnow (link_process.h), built in a tree of its own for the same reason
# Until OpenIPC/devourer #630 is merged and in waybeam-now: from a copy with that fix in its devourer (76f5766: an 8812BU
# that stops transmitting until the link is started again). A copy for each waybeam-now commit and each fix (after moving
# waybeam-now: cmake -S . -B build again). Then: this goes, and third_party/devourer-630, and SOURCE_DIR is ${WAYBEAM} again
set(FIX ${CMAKE_CURRENT_SOURCE_DIR}/third_party/devourer-630/fix.patch)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${FIX})
execute_process(COMMAND git -C ${WAYBEAM} rev-parse --short HEAD OUTPUT_VARIABLE NOW_REV OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
file(SHA256 ${FIX} FIX_SUM)
string(SUBSTRING ${FIX_SUM} 0 8 FIX_SUM)
set(NOW_COPY ${CMAKE_CURRENT_BINARY_DIR}/waybeam-now-${NOW_REV}-${FIX_SUM})
include(ExternalProject)
ExternalProject_Add(now_link BUILD_ALWAYS ON SOURCE_DIR ${NOW_COPY}/src BINARY_DIR ${NOW_COPY}/build STAMP_DIR ${NOW_COPY}/stamp
                    DOWNLOAD_COMMAND ${CMAKE_COMMAND} -E copy_directory ${WAYBEAM} <SOURCE_DIR>
                    PATCH_COMMAND patch -p1 -d <SOURCE_DIR>/third_party/devourer -i ${FIX}
                    CMAKE_ARGS -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target now_link --parallel
                    INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_if_different <BINARY_DIR>/now_link ${CMAKE_CURRENT_BINARY_DIR}/now_link)

find_package(nlohmann_json 3 REQUIRED)
pkg_check_modules(WLCURSOR REQUIRED IMPORTED_TARGET wayland-cursor xkbcommon)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11) # (the window where there is no Wayland: the Deck's Game Mode)
add_executable(fpvnow src/main.cpp src/analog.cpp src/digital.cpp src/link_process.cpp src/usb_adapters.cpp src/h265.cpp src/sound.cpp src/recorder.cpp src/fm_sound.cpp src/decode.cpp src/scan.cpp src/window.cpp src/window_wayland.cpp src/window_x11.cpp src/painter.cpp src/menu.cpp src/settings.cpp src/elrs_links.cpp src/mt_mode.cpp src/osd.cpp
               third_party/fpvdroid-osd/osd_draw.cpp ${PROTO_SOURCES})
target_include_directories(fpvnow PRIVATE ${PROTO_OUT} ${STUDIO}/third_party/fpvdroid)
target_link_libraries(fpvnow PRIVATE wsdrcore fpvdroid fpvdroid_extra elrs now_h265 PkgConfig::GST nlohmann_json::nlohmann_json PkgConfig::WLCURSOR PkgConfig::WAYLAND PkgConfig::X11 PkgConfig::LIBUSB PkgConfig::FONTS Threads::Threads)
target_compile_options(fpvnow PRIVATE -Wall -Wextra)
# mt-wifi-sdr (the MediaTek card's SDR driver and its up / down scripts; its driver built there: tools/build.sh)
set(FPVNOW_MT_SDR "${CMAKE_CURRENT_SOURCE_DIR}/external/mt-wifi-sdr" CACHE PATH "mt-wifi-sdr checkout whose tools/ switch the card")
target_compile_definitions(fpvnow PRIVATE FPVNOW_MT_SDR="${FPVNOW_MT_SDR}")
set_source_files_properties(src/fm_sound.cpp PROPERTIES COMPILE_OPTIONS "-O3;-fassociative-math;-fno-signed-zeros;-fno-trapping-math;-fno-math-errno") # (its filter, several samples at a time)
# The OSD's font (the HDZero goggles' Betaflight font, third_party/fpvdroid-osd), built into fpvnow by src/osd.cpp
set(OSD_FONT ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fpvdroid-osd/BTFL_000.bmp)
set_source_files_properties(src/osd.cpp PROPERTIES COMPILE_DEFINITIONS "FPVNOW_OSD_FONT=\"${OSD_FONT}\"" OBJECT_DEPENDS ${OSD_FONT})
