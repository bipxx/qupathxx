# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_ome_tiff_writer LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The OME-TIFF writer requires Release /MD")
endif()
option(QUPATHXX_OME_TIFF_WRITE_STACK "Build the OME-TIFF stack writer" OFF)
option(QUPATHXX_OME_TIFF_WRITE_BIGTIFF "Build the OME-BigTIFF stack writer" OFF)
if(QUPATHXX_OME_TIFF_WRITE_BIGTIFF)
  set(target qpx_ome_bigtiff_stack_writer)
  set(format ome-bigtiff-stack)
  set(abi 4)
  set(display "OME-BigTIFF raw stack writer")
  set(contract ome-bigtiff-2016-06-xyczt-raw/1)
elseif(QUPATHXX_OME_TIFF_WRITE_STACK)
  set(target qpx_ome_tiff_stack_writer)
  set(format ome-tiff-stack)
  set(abi 4)
  set(display "OME-TIFF raw stack writer")
  set(contract ome-tiff-2016-06-xyczt-raw/1)
else()
  set(target qpx_ome_tiff_writer)
  set(format ome-tiff)
  set(abi 1)
  set(display "OME-TIFF raw region writer")
  set(contract ome-tiff-2016-06-planar-raw/1)
endif()
set(provider "org.qupathxx.${format}-writer")
add_library(${target} MODULE writer.cpp)
if(QUPATHXX_OME_TIFF_WRITE_BIGTIFF)
  target_compile_definitions(${target} PRIVATE QPX_TIFF_BIGTIFF)
endif()
set_target_properties(${target} PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(${target} PRIVATE cxx_std_17)
target_compile_definitions(${target} PRIVATE QPX_FORMAT_PLUGIN_EXPORTS _CRT_SECURE_NO_WARNINGS
  "QPX_TIFF_WRITER_ABI=${abi}" "QPX_TIFF_PROVIDER=\"${provider}\"" "QPX_TIFF_FORMAT=\"${format}\""
  "QPX_TIFF_DISPLAY=\"${display}\"" "QPX_TIFF_CONTRACT=\"${contract}\"")
target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(${target} PRIVATE ../../cpp/include)
add_custom_command(TARGET ${target} POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:${target}>" "-DMODULE_NAME=${target}.dll"
  "-DPROVIDER_ID=${provider}" "-DFORMAT_ID=${format}"
  "-DDOMAIN=image-write" "-DDISPLAY_NAME=${display}"
  "-DCONTRACT=${contract}" "-DABI=${abi}" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:${target}>/${format}-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../format-common/write_manifest.cmake" VERBATIM)
