# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_ome_roi_writer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_library(qpx_ome_roi_writer MODULE writer.cpp)
target_include_directories(qpx_ome_roi_writer PRIVATE ../../../cpp/include)
target_compile_definitions(qpx_ome_roi_writer PRIVATE QPX_FORMAT_PLUGIN_EXPORTS)
set_target_properties(qpx_ome_roi_writer PROPERTIES PREFIX "")
if(MSVC)
  target_compile_definitions(qpx_ome_roi_writer PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(qpx_ome_roi_writer PRIVATE /utf-8 /W4 /permissive-)
endif()
if(WIN32 AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" AND MSVC_VERSION STREQUAL "1944")
  if(CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
  elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR "The Windows OME ROI writer requires Release /MD")
  endif()
  set_target_properties(qpx_ome_roi_writer PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
  target_compile_definitions(qpx_ome_roi_writer PRIVATE QPX_OME_WRITER_PROFILE="windows-x64-msvc1944-release-md")
  add_custom_command(TARGET qpx_ome_roi_writer POST_BUILD COMMAND "${CMAKE_COMMAND}"
    "-DMODULE_FILE=$<TARGET_FILE:qpx_ome_roi_writer>" "-DMODULE_NAME=qpx_ome_roi_writer.dll"
    "-DPROVIDER_ID=org.qupathxx.ome-roi-writer" "-DFORMAT_ID=ome-roi-xml"
    "-DDOMAIN=annotation-write" "-DDISPLAY_NAME=OME ROI XML writer"
    "-DCONTRACT=ome-2016-06-vector-roi-writer/1" "-DPROFILE=windows-x64-msvc1944-release-md"
    "-DOUTPUT=$<TARGET_FILE_DIR:qpx_ome_roi_writer>/ome-roi-writer-plugins.json"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/../../format-common/write_manifest.cmake" VERBATIM)
else()
  target_compile_definitions(qpx_ome_roi_writer PRIVATE QPX_OME_WRITER_PROFILE="source-validation")
endif()

option(QUPATHXX_TEST_OME_ROI_WRITER "Build the native writer ABI validation probe" OFF)
if(QUPATHXX_TEST_OME_ROI_WRITER)
  add_executable(qpx_ome_roi_writer_probe probe.cpp)
  target_include_directories(qpx_ome_roi_writer_probe PRIVATE ../../../cpp/include)
  target_link_libraries(qpx_ome_roi_writer_probe PRIVATE ${CMAKE_DL_LIBS})
  if(MSVC)
    target_compile_options(qpx_ome_roi_writer_probe PRIVATE /utf-8)
  endif()
endif()
