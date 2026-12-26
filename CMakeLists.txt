# SPDX-License-Identifier: GPL-2.0-only
# fpvNOW: low-latency FPV viewer. Copies in third_party: fpvDROID's decoder, wsdr-studio's merge modules and ExpressLRS decoder.
# Pinned submodules in external: the radio's waybeam-sdr (with the MediaTek cards' driver), waybeam-now.
cmake_minimum_required(VERSION 3.21)
project(fpvnow C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(FPVDROID ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fpvdroid)
set(STUDIO ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wsdr-studio)
set(WSDR ${CMAKE_CURRENT_SOURCE_DIR}/external/waybeam-sdr)
set(WAYBEAM ${CMAKE_CURRENT_SOURCE_DIR}/external/waybeam-now)
foreach(f ${WSDR}/external/devourer/CMakeLists.txt ${WAYBEAM}/CMakeLists.txt)
  if(NOT EXISTS ${f})
    message(FATAL_ERROR "submodules missing: git submodule update --init && git -C external/waybeam-sdr submodule update --init external/devourer")
  endif()
endforeach()
set(DEVOURER_DIR ${WSDR}/external/devourer) # (over the one an older build folder has in its cache, which stays for older commits)
add_subdirectory(${WSDR} waybeam-sdr EXCLUDE_FROM_ALL)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client wayland-egl egl glesv2)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
pkg_check_modules(FONTS REQUIRED IMPORTED_TARGET freetype2 fontconfig)
pkg_get_variable(WL_PROTOCOLS wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

# fpvDROID's decoder (and its HDZero one, for the OSD painter in it alone) and wsdr-studio's merge modules for it
add_subdirectory(${FPVDROID}/dsp fpvdroid)
add_library(kp STATIC ${STUDIO}/kp/line_quality.cpp ${STUDIO}/kp/field_merge.cpp)
target_link_libraries(kp PUBLIC fpvdroid::dsp fpvdroid::hdz)
target_compile_options(kp PRIVATE -ffast-math -O3)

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
target_include_directories(fpvdroid_extra PUBLIC ${FPVDROID}/dsp)
target_compile_options(fpvdroid_extra PRIVATE -O3)

# wsdr-studio's ExpressLRS decoder, built as it builds it
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
add_library(elrs STATIC ${STUDIO}/elrs.cpp)
target_link_libraries(elrs PUBLIC wsdrcore iqdsp PkgConfig::FFTW3F)
target_compile_options(elrs PRIVATE -O3 -fcx-limited-range)

# Digital video (src/h265.cpp): waybeam-now's RTP H.265 receiver, by itself (its tree has a devourer of its own, another
# one than waybeam-sdr's), and GStreamer around the graphics chip's decoder
add_library(now_h265 STATIC ${WAYBEAM}/src/h265_depay.cpp)
target_include_directories(now_h265 PRIVATE ${WAYBEAM}/include)
pkg_check_modules(GST REQUIRED IMPORTED_TARGET gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 gstreamer-allocators-1.0)

# ... and its link, now_link: a program of its own beside fpvnow (link_process.h), built in a tree of its own for the same reason
include(ExternalProject)
ExternalProject_Add(now_link BUILD_ALWAYS ON SOURCE_DIR ${WAYBEAM} BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/waybeam-now
                    CMAKE_ARGS -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}" -DNOW_PCIE=ON
                    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target now_link --parallel
                    INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_if_different <BINARY_DIR>/now_link ${CMAKE_CURRENT_BINARY_DIR}/now_link)

# The RTL8822CE's receiver (pci_card.h), a program of its own that runs as root: its devourer is waybeam-now's, built for PCIe. With it the
# script it only runs under, devourer's. (After now_link: each builds with every core, both at once take over 9 GB)
ExternalProject_Add(pci_rx BUILD_ALWAYS ON DEPENDS wsdr_fw now_link SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/pci_rx BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/pci_rx-build
                    CMAKE_ARGS -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                               -DWAYBEAM=${WAYBEAM} -DWSDR=${WSDR} -DWSDR_FW=${CMAKE_CURRENT_BINARY_DIR}/waybeam-sdr/fw
                    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target pci_rx --parallel
                    INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_if_different <BINARY_DIR>/pci_rx ${WAYBEAM}/third_party/devourer/tests/pcie_direct_run.py ${CMAKE_CURRENT_BINARY_DIR})

find_package(nlohmann_json 3 REQUIRED)
pkg_check_modules(WLCURSOR REQUIRED IMPORTED_TARGET wayland-cursor xkbcommon)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11) # (the window where there is no Wayland: the Deck's Game Mode)
add_executable(fpvnow src/main.cpp src/analog.cpp src/digital.cpp src/link_process.cpp src/usb_adapters.cpp src/h265.cpp src/sound.cpp src/recorder.cpp src/fm_sound.cpp src/decode.cpp src/scan.cpp src/window.cpp src/fine_lines.cpp src/window_wayland.cpp src/window_x11.cpp src/painter.cpp src/menu.cpp src/propwash.cpp src/settings.cpp src/elrs_links.cpp src/elrs_view.cpp src/crsf_serial.cpp src/uart_sticks.cpp src/stick_nav.cpp src/gamepad.cpp src/card.cpp src/mt_mode.cpp src/pci_card.cpp src/osd.cpp src/hud.cpp
               ${PROTO_SOURCES})
target_include_directories(fpvnow PRIVATE ${PROTO_OUT})
set_source_files_properties(src/usb_adapters.cpp src/link_process.cpp PROPERTIES INCLUDE_DIRECTORIES "${WAYBEAM}/src;${WAYBEAM}/include") # (its adapters: capabilities.h)
target_link_libraries(fpvnow PRIVATE wsdrcore kp fpvdroid_extra elrs now_h265 PkgConfig::GST nlohmann_json::nlohmann_json PkgConfig::WLCURSOR PkgConfig::WAYLAND PkgConfig::X11 PkgConfig::LIBUSB PkgConfig::FONTS Threads::Threads)
target_compile_options(fpvnow PRIVATE -Wall -Wextra)
# waybeam-sdr's mediatek/ (the MediaTek card's SDR driver and its up / down scripts; its driver built there: tools/build.sh)
if(FPVNOW_MT_SDR MATCHES "/external/mt-wifi-sdr$") # (the one an older build folder has in its cache)
  unset(FPVNOW_MT_SDR CACHE)
endif()
set(FPVNOW_MT_SDR "${CMAKE_CURRENT_SOURCE_DIR}/external/waybeam-sdr/mediatek" CACHE PATH "the mediatek folder whose tools/ switch the card")
target_compile_definitions(fpvnow PRIVATE FPVNOW_MT_SDR="${FPVNOW_MT_SDR}")
set_source_files_properties(src/fm_sound.cpp PROPERTIES COMPILE_OPTIONS "-O3;-fassociative-math;-fno-signed-zeros;-fno-trapping-math;-fno-math-errno") # (its filter, several samples at a time)
# The OSD's font (the HDZero goggles' Betaflight font, third_party/fpvdroid-osd), built into fpvnow by src/osd.cpp
set(OSD_FONT ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fpvdroid-osd/BTFL_000.bmp)
set_source_files_properties(src/osd.cpp PROPERTIES COMPILE_DEFINITIONS "FPVNOW_OSD_FONT=\"${OSD_FONT}\"" OBJECT_DEPENDS ${OSD_FONT})
# The HUD's (third_party/chakra-petch), by src/hud.cpp
set(HUD_FONTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/chakra-petch)
set_source_files_properties(src/hud.cpp PROPERTIES COMPILE_DEFINITIONS "FPVNOW_HUD_FONTS=\"${HUD_FONTS}\"" OBJECT_DEPENDS "${HUD_FONTS}/ChakraPetch-Medium.ttf;${HUD_FONTS}/ChakraPetch-SemiBold.ttf")

# Tests (ctest)
enable_testing()
add_executable(sound_trap_test tests/sound_trap_test.cpp)
target_compile_options(sound_trap_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME sound_trap COMMAND sound_trap_test)
add_executable(link_adapter_test tests/link_adapter_test.cpp src/usb_adapters.cpp)
target_include_directories(link_adapter_test PRIVATE ${WAYBEAM}/src ${WAYBEAM}/include)
target_link_libraries(link_adapter_test PRIVATE wsdrcore PkgConfig::LIBUSB)
target_compile_options(link_adapter_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME link_adapter COMMAND link_adapter_test)
add_executable(link_process_test tests/link_process_test.cpp src/link_process.cpp src/settings.cpp)
set_source_files_properties(tests/link_process_test.cpp PROPERTIES INCLUDE_DIRECTORIES "${WAYBEAM}/src;${WAYBEAM}/include")
target_link_libraries(link_process_test PRIVATE elrs kp fpvdroid_extra wsdrcore nlohmann_json::nlohmann_json PkgConfig::GST Threads::Threads)
target_compile_options(link_process_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME link_process COMMAND link_process_test)
add_executable(fine_lines_test tests/fine_lines_test.cpp src/fine_lines.cpp src/painter.cpp)
target_link_libraries(fine_lines_test PRIVATE kp PkgConfig::WAYLAND PkgConfig::FONTS)
target_compile_options(fine_lines_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME fine_lines COMMAND fine_lines_test)
add_executable(merge_test tests/merge_test.cpp)
target_link_libraries(merge_test PRIVATE kp)
target_compile_options(merge_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME merge COMMAND merge_test)
add_executable(elrs_test tests/elrs_test.cpp)
target_link_libraries(elrs_test PRIVATE elrs)
target_compile_options(elrs_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME elrs COMMAND elrs_test)
add_executable(stick_nav_test tests/stick_nav_test.cpp src/stick_nav.cpp)
target_link_libraries(stick_nav_test PRIVATE elrs PkgConfig::FONTS)
target_compile_options(stick_nav_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME stick_nav COMMAND stick_nav_test)
add_executable(menu_test tests/menu_test.cpp src/menu.cpp src/propwash.cpp src/settings.cpp)
target_include_directories(menu_test PRIVATE ${WAYBEAM}/src ${WAYBEAM}/include)
target_link_libraries(menu_test PRIVATE elrs nlohmann_json::nlohmann_json PkgConfig::FONTS)
target_compile_options(menu_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME menu COMMAND menu_test)
add_executable(elrs_links_test tests/elrs_links_test.cpp src/elrs_links.cpp)
target_link_libraries(elrs_links_test PRIVATE elrs kp fpvdroid_extra wsdrcore)
target_compile_options(elrs_links_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME elrs_links COMMAND elrs_links_test)
add_executable(crsf_serial_test tests/crsf_serial_test.cpp src/crsf_serial.cpp src/uart_sticks.cpp src/elrs_links.cpp src/stick_nav.cpp)
target_link_libraries(crsf_serial_test PRIVATE elrs kp fpvdroid_extra wsdrcore)
target_compile_options(crsf_serial_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME crsf_serial COMMAND crsf_serial_test)
add_executable(gamepad_test tests/gamepad_test.cpp src/gamepad.cpp)
target_compile_options(gamepad_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME gamepad COMMAND gamepad_test)
add_executable(settings_test tests/settings_test.cpp src/settings.cpp)
target_link_libraries(settings_test PRIVATE nlohmann_json::nlohmann_json)
target_compile_options(settings_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME settings COMMAND settings_test)
add_executable(no_signal_test tests/no_signal_test.cpp src/settings.cpp)
target_link_libraries(no_signal_test PRIVATE fpvdroid_extra nlohmann_json::nlohmann_json)
target_compile_options(no_signal_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME no_signal COMMAND no_signal_test)
add_executable(elrs_view_test tests/elrs_view_test.cpp src/elrs_view.cpp src/uart_sticks.cpp src/crsf_serial.cpp src/elrs_links.cpp src/stick_nav.cpp src/settings.cpp src/osd.cpp)
target_link_libraries(elrs_view_test PRIVATE elrs kp fpvdroid_extra wsdrcore nlohmann_json::nlohmann_json PkgConfig::FONTS)
target_compile_options(elrs_view_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME elrs_view COMMAND elrs_view_test)
add_executable(analog_adapters_test tests/analog_adapters_test.cpp src/analog.cpp src/usb_adapters.cpp src/decode.cpp src/fm_sound.cpp src/scan.cpp src/elrs_view.cpp src/uart_sticks.cpp src/crsf_serial.cpp src/elrs_links.cpp src/stick_nav.cpp src/settings.cpp src/osd.cpp)
target_include_directories(analog_adapters_test PRIVATE ${WAYBEAM}/src ${WAYBEAM}/include)
target_link_libraries(analog_adapters_test PRIVATE elrs kp fpvdroid_extra wsdrcore nlohmann_json::nlohmann_json PkgConfig::GST PkgConfig::FONTS Threads::Threads)
target_compile_options(analog_adapters_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME analog_adapters COMMAND analog_adapters_test)
add_executable(pci_feed_test tests/pci_feed_test.cpp)
target_compile_options(pci_feed_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME pci_feed COMMAND pci_feed_test)
add_executable(osd_boxes_test tests/osd_boxes_test.cpp src/osd.cpp)
target_link_libraries(osd_boxes_test PRIVATE elrs kp fpvdroid_extra wsdrcore nlohmann_json::nlohmann_json PkgConfig::FONTS)
target_compile_options(osd_boxes_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME osd_boxes COMMAND osd_boxes_test)
add_executable(hud_test tests/hud_test.cpp src/hud.cpp src/painter.cpp)
target_link_libraries(hud_test PRIVATE elrs kp PkgConfig::WAYLAND PkgConfig::FONTS)
target_compile_options(hud_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME hud COMMAND hud_test)
add_executable(timing_test tests/timing_test.cpp)
target_link_libraries(timing_test PRIVATE elrs kp fpvdroid_extra wsdrcore nlohmann_json::nlohmann_json PkgConfig::FONTS)
target_compile_options(timing_test PRIVATE -O2 -Wall -Wextra)
add_test(NAME timing COMMAND timing_test)
set_tests_properties(fine_lines hud PROPERTIES SKIP_RETURN_CODE 77) # (no graphics without a window)

# Measuring what is done to the picture (not built by default): fields out of the decoder, and Fine lines on them
add_executable(enhance_fields EXCLUDE_FROM_ALL tools/enhance_fields.cpp)
target_link_libraries(enhance_fields PRIVATE kp Threads::Threads)
target_compile_options(enhance_fields PRIVATE -O3 -ffast-math -fno-finite-math-only -Wall -Wextra)
add_executable(enhance_lines EXCLUDE_FROM_ALL tools/enhance_lines.cpp src/fine_lines.cpp src/painter.cpp)
target_link_libraries(enhance_lines PRIVATE kp PkgConfig::WAYLAND PkgConfig::FONTS)
target_compile_options(enhance_lines PRIVATE -O2 -Wall -Wextra)
