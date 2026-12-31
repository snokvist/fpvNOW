# radxa_live: ../README.md. For the board only.
#   WSDR   waybeam-sdr's tree with src/aic8800.cpp        DRM_INCLUDE, DRM_LIB   libdrm's headers and the board's libdrm.so.2
cmake_minimum_required(VERSION 3.21)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
project(radxa_live CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -g")
add_subdirectory(../../third_party/fpvdroid/dsp fpvdroid)
add_executable(radxa_live live.cpp screen.cpp ${WSDR}/src/aic8800.cpp)
target_compile_options(radxa_live PRIVATE -Wall -Wextra)
target_include_directories(radxa_live PRIVATE ../../third_party/fpvdroid/dsp ${WSDR}/src ${DRM_INCLUDE})
target_link_libraries(radxa_live PRIVATE fpvdroid_dsp pthread ${DRM_LIB})
