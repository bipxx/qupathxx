#pragma once

#include "qupathxx/label_workflow.hpp"

namespace qpx::detail {
class WorkflowInput;

inline constexpr char instanseg_profile[] = "qpx.instanseg-fluorescence-nuclei/1";
inline constexpr char instanseg_weights_sha256[] =
    "118066231fb7753ffb048bcd2164186397bcc5c8fc4ad7f826efe928b515794c";

bool instanseg_available();
#ifdef QUPATHXX_HAS_INSTANSEG
std::string instanseg_runtime_sha256(const std::atomic<bool>*);
#endif

struct InstanSegLabels {
    LabelRaster raster;
    std::vector<std::uint32_t> source_labels;
    std::string runtime_sha256;
    std::shared_ptr<const WorkflowInput> model;
};

InstanSegLabels run_instanseg(const RawPixelBuffer&, const InstanSegOptions&,
                             std::size_t work_bytes, const std::atomic<bool>*);
}
