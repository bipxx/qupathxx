// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/h5ad.hpp>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}

int main(int argc, char** argv) {
    try {
        check(argc == 2 && qpx::has_h5ad(), "Expected H5AD fixture directory and native H5AD support");
        const auto root = std::filesystem::u8path(argv[1]);
        for (const std::string name : {"counts","real","empty"}) {
            const bool real = name == "real";
            qpx::H5adOptions options;
            options.domain = real ? qpx::ExpressionValueDomain::Continuous : qpx::ExpressionValueDomain::Counts;
            options.value_domain = real ? "normalized-intensity" : "raw-counts";
            options.frame.id = "synthetic-image-frame";
            options.frame.source_id = "authored-writer-fixture";
            options.frame.unit = qpx::CoordinateUnit::Micrometre;
            qpx::H5adReader reader((root/(name+".h5ad")).u8string(),options);
            const auto& metadata=reader.metadata();
            check(metadata.features.size()==4100 && metadata.features.back()=="feature-4099" &&
                  metadata.observations.size()==300 && metadata.observations.front()=="obs-0" &&
                  metadata.positions.back().x==299.25 && metadata.positions.back().y==-299.5,
                  "Native H5AD reopen changed axes or XY");
            std::size_t count=0;
            reader.stream([&](const qpx::H5adEntry& record) {
                if (name=="counts" && count==0)
                    check(record.observation==0 && record.feature==0 && record.count==0, "Stored zero changed");
                if (name=="counts" && count==1)
                    check(record.count==UINT64_MAX, "Exact UInt64 maximum changed");
                if (real && count==0)
                    check(record.observation==1 && record.feature==2 && record.continuous==0 &&
                          std::signbit(record.continuous), "Stored negative zero changed");
                if (real && count==1)
                    check(record.continuous==1.0000000000000002, "Binary64 sample changed");
                ++count;
            });
            check(count==(real?3u:name=="counts"?4100u:0u), "Native H5AD reopen changed stored entry count");
        }
        std::cout << "Native reader reopened all staged H5AD fixtures with exact axes, XY and typed entries\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
