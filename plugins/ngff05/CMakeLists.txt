# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.24)
option(QUPATHXX_NGFF05_LABELS "Build the separate NGFF 0.5 integral-label provider" OFF)
option(QUPATHXX_NGFF05_HCS "Build the separate NGFF 0.5 high-content screening provider" OFF)
option(QUPATHXX_NGFF05_COLLECTION "Build the separate NGFF 0.5 image collection provider" OFF)
if((QUPATHXX_NGFF05_LABELS AND QUPATHXX_NGFF05_HCS) OR
   (QUPATHXX_NGFF05_COLLECTION AND (QUPATHXX_NGFF05_LABELS OR QUPATHXX_NGFF05_HCS)))
  message(FATAL_ERROR "Select one NGFF 0.5 provider variant per build directory")
endif()
if(QUPATHXX_NGFF05_LABELS)
  project(qupathxx_ngff05_labels_plugin VERSION 1.0.0 LANGUAGES C CXX)
  set(qpx_image_target qpx_ngff05_labels_plugin)
  set(qpx_image_source ../ngff_labels/ngff_labels.cpp)
  set(qpx_image_id org.qupathxx.ngff05-labels)
  set(qpx_image_name "OME NGFF 0.5 integral labels")
  set(qpx_image_contract ngff05-zarr3-integral-labels/1)
  set(qpx_image_manifest_name ngff05-label-reader-plugins.json)
  set(qpx_image_label_description ON)
elseif(QUPATHXX_NGFF05_HCS)
  project(qupathxx_ngff05_hcs_plugin VERSION 1.0.0 LANGUAGES C CXX)
  set(qpx_image_target qpx_ngff05_hcs_plugin)
  set(qpx_image_source hcs.cpp)
  set(qpx_image_id org.qupathxx.ngff05-hcs)
  set(qpx_image_name "OME-Zarr NGFF 0.5 Screening Plate")
  set(qpx_image_contract ngff05-zarr3-hcs-field/1)
  set(qpx_image_manifest_name ngff05-hcs-reader-plugins.json)
elseif(QUPATHXX_NGFF05_COLLECTION)
  project(qupathxx_ngff05_collection_plugin VERSION 1.0.0 LANGUAGES C CXX)
  set(qpx_image_target qpx_ngff05_collection_plugin)
  set(qpx_image_source collection.cpp)
  set(qpx_image_id org.qupathxx.ngff05-collection)
  set(qpx_image_name "OME-Zarr NGFF 0.5 Image Collection")
  set(qpx_image_contract ngff05-zarr3-series-collection/1)
  set(qpx_image_manifest_name ngff05-collection-reader-plugins.json)
else()
  project(qupathxx_ngff05_plugin VERSION 1.18.0 LANGUAGES C CXX)
  set(qpx_image_target qpx_ngff05_plugin)
  set(qpx_image_source ngff05.cpp)
  set(qpx_image_id org.qupathxx.ngff05)
  set(qpx_image_name "OME-Zarr NGFF 0.5")
  set(qpx_image_contract ngff05-zarr3-image/19)
  set(qpx_image_manifest_name ngff05-reader-plugins.json)
endif()
set(qpx_image_source_store ON)
find_package(qupathxx 0.1.0 CONFIG REQUIRED COMPONENTS core)
get_target_property(qpx_image_sdk_runtime_files qupathxx::core QUPATHXX_RUNTIME_FILES)
if(NOT CMAKE_DUMPBIN)
  get_filename_component(qpx_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
  find_program(CMAKE_DUMPBIN NAMES dumpbin.exe dumpbin HINTS "${qpx_compiler_dir}" REQUIRED)
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/../image-common/plugin_build.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/Zstd.cmake")

set(QUPATHXX_NGFF05_JSON_INCLUDE "" CACHE PATH "Admitted nlohmann-json include directory")
set(QUPATHXX_NGFF05_ZLIB_INCLUDE "" CACHE PATH "Matching SDK prefixed zlib headers")
if(NOT EXISTS "${QUPATHXX_NGFF05_JSON_INCLUDE}/nlohmann/json.hpp" OR
   NOT EXISTS "${QUPATHXX_NGFF05_ZLIB_INCLUDE}/zlib.h")
  message(FATAL_ERROR "Provide the admitted JSON headers and matching SDK zlib headers")
endif()

set(qpx_native "${CMAKE_CURRENT_SOURCE_DIR}/../../cpp")
target_sources(${qpx_image_target} PRIVATE
  blosc_zstd.cpp
  "${qpx_native}/directory_inventory.cpp"
  "${qpx_native}/ome_zarr.cpp"
  "${qpx_native}/ome_zarr_metadata.cpp"
  "${qpx_native}/ome_zarr_server.cpp"
  "${qpx_native}/ome_zarr_store.cpp")
target_include_directories(${qpx_image_target} PRIVATE
  "${qpx_native}/include" "${qpx_native}" "${CMAKE_CURRENT_SOURCE_DIR}"
  "${QUPATHXX_NGFF05_JSON_INCLUDE}" "${QUPATHXX_NGFF05_ZLIB_INCLUDE}")
target_compile_definitions(${qpx_image_target} PRIVATE
  QUPATHXX_HAS_OME_ZARR QUPATHXX_HAS_NGFF05 QPX_READER_PLUGIN_SOURCE_STORE
  QPX_NGFF05_VERSION="${PROJECT_VERSION}" QPX_NGFF05_CONTRACT="${qpx_image_contract}")
if(QUPATHXX_NGFF05_LABELS)
  target_compile_definitions(${qpx_image_target} PRIVATE
    QPX_READER_PLUGIN_LABEL_DESCRIPTION NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
target_compile_options(${qpx_image_target} PRIVATE /bigobj)
target_link_libraries(${qpx_image_target} PRIVATE qupathxx::core ngff05_zstd)

include("${CMAKE_CURRENT_SOURCE_DIR}/Snappy.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/Blosc.cmake")
