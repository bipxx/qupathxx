// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace qpx::detail {
inline std::uint64_t tiff_pyramid_scale(std::uint64_t width,std::uint64_t height,
    std::uint64_t reduced_width,std::uint64_t reduced_height,std::uint64_t previous) {
    const auto lower=std::max({std::uint64_t(2),previous+1,
        (width+reduced_width-1)/reduced_width,(height+reduced_height-1)/reduced_height});
    const auto upper_bound=[](std::uint64_t full,std::uint64_t reduced) {
        return reduced==1?std::numeric_limits<std::uint64_t>::max():(full-1)/(reduced-1);
    };
    const auto upper=std::min(upper_bound(width,reduced_width),upper_bound(height,reduced_height));
    // Keep the historical scale wherever it satisfies both ceil-rounded grids.
    const auto historical=std::uint64_t(std::round(double(width)/reduced_width));
    if(historical>=lower && historical<=upper)return historical;
    if(lower==upper)return lower;
    throw std::invalid_argument("TIFF subresolutions require increasing integer isotropic scales");
}
}
