#include "instanseg.hpp"

#include <stdexcept>

#ifdef QUPATHXX_HAS_INSTANSEG
#include "instanseg_torch.hpp"
#include "label_analysis_internal.hpp"
#include "workflow_input.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

namespace {
std::string runtime_digest(const std::atomic<bool>* cancelled) {
    using namespace qpx;
    using namespace qpx::detail;
    static const auto libraries = [cancelled] {
        constexpr std::array names{"c10.dll", "dnnl.dll", "libomp.dll", "libprotobuf.dll",
            "libprotobuf-lite.dll", "openblas.dll", "sleef.dll", "torch_cpu.dll", "uv.dll"};
        std::vector<WorkflowInput> files;
        files.reserve(names.size());
        for (const auto* name : names) {
            std::array<wchar_t, 32768> path{};
            const auto module = GetModuleHandleA(name);
            const auto size = module ? GetModuleFileNameW(module, path.data(), DWORD(path.size())) : 0;
            if (!size || size == path.size())
                throw std::runtime_error(std::string("Missing InstanSeg runtime library: ") + name);
            files.emplace_back(std::filesystem::path(path.data()).u8string(), 512u * 1024 * 1024,
                               false, cancelled);
        }
        return files;
    }();
    Sha256 hash;
    label_hash_text(hash, "qpx.instanseg-win-cpu-runtime/1");
    for (const auto& lib : libraries) {
        lib.verify(false, cancelled);
        label_hash_text(hash, lib.sha256());
    }
    label_hash_text(hash, instanseg_torch_execution_profile());
    return hash.finish();
}

float percentile(const std::vector<float>& sorted, double fraction) {
    const auto rank = fraction * double(sorted.size() - 1);
    const auto index = std::size_t(rank);
    const double lo = sorted[index], hi = sorted[std::min(index + 1, sorted.size() - 1)];
    return float(lo + (hi - lo) * (rank - double(index)));
}
}
#endif

namespace qpx::detail {
#ifdef QUPATHXX_HAS_INSTANSEG
std::string instanseg_runtime_sha256(const std::atomic<bool>* cancelled) {
    return runtime_digest(cancelled);
}
#endif

bool instanseg_available() {
#ifdef QUPATHXX_HAS_INSTANSEG
    return true;
#else
    return false;
#endif
}

InstanSegLabels run_instanseg(const RawPixelBuffer& pixels, const InstanSegOptions& options,
                             std::size_t work_bytes, const std::atomic<bool>* cancelled) {
#ifdef QUPATHXX_HAS_INSTANSEG
    constexpr std::uint64_t weight_bytes = 15783485;
    const auto n = label_pixels(pixels.width(), pixels.height());
    std::size_t used = weight_bytes;
    label_charge(used, n, 3 * sizeof(float), work_bytes);
    auto weights = std::make_shared<const WorkflowInput>(options.model_path, weight_bytes, false, cancelled);
    if (weights->sha256() != instanseg_weights_sha256)
        throw WorkflowInputChanged("InstanSeg weights differ from the admitted single-channel model");
    const auto runtime = runtime_digest(cancelled);
    std::vector<float> values(n);
    std::visit([&](const auto& raw) {
        for (std::size_t i = 0; i < n; ++i) {
            if (!(i & 4095)) workflow_checkpoint(cancelled);
            const auto value = static_cast<float>(raw[i]);
            if (!pixels.valid()[i] || !std::isfinite(value))
                throw std::invalid_argument("InstanSeg requires valid, finite raw samples");
            values[i] = value;
        }
    }, pixels.storage());
    {
        auto sorted = values;
        std::sort(sorted.begin(), sorted.end());
        const double low = percentile(sorted, 0.001), high = percentile(sorted, 0.999);
        const auto scale = high - low + 1e-6;
        for (std::size_t i = 0; i < n; ++i)
            values[i] = float((values[i] - low) / scale);
    }
    auto snapshot = read_workflow_input(*weights, cancelled);
    Sha256 hash;
    hash.update(snapshot.data(), snapshot.size());
    if (hash.finish() != instanseg_weights_sha256)
        throw WorkflowInputChanged("InstanSeg weights changed before loading");
    label_charge(used, snapshot.size(), 1, work_bytes);
    std::istringstream stream(snapshot, std::ios::in | std::ios::binary);
    workflow_checkpoint(cancelled);
    const auto output = instanseg_torch_forward(stream, values, pixels.width(), pixels.height());
    workflow_checkpoint(cancelled);
    std::vector<std::uint32_t> labels(n), source_labels;
    for (std::size_t i = 0; i < n; ++i) {
        const auto label = output[i];
        if (!std::isfinite(label) || label < 0 || label > 16777216 || std::trunc(label) != label)
            throw std::runtime_error("InstanSeg returned an invalid label code");
        labels[i] = std::uint32_t(label);
    }
    source_labels = labels;
    std::sort(source_labels.begin(), source_labels.end());
    source_labels.erase(source_labels.begin(), std::upper_bound(source_labels.begin(), source_labels.end(), 0u));
    source_labels.erase(std::unique(source_labels.begin(), source_labels.end()), source_labels.end());
    for (auto& label : labels)
        if (label)
            label = std::uint32_t(std::lower_bound(source_labels.begin(), source_labels.end(), label) -
                                  source_labels.begin() + 1);
    label_charge(used, source_labels.capacity(), sizeof(std::uint32_t), work_bytes);
    if (used >= work_bytes)
        throw WorkflowCaptureLimit("No work remains for InstanSeg labels");
    weights->verify(false, cancelled);
    return {LabelRaster(pixels.width(), pixels.height(), std::move(labels),
                        {options.max_regions, work_bytes - used}, cancelled),
            std::move(source_labels), runtime, std::move(weights)};
#else
    (void)pixels;
    (void)options;
    (void)work_bytes;
    (void)cancelled;
    throw std::runtime_error("InstanSeg is disabled in this native build");
#endif
}
}
