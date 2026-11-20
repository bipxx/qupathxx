# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_ome_zarr_writer LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The OME-Zarr writer requires Release /MD")
endif()
option(QUPATHXX_ZARR_WRITE_DIRECTORY "Build the OME-Zarr directory crop writer" OFF)
option(QUPATHXX_ZARR_WRITE_STACK "Build the OME-Zarr directory stack writer" OFF)
if(QUPATHXX_ZARR_WRITE_DIRECTORY AND QUPATHXX_ZARR_WRITE_STACK)
  message(FATAL_ERROR "Select one OME-Zarr writer profile")
endif()
if(QUPATHXX_ZARR_WRITE_STACK)
  set(target qpx_ome_zarr_stack_writer)
  set(format ome-zarr-stack)
  set(layout stack)
  set(container tczyx)
  set(abi 3)
elseif(QUPATHXX_ZARR_WRITE_DIRECTORY)
  set(target qpx_ome_zarr_directory_writer)
  set(format ome-zarr-directory)
  set(layout directory)
  set(container directory)
  set(abi 2)
else()
  set(target qpx_ome_zarr_writer)
  set(format ome-zarr)
  set(layout archive)
  set(container zip)
  set(abi 1)
endif()
set(provider "org.qupathxx.${format}-writer")
set(contract "ome-ngff05-zarr3-${container}-raw/1")
set(display_name "OME-Zarr raw crop ${layout} writer")
add_library(${target} MODULE writer.cpp)
set_target_properties(${target} PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(${target} PRIVATE cxx_std_17)
target_compile_definitions(${target} PRIVATE QPX_FORMAT_PLUGIN_EXPORTS _CRT_SECURE_NO_WARNINGS
  "QPX_ZARR_WRITER_ABI=${abi}" "QPX_ZARR_PROVIDER=\"${provider}\"" "QPX_ZARR_FORMAT=\"${format}\""
  "QPX_ZARR_DISPLAY_NAME=\"${display_name}\"" "QPX_ZARR_CONTRACT=\"${contract}\"")
target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(${target} PRIVATE ../../cpp/include)
add_custom_command(TARGET ${target} POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:${target}>" "-DMODULE_NAME=${target}.dll"
  "-DPROVIDER_ID=${provider}" "-DFORMAT_ID=${format}"
  "-DDOMAIN=image-write" "-DDISPLAY_NAME=${display_name}"
  "-DCONTRACT=${contract}" "-DABI=${abi}" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:${target}>/${format}-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../format-common/write_manifest.cmake" VERBATIM)
