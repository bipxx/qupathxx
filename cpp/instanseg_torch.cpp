#include "instanseg_torch.hpp"

#include <ATen/Config.h>
#include <ATen/Parallel.h>
#include <ATen/Version.h>
#include <torch/script.h>

static_assert(!AT_MKL_ENABLED(), "InstanSeg requires the OpenBLAS CPU build of LibTorch");

namespace qpx::detail {
std::string instanseg_torch_execution_profile() {
    return at::get_cpu_capability() + "/" + std::to_string(at::get_num_threads()) + "/" +
           std::to_string(at::get_num_interop_threads());
}

std::vector<float> instanseg_torch_forward(std::istream& weights, std::vector<float>& values,
                                         std::int64_t width, std::int64_t height) {
    const c10::InferenceMode inference;
    auto model = torch::jit::load(weights, torch::kCPU);
    model.eval();
    auto input = at::from_blob(values.data(), {1, 1, height, width}, at::TensorOptions().dtype(at::kFloat));
    auto output = model.forward({input}).toTensor();
    if (!output.device().is_cpu() || output.scalar_type() != at::kFloat || output.sizes() != input.sizes())
        throw std::runtime_error("InstanSeg returned an unexpected label tensor");
    output = output.contiguous();
    const auto* labels = output.data_ptr<float>();
    return {labels, labels + values.size()};
}
}
