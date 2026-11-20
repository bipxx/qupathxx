# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_wkt_wkb_writers LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The WKT/WKB writers require Release /MD")
endif()
foreach(encoding IN ITEMS wkt wkb)
  set(target qpx_${encoding}_annotation_writer)
  set(provider org.qupathxx.${encoding}-annotation-writer)
  set(format ${encoding}-polygon)
  set(contract image-pixel-${encoding}-polygon/1)
  string(TOUPPER "${encoding}" upper)
  set(display "${upper} image-pixel polygon writer")
  add_library(${target} MODULE writer.cpp)
  set_target_properties(${target} PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_compile_definitions(${target} PRIVATE QPX_FORMAT_PLUGIN_EXPORTS "QPX_${upper}_OUTPUT"
    "QPX_PROVIDER=\"${provider}\"" "QPX_FORMAT=\"${format}\""
    "QPX_CONTRACT=\"${contract}\"" "QPX_DISPLAY=\"${display}\"")
  target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
  target_include_directories(${target} PRIVATE ../../../cpp/include)
  add_custom_command(TARGET ${target} POST_BUILD COMMAND "${CMAKE_COMMAND}"
    "-DMODULE_FILE=$<TARGET_FILE:${target}>" "-DMODULE_NAME=${target}.dll"
    "-DPROVIDER_ID=${provider}" "-DFORMAT_ID=${format}" "-DDISPLAY_NAME=${display}"
    "-DDOMAIN=annotation-write" "-DABI=3" "-DCONTRACT=${contract}" "-DPROFILE=windows-x64-msvc1944-release-md"
    "-DOUTPUT=$<TARGET_FILE_DIR:${target}>/${encoding}-annotation-writer-plugins.json"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/../../format-common/write_manifest.cmake" VERBATIM)
endforeach()
