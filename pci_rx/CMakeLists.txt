# SPDX-License-Identifier: GPL-2.0-only
# pci_rx (main.cpp), in a tree of its own: its devourer is waybeam-now's vendored one (WAYBEAM), its stream waybeam-sdr's
# (WSDR, sources as they are; WSDR_FW: its on-chip programs, built there).
cmake_minimum_required(VERSION 3.21)
project(pci_rx C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

foreach(opt JAGUAR1 8814 JAGUAR2_8821C JAGUAR2_8822B JAGUAR3_8822E 8733B KESTREL_8852B KESTREL_8852C)
  set(DEVOURER_${opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(DEVOURER_JAGUAR3_8822C ON CACHE BOOL "" FORCE)
set(DEVOURER_PCIE ON CACHE BOOL "" FORCE)
add_subdirectory(${WAYBEAM}/third_party/devourer devourer EXCLUDE_FROM_ALL)

# (copied: an #include "session.h" or "bulkin88xx.h" in them is then this folder's, not the one beside them there)
set(STREAM stream_cu.cpp stream_cu.h stream88xx.h c2h88xx.cpp c2h88xx.h cpu8822c.cpp cpu8822c.h la88xx.cpp la88xx.h rtlreg.cpp rtlreg.h)
set(SOURCES)
foreach(f ${STREAM})
  configure_file(${WSDR}/src/${f} ${CMAKE_CURRENT_BINARY_DIR}/wsdr/${f} COPYONLY)
  if(f MATCHES "cpp$")
    list(APPEND SOURCES ${CMAKE_CURRENT_BINARY_DIR}/wsdr/${f})
  endif()
endforeach()
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/wsdr/rtlreg.cpp PROPERTIES COMPILE_DEFINITIONS libusb_control_transfer=wsdr_pcie_transfer)
add_executable(pci_rx main.cpp ${SOURCES})
target_include_directories(pci_rx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/wsdr ${WSDR_FW})
target_link_libraries(pci_rx PRIVATE devourer)
target_compile_options(pci_rx PRIVATE -Wall -Wextra)
# For measurements (steps.cpp): not built by itself
add_executable(pci_steps EXCLUDE_FROM_ALL steps.cpp ${SOURCES})
target_include_directories(pci_steps PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/wsdr ${WSDR_FW})
target_link_libraries(pci_steps PRIVATE devourer)
