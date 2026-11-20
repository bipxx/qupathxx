# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
project(qupathxx_h5ad_writer LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT MSVC_VERSION STREQUAL "1944")
  message(FATAL_ERROR "Use Windows x64 MSVC1944")
endif()
if(CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Supported configuration" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
  message(FATAL_ERROR "The H5AD writer requires Release /MD")
endif()
find_package(qupathxx 0.1.0 CONFIG REQUIRED COMPONENTS core)
get_target_property(core qupathxx::core IMPORTED_LOCATION_RELEASE)
get_filename_component(libdir "${core}" DIRECTORY)
set(HDF5_INCLUDE "" CACHE PATH "Exact HDF5 2.2.0 source headers")
set(HDF5_GENERATED_INCLUDE "" CACHE PATH "Matching HDF5 generated headers")
set(ZLIB_INCLUDE "" CACHE PATH "Matching prefixed zlib headers")
foreach(path "${HDF5_INCLUDE}/hdf5.h" "${HDF5_GENERATED_INCLUDE}/H5pubconf.h" "${ZLIB_INCLUDE}/zconf.h")
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Missing retained H5AD writer input: ${path}")
  endif()
endforeach()
file(SHA256 "${libdir}/deps/qpx-hdf5.lib" hdf5_sha)
file(SHA256 "${libdir}/deps/qpx-zlib.lib" zlib_sha)
file(SHA256 "${HDF5_GENERATED_INCLUDE}/H5pubconf.h" config_sha)
if(NOT hdf5_sha STREQUAL "ef5a6cfebd2fd9d5bf2b5f449980fcf8676cb64fc42048e952f3c9f3b272f43c" OR
   NOT zlib_sha STREQUAL "4ec525ee88a54ccf5d33ef1a5c8105533ad19f0ac946b71b52c8a824cbefb63d" OR
   NOT config_sha STREQUAL "e980d2826a23809a3640549fecd587868644c494b1ea6e0ddc4640eed7562f77")
  message(FATAL_ERROR "Use the admitted HDF5 and prefixed zlib SDK inputs")
endif()
file(READ "${ZLIB_INCLUDE}/zconf.h" zconf)
if(NOT zconf MATCHES "#define Z_PREFIX 1")
  message(FATAL_ERROR "The H5AD writer requires the matching prefixed zlib headers")
endif()
add_library(qpx_h5ad_writer MODULE writer.cpp)
set_target_properties(qpx_h5ad_writer PROPERTIES PREFIX "" MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_features(qpx_h5ad_writer PRIVATE cxx_std_17)
target_compile_definitions(qpx_h5ad_writer PRIVATE H5_BUILT_AS_STATIC_LIB
  NOMINMAX WIN32_LEAN_AND_MEAN QPX_FORMAT_PLUGIN_EXPORTS _CRT_SECURE_NO_WARNINGS)
target_compile_options(qpx_h5ad_writer PRIVATE /utf-8 /W4 /permissive-)
target_include_directories(qpx_h5ad_writer PRIVATE ../../cpp/include "${HDF5_INCLUDE}"
  "${HDF5_GENERATED_INCLUDE}" "${HDF5_INCLUDE}/H5FDsubfiling" "${ZLIB_INCLUDE}")
target_link_libraries(qpx_h5ad_writer PRIVATE qupathxx::core)
add_custom_command(TARGET qpx_h5ad_writer POST_BUILD COMMAND "${CMAKE_COMMAND}"
  "-DMODULE_FILE=$<TARGET_FILE:qpx_h5ad_writer>" "-DMODULE_NAME=qpx_h5ad_writer.dll"
  "-DPROVIDER_ID=org.qupathxx.h5ad-writer" "-DFORMAT_ID=h5ad"
  "-DDOMAIN=matrix-write" "-DDISPLAY_NAME=AnnData H5AD writer"
  "-DCONTRACT=anndata-csr-writer/1" "-DPROFILE=windows-x64-msvc1944-release-md"
  "-DOUTPUT=$<TARGET_FILE_DIR:qpx_h5ad_writer>/h5ad-writer-plugins.json"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/../format-common/write_manifest.cmake" VERBATIM)

option(QUPATHXX_TEST_H5AD_WRITER "Build native H5AD writer ABI probe" OFF)
if(QUPATHXX_TEST_H5AD_WRITER)
  add_executable(qpx_h5ad_writer_probe probe.cpp)
  target_compile_features(qpx_h5ad_writer_probe PRIVATE cxx_std_17)
  target_compile_options(qpx_h5ad_writer_probe PRIVATE /utf-8)
  target_include_directories(qpx_h5ad_writer_probe PRIVATE ../../cpp/include)
  add_executable(qpx_h5ad_writer_native_check native_check.cpp)
  set_target_properties(qpx_h5ad_writer_native_check PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
  target_compile_features(qpx_h5ad_writer_native_check PRIVATE cxx_std_17)
  target_link_libraries(qpx_h5ad_writer_native_check PRIVATE qupathxx::core)
  qupathxx_stage_runtime(qpx_h5ad_writer_native_check)
endif()
