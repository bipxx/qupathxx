// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "ome_zarr_internal.hpp"
#include <algorithm>

namespace qpx_ngff05 {
inline qpx::OmeZarrOptions collection_limits(std::size_t work) {
    qpx::OmeZarrOptions options;
    options.metadata_bytes = std::min<std::size_t>(256 * 1024, work / 128);
    options.inventory_bytes = work / 4;
    return options;
}

inline qpx::detail::ZarrJson group_attributes(const qpx::detail::ZarrStore& store,
                                             const std::string& key) {
    using qpx::detail::ZarrJson;
    using qpx::detail::zarr_require;
    auto group = qpx::detail::parse_ngff05_metadata(store.read(key, store.options.metadata_bytes));
    zarr_require(group.at("zarr_format").is_number_integer() && group.at("zarr_format") == 3 &&
                 group.at("node_type") == "group", "collection metadata requires a Zarr 3 group");
    if (!group.contains("attributes"))
        return ZarrJson::object();
    auto& attributes = group.at("attributes");
    zarr_require(attributes.is_object(), "collection group attributes must be a JSON object");
    return std::move(attributes);
}

inline const qpx::detail::ZarrJson& ome05(const qpx::detail::ZarrJson& attributes) {
    const auto& ome = attributes.at("ome");
    qpx::detail::zarr_require(ome.at("version") == "0.5", "collection group requires OME-Zarr 0.5");
    return ome;
}
}
