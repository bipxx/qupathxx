# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_tiff_label_writer LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The TIFF label writer requires Release /MD")
endif()
add_library(qpx_tiff_label_writer MODULE writer.cpp)
set_target_properties(qpx_tiff_label_writer PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(qpx_tiff_label_writer PRIVATE cxx_std_17)
target_compile_definitions(qpx_tiff_label_writer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN QPX_FORMAT_PLUGIN_EXPORTS
  _CRT_SECURE_NO_WARNINGS)
target_compile_options(qpx_tiff_label_writer PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(qpx_tiff_label_writer PRIVATE ../../cpp/include)
add_custom_command(TARGET qpx_tiff_label_writer POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:qpx_tiff_label_writer>" "-DMODULE_NAME=qpx_tiff_label_writer.dll"
  "-DPROVIDER_ID=org.qupathxx.tiff-label-writer" "-DFORMAT_ID=tiff-label"
  "-DDOMAIN=label-write" "-DDISPLAY_NAME=TIFF label writer"
  "-DCONTRACT=tiff-single-plane-integer-labels/1" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:qpx_tiff_label_writer>/tiff-label-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../format-common/write_manifest.cmake" VERBATIM)
