# SPDX-License-Identifier: AGPL-3.0-only

if(NOT QUPATHXX_ANNDATA_ZARR_ZSTD_ARCHIVE OR NOT QUPATHXX_ANNDATA_ZARR_ZLIB_ARCHIVE OR
   NOT QUPATHXX_ANNDATA_ZARR_BLOSC_ARCHIVE)
  message(FATAL_ERROR "The offline AnnData Zarr 3 build requires all three pinned codec archives")
endif()
enable_language(C)
if(NOT CMAKE_C_COMPILER_ID STREQUAL "MSVC" OR
   NOT CMAKE_C_COMPILER_VERSION STREQUAL QUPATHXX_FORMAT_PLUGIN_CXX_COMPILER_VERSION)
  message(FATAL_ERROR "Use the C compiler recorded by the matching FormatPluginKit")
endif()

function(qpx_ann_extract archive expected name destination)
  file(SHA256 "${archive}" actual)
  if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "Unexpected ${name} source archive SHA-256")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${archive}")
  file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${destination}")
endfunction()

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/source-lock.json" qpx_ann_lock)
string(JSON qpx_zlib_sha GET "${qpx_ann_lock}" zlib source_archive_sha256)
file(READ "${qpx_blosc_inputs}/source-lock.json" qpx_blosc_lock)
string(JSON qpx_blosc_sha GET "${qpx_blosc_lock}" archive_sha256)
set(qpx_codec_sources "${CMAKE_CURRENT_BINARY_DIR}/codec-sources")
qpx_ann_extract("${QUPATHXX_ANNDATA_ZARR_ZLIB_ARCHIVE}" "${qpx_zlib_sha}" zlib "${qpx_codec_sources}")
qpx_ann_extract("${QUPATHXX_ANNDATA_ZARR_BLOSC_ARCHIVE}" "${qpx_blosc_sha}" C-Blosc "${qpx_codec_sources}")
set(FETCHCONTENT_SOURCE_DIR_QPX_ZLIB "${qpx_codec_sources}/zlib-1.3.2")
include("${qpx_packet_source}/cmake/PinnedZlib.cmake")
set(QUPATHXX_BLOSC_SOURCE_DIR "${qpx_codec_sources}/c-blosc-1.21.6" CACHE PATH "Exact C-Blosc source path" FORCE)
add_subdirectory("${qpx_blosc_inputs}" "${CMAKE_CURRENT_BINARY_DIR}/blosc" EXCLUDE_FROM_ALL)
target_include_directories(${qpx_provider_target} PRIVATE "${ZLIB_INCLUDE_DIR}")
target_link_libraries(${qpx_provider_target} PRIVATE zlibstatic qpx_blosc)
set(qpx_anndata_zlib_license "${FETCHCONTENT_SOURCE_DIR_QPX_ZLIB}/LICENSE")

# Install only the source files and toolchain interfaces used by this provider.
# Preserve upstream archives intact with their original license files.
install(FILES CMakeLists.txt LocalCodecSources.cmake anndata_zarr.cpp README.md source-lock.json THIRD_PARTY_NOTICES.txt
  DESTINATION source/plugins/anndata_zarr)
install(FILES ../format-common/binary_input.hpp ../format-common/json_tree.hpp ../format-common/reader_input.hpp
  ../format-common/zarr_input.hpp ../format-common/plugin_build.cmake ../format-common/write_manifest.cmake
  ../format-common/format_plugin_profile.hpp.in DESTINATION source/plugins/format-common)
install(FILES ../ngff05/Zstd.cmake ../ngff05/shard_index.hpp ../ngff05/zstd_chunk.hpp
  DESTINATION source/plugins/ngff05)
install(FILES ../blosc-bytes/CMakeLists.txt ../blosc-bytes/blosc_reader.cpp ../blosc-bytes/reader_plugin_profile.hpp.in
  ../blosc-bytes/source-lock.json ../blosc-bytes/THIRD_PARTY_NOTICES.txt ../blosc-bytes/write_manifest.cmake
  DESTINATION source/plugins/blosc-bytes)
install(FILES "${qpx_packet_source}/cmake/PinnedZlib.cmake" DESTINATION source/cmake)
install(FILES "${QUPATHXX_FORMAT_PLUGIN_KIT_PREFIX}/include/qupathxx/format_plugin.h"
  "${QUPATHXX_FORMAT_PLUGIN_KIT_PREFIX}/include/qupathxx/reader_plugin.h"
  "${QUPATHXX_FORMAT_PLUGIN_KIT_PREFIX}/include/qupathxx/matrix_link_plugin.h"
  DESTINATION source/format-plugin-kit/include/qupathxx)
install(FILES "${qpx_format_kit}/LICENSE" "${qpx_format_kit}/profile.cmake"
  DESTINATION source/format-plugin-kit/share/qupathxx/format-plugin)
install(FILES "${QUPATHXX_READER_PLUGIN_KIT_PREFIX}/include/qupathxx/reader_plugin.h"
  DESTINATION source/reader-plugin-kit/include/qupathxx)
set(qpx_ann_reader_kit "${QUPATHXX_READER_PLUGIN_KIT_PREFIX}/share/qupathxx/reader-plugin")
install(FILES "${qpx_ann_reader_kit}/LICENSE" "${qpx_ann_reader_kit}/profile.cmake"
  DESTINATION source/reader-plugin-kit/share/qupathxx/reader-plugin)
install(FILES "${QUPATHXX_ANNDATA_ZARR_ZLIB_ARCHIVE}" DESTINATION source/third_party RENAME zlib-1.3.2.tar.gz)
install(FILES "${QUPATHXX_ANNDATA_ZARR_BLOSC_ARCHIVE}" DESTINATION source/third_party RENAME c-blosc-1.21.6.tar.gz)
install(FILES "${QUPATHXX_ANNDATA_ZARR_ZSTD_ARCHIVE}" DESTINATION source/third_party RENAME zstd-1.5.7.tar.gz)
