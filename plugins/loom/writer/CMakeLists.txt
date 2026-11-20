# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_loom_writer LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The Loom writer requires Release /MD")
endif()
set(QUPATHXX_WRITER_INPUTS "" CACHE PATH "Exact static inputs with lib and sdk_abi.hpp.in")
set(HDF5_INCLUDE "" CACHE PATH "Exact HDF5 2.2.0 source headers")
set(HDF5_GENERATED_INCLUDE "" CACHE PATH "Matching HDF5 generated headers")
set(ZLIB_INCLUDE "" CACHE PATH "Matching prefixed zlib headers")
set(deps "${QUPATHXX_WRITER_INPUTS}/lib")
set(sdk_abi "${CMAKE_CURRENT_BINARY_DIR}/generated/qupathxx/sdk_abi.hpp")
configure_file("${QUPATHXX_WRITER_INPUTS}/sdk_abi.hpp.in" "${sdk_abi}" @ONLY)
file(SHA256 "${sdk_abi}" abi_sha)
file(SHA256 "${deps}/qpx-hdf5.lib" hdf5_sha)
file(SHA256 "${deps}/qpx-zlib.lib" zlib_sha)
file(SHA256 "${HDF5_GENERATED_INCLUDE}/H5pubconf.h" hdf5_config)
file(SHA256 "${ZLIB_INCLUDE}/zconf.h" zlib_config)
if(NOT abi_sha STREQUAL "45834ee3da1e22c1e2edc6a194f11025cf3bb4a6f435263233503fe381fe48cf" OR
   NOT hdf5_sha STREQUAL "ef5a6cfebd2fd9d5bf2b5f449980fcf8676cb64fc42048e952f3c9f3b272f43c" OR
   NOT zlib_sha STREQUAL "4ec525ee88a54ccf5d33ef1a5c8105533ad19f0ac946b71b52c8a824cbefb63d" OR
   NOT hdf5_config STREQUAL "e980d2826a23809a3640549fecd587868644c494b1ea6e0ddc4640eed7562f77" OR
   NOT zlib_config STREQUAL "ae13d72e1dbe3d06a5a1b87a902d1c17bfe9a66ee728ba19a591eb21d16663da")
  message(FATAL_ERROR "Use the admitted HDF5, prefixed zlib and ABI inputs")
endif()

add_library(qpx_loom_writer MODULE writer.cpp)
set_target_properties(qpx_loom_writer PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(qpx_loom_writer PRIVATE cxx_std_17)
target_compile_definitions(qpx_loom_writer PRIVATE H5_BUILT_AS_STATIC_LIB NOMINMAX WIN32_LEAN_AND_MEAN
  QPX_FORMAT_PLUGIN_EXPORTS _CRT_SECURE_NO_WARNINGS)
target_compile_options(qpx_loom_writer PRIVATE /utf-8 /W4 /permissive- "/FI${sdk_abi}")
target_include_directories(qpx_loom_writer PRIVATE ../../../cpp/include "${HDF5_INCLUDE}"
  "${HDF5_GENERATED_INCLUDE}" "${HDF5_INCLUDE}/H5FDsubfiling" "${ZLIB_INCLUDE}")
target_link_libraries(qpx_loom_writer PRIVATE "${deps}/qpx-hdf5.lib" "${deps}/qpx-zlib.lib" shlwapi)
add_custom_command(TARGET qpx_loom_writer POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:qpx_loom_writer>" "-DMODULE_NAME=qpx_loom_writer.dll"
  "-DPROVIDER_ID=org.qupathxx.loom-writer" "-DFORMAT_ID=loom"
  "-DDOMAIN=matrix-write" "-DDISPLAY_NAME=Loom 3 writer"
  "-DCONTRACT=loom3-typed-matrix-writer/1" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:qpx_loom_writer>/loom-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../../format-common/write_manifest.cmake" VERBATIM)
