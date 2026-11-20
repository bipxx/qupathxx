#pragma once
#include "qupathxx/interchange.hpp"
#include <atomic>

namespace qpx {
struct AnnotationPluginExportReport {
    std::string path, writer_sha256;
    std::size_t objects = 0, bytes = 0;
    std::vector<InterchangeIssue> issues;
};
// Empty IDs select all objects. Unrepresentable geometry always fails.
// Opting into losses permits documented flattening and loss of extra facts.
AnnotationPluginExportReport save_project_annotations_with_plugin(
    const std::string& project,std::uint64_t image,const std::string& provider,
    const std::string& output,const std::vector<std::uint64_t>& ids={},
    bool allow_losses=false,const std::atomic<bool>* cancelled=nullptr);
}
