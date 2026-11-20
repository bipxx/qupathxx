# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_png_writer LANGUAGES CXX)
option(QUPATHXX_PNG_WRITE_RGB "Build the truecolor crop writer profile" OFF)
option(QUPATHXX_PNG_WRITE_RGBA "Build the straight-alpha truecolor crop writer profile" OFF)
if(QUPATHXX_PNG_WRITE_RGB AND QUPATHXX_PNG_WRITE_RGBA)
  message(FATAL_ERROR "Select one PNG crop writer profile")
endif()
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The PNG writer requires Release /MD")
endif()
if(QUPATHXX_PNG_WRITE_RGBA)
  set(target qpx_png_rgba_writer)
  set(format png-rgba)
  set(layout straight-alpha)
  set(color_type 6)
elseif(QUPATHXX_PNG_WRITE_RGB)
  set(target qpx_png_rgb_writer)
  set(format png-rgb)
  set(layout truecolor)
  set(color_type 2)
else()
  set(target qpx_png_writer)
  set(format png-gray)
  set(layout grayscale)
  set(color_type 0)
endif()
set(provider "org.qupathxx.${format}-writer")
set(contract "png-${layout}-raw/1")
set(display_name "PNG ${layout} raw crop writer")
add_library(${target} MODULE writer.cpp)
set_target_properties(${target} PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(${target} PRIVATE cxx_std_17)
target_compile_definitions(${target} PRIVATE QPX_FORMAT_PLUGIN_EXPORTS _CRT_SECURE_NO_WARNINGS
  "QPX_PNG_PROVIDER=\"${provider}\"" "QPX_PNG_FORMAT=\"${format}\"" "QPX_PNG_CONTRACT=\"${contract}\""
  "QPX_PNG_DISPLAY_NAME=\"${display_name}\"" "QPX_PNG_COLOR_TYPE=${color_type}")
target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(${target} PRIVATE ../../cpp/include)
add_custom_command(TARGET ${target} POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:${target}>" "-DMODULE_NAME=${target}.dll"
  "-DPROVIDER_ID=${provider}" "-DFORMAT_ID=${format}"
  "-DDOMAIN=image-write" "-DDISPLAY_NAME=${display_name}"
  "-DCONTRACT=${contract}" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:${target}>/${format}-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../format-common/write_manifest.cmake" VERBATIM)
