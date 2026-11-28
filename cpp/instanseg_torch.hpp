#pragma once

#include <cstdint>
#include <istream>
#include <string>
#include <vector>

namespace qpx::detail {
std::string instanseg_torch_execution_profile();
std::vector<float> instanseg_torch_forward(std::istream& weights, std::vector<float>& input,
                                           std::int64_t width, std::int64_t height);
}
