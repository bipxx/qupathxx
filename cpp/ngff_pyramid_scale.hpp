#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

namespace qpx::detail {
// Exact geometry for supported binary fractions. The bounded numerator and
// denominator keep remainder products within int64, including on MSVC.
struct NgffPyramidScale {
    std::int64_t numerator, denominator;

    static std::optional<NgffPyramidScale> from_double(double scale) {
        if (!std::isfinite(scale) || scale < 1 || scale > INT32_MAX)
            return std::nullopt;
        constexpr std::int64_t max_denominator = 65536;
        const auto scaled = scale * max_denominator;
        if (std::floor(scaled) != scaled)
            return std::nullopt;
        auto numerator = std::int64_t(scaled);
        auto denominator = max_denominator;
        while (denominator > 1 && numerator % 2 == 0) {
            numerator /= 2;
            denominator /= 2;
        }
        if (numerator > INT32_MAX)
            return std::nullopt;
        return NgffPyramidScale{numerator, denominator};
    }

    std::int64_t floor_index(std::int64_t position) const {
        const auto rest = (position % numerator) * denominator;
        return (position / numerator) * denominator + rest / numerator - (rest % numerator < 0);
    }

    bool aligned(std::int64_t position) const {
        // numerator and denominator are coprime.
        return position % numerator == 0;
    }

    bool matches_extent(std::uint64_t full, std::uint64_t reduced) const {
        const auto length = std::int64_t(full);
        const auto floor = std::uint64_t(floor_index(length));
        return reduced >= floor && reduced <= floor + !aligned(length);
    }
};
}
