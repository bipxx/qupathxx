#pragma once
#include "qupathxx/format_plugin.h"
#include "qupathxx/annotation_writer_plugin.h"
#include "qupathxx/matrix_writer_plugin.h"
#include "qupathxx/matrix_spatial_plugin.h"
#include "qupathxx/matrix_link_plugin.h"
#include "qupathxx/label_writer_plugin.h"
#include "qupathxx/image_writer_plugin.h"
#include "qupathxx/format_plugins.hpp"
#include <memory>
#include <mutex>
namespace qpx::detail {
class NativePluginModule;
struct AdmittedFormatPlugin {
    FormatPluginInfo info;
    qpx_matrix_format_api_v1 matrix{};
    qpx_annotation_format_api_v1 annotation{};
    qpx_annotation_format_api_v2 geometry{};
    qpx_annotation_format_api_v3 metadata{};
    std::shared_ptr<NativePluginModule> module;
    mutable std::mutex calls;
    // Append negotiated matrix ABI2 after the frozen ABI1/annotation prefix.
    qpx_matrix_format_api_v2 matrix_typed{};
    // ABI3 independently selects a guarded local directory source.
    qpx_matrix_format_api_v3 matrix_store{};
    qpx_matrix_format_api_v4 matrix_sparse{};
    qpx_matrix_format_api_v5 matrix_sparse_file{};
    qpx_annotation_format_api_v6 annotation_canvas{};
    qpx_annotation_writer_api_v1 annotation_writer{};
    qpx_matrix_writer_api_v1 matrix_writer{};
    qpx_label_writer_api_v1 label_writer{};
    qpx_image_writer_api_v1 image_writer{};
    qpx_image_directory_api_v2 image_directory{};
    qpx_image_stack_api_v3 image_stack{};
    qpx_image_file_stack_api_v4 image_file_stack{};
    qpx_annotation_writer_api_v2 annotation_canvas_writer{};
    qpx_matrix_spatial_api_v1 matrix_spatial{};
    qpx_image_timed_stack_api_v5 image_timed_stack{};
    qpx_image_timed_directory_api_v6 image_timed_directory{};
    qpx_image_pyramid_api_v7 image_pyramid{};
    qpx_image_file_pyramid_api_v8 image_file_pyramid{};
    qpx_image_color_api_v9 image_color{};
    qpx_image_preview_api_v10 image_preview{};
    qpx_annotation_geometry_writer_api_v3 annotation_geometry_writer{};
    qpx_matrix_link_api_v1 matrix_link{};
    decltype(&qpx_image_file_plane_times_encode_v1) image_file_plane_times=nullptr;
    decltype(&qpx_image_directory_plane_times_encode_v1) image_directory_plane_times=nullptr;
    decltype(&qpx_image_directory_scaled_pyramid_encode_v1) image_directory_scaled_pyramid=nullptr;
};
inline bool matrix_directory_abi(std::uint32_t abi) noexcept {
    return abi==QPX_MATRIX_ABI_V3 || abi==QPX_MATRIX_ABI_V4;
}
inline bool image_writer_directory_abi(std::uint32_t abi) noexcept {
    return abi==QPX_IMAGE_WRITER_ABI_V2 || abi==QPX_IMAGE_WRITER_ABI_V3 || abi==QPX_IMAGE_WRITER_ABI_V6 || abi==QPX_IMAGE_WRITER_ABI_V7;
}
inline bool image_writer_pyramid_abi(std::uint32_t abi) noexcept {
    return abi==QPX_IMAGE_WRITER_ABI_V7 || abi==QPX_IMAGE_WRITER_ABI_V8;
}
inline bool image_writer_explicit_time_abi(std::uint32_t abi) noexcept {
    return abi==QPX_IMAGE_WRITER_ABI_V5 || abi==QPX_IMAGE_WRITER_ABI_V6 || image_writer_pyramid_abi(abi);
}
inline bool image_writer_stack_abi(std::uint32_t abi) noexcept {
    return abi==QPX_IMAGE_WRITER_ABI_V3 || abi==QPX_IMAGE_WRITER_ABI_V4 || image_writer_explicit_time_abi(abi);
}
struct FormatPluginCatalog {
    std::vector<std::shared_ptr<AdmittedFormatPlugin>> providers;
    std::vector<std::string> diagnostics;
};
const FormatPluginCatalog& format_plugin_catalog();
std::string format_plugin_profile();
std::string format_plugin_implementation_identity(const FormatPluginInfo&);
// ABI2 interpretation options reject duplicate decoded object keys before the
// existing canonicalizer can erase them. Legacy options retain their contract.
std::string normalize_typed_matrix_options(const std::string&);
}
