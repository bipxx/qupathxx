#pragma once
#include "../json_string.hpp"
#include "qupathxx/project_batch.hpp"
#include "qupathxx/provenance.hpp"
#include <stdexcept>
#include <string>

namespace qpx_test {
inline void check_legacy_batch_boundary(const qpx::Project& project,
    const qpx::StainTransform& transform, qpx::ProjectBatchOptions options,
    std::size_t recorded_path_bytes, std::size_t recorded_snapshot_bytes,
    std::size_t recorded_json_bytes) {
    using qpx::detail::json_string;
    const auto environment = qpx::build_environment();
    const auto suffix = ",\"environment\":{\"app_version\":" + json_string(environment->app_version)
        + ",\"source_tree_sha256\":" + json_string(environment->source_tree_sha256)
        + ",\"compiler\":" + json_string(environment->compiler)
        + ",\"compiler_flags\":" + json_string(environment->compiler_flags)
        + ",\"configuration\":" + json_string(environment->configuration)
        + ",\"platform\":" + json_string(environment->platform)
        + ",\"geos_version\":" + json_string(environment->geos_version)
        + ",\"openslide_version\":" + json_string(environment->openslide_version)
        + ",\"sqlite_version\":" + json_string(environment->sqlite_version) + "}}";

    // Both original MSVC Release shipping receipts record a 468-byte suffix,
    // including the environment field and the closing brace of the manifest.
    constexpr std::size_t recorded_environment_bytes = 468;
    const auto expected_json_bytes = recorded_json_bytes - recorded_environment_bytes + suffix.size();
    // Keep the pinned archive and recipe charge. The snapshot also owns the
    // opened project's path and an allocated copy of the current manifest.
    options.snapshot_budget = recorded_snapshot_bytes - recorded_path_bytes
        - std::string(recorded_json_bytes, ' ').capacity()
        + project.path().size() + std::string(expected_json_bytes, ' ').capacity();
    const qpx::ProjectBatchRequest request(project, transform, {}, options);
    if (request.snapshot_bytes() != options.snapshot_budget)
        throw std::runtime_error("Legacy batch snapshot did not use the exact budget");
    const auto json = request.parameters_json();
    if (json.size() != expected_json_bytes || json.compare(json.size() - suffix.size(), suffix.size(), suffix) != 0)
        throw std::runtime_error("Legacy batch manifest length or build environment changed");

    --options.snapshot_budget;
    try {
        qpx::ProjectBatchRequest(project, transform, {}, options);
    } catch (const std::length_error&) {
        return;
    }
    throw std::runtime_error("Legacy batch admitted one byte below the exact budget");
}
}
