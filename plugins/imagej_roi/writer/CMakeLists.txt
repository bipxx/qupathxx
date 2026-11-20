# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_imagej_roi_writer LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The ImageJ ROI writer requires Release /MD")
endif()
add_library(qpx_imagej_roi_writer MODULE writer.cpp)
set_target_properties(qpx_imagej_roi_writer PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(qpx_imagej_roi_writer PRIVATE cxx_std_17)
target_compile_definitions(qpx_imagej_roi_writer PRIVATE QPX_FORMAT_PLUGIN_EXPORTS _CRT_SECURE_NO_WARNINGS)
target_compile_options(qpx_imagej_roi_writer PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(qpx_imagej_roi_writer PRIVATE ../../../cpp/include)
add_custom_command(TARGET qpx_imagej_roi_writer POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:qpx_imagej_roi_writer>" "-DMODULE_NAME=qpx_imagej_roi_writer.dll"
  "-DPROVIDER_ID=org.qupathxx.imagej-roi-writer" "-DFORMAT_ID=imagej-roi-zip"
  "-DDOMAIN=annotation-write" "-DDISPLAY_NAME=ImageJ ROI ZIP writer"
  "-DCONTRACT=imagej-pixel-roi-zip-writer/1" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:qpx_imagej_roi_writer>/imagej-roi-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../../format-common/write_manifest.cmake" VERBATIM)
