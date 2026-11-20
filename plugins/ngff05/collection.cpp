// SPDX-License-Identifier: AGPL-3.0-only
#include "reader_plugin_profile.hpp"
#include "../image-common/uint16_store_reader.hpp"
#include "collection_metadata.hpp"
#include <charconv>
#include <set>

namespace {
using qpx::detail::ZarrJson;
using qpx::detail::ZarrStore;
using qpx::detail::parse_ngff05_metadata;
using qpx::detail::zarr_require;
using qpx_ngff05::group_attributes;
using qpx_ngff05::ome05;

std::uint64_t series_index(std::string_view options) {
    const auto value = parse_ngff05_metadata({options.begin(), options.end()});
    zarr_require(value.is_object() && value.size() == 1 &&
                 value.contains("series") && value.at("series").is_number_unsigned(),
                 "collection selection requires one nonnegative integer series ordinal");
    return value.at("series").get<std::uint64_t>();
}

std::string registered_series(const ZarrStore& store, const ZarrJson& registry,
                              std::uint64_t index, const std::atomic<bool>* cancelled) {
    zarr_require(registry.is_array(), "collection series registry must be an array");
    zarr_require(index < registry.size(), "selected series ordinal is outside the collection");
    std::set<std::string> paths;
    for (const auto& value : registry) {
        qpx::workflow_checkpoint(cancelled);
        zarr_require(value.is_string(), "collection series paths must be strings");
        const auto path = value.get<std::string>();
        zarr_require(qpx::detail::ngff05_path(path) && path != "OME" &&
                     path.compare(0, 4, "OME/") != 0 && paths.insert(path).second,
                     "invalid or repeated collection series path");
        zarr_require(store.contains(path + "/zarr.json"), "declared collection image group is missing");
    }
    return registry.at(static_cast<std::size_t>(index)).get<std::string>();
}

std::string numbered_series(const ZarrStore& store, std::uint64_t index,
                            const std::atomic<bool>* cancelled) {
    std::size_t count = 0;
    std::uint64_t highest = 0;
    for (const auto& member : store.members()) {
        qpx::workflow_checkpoint(cancelled);
        const std::string_view key(member.first);
        const auto slash = key.find('/');
        if (slash == std::string_view::npos || key.substr(slash) != "/zarr.json")
            continue;
        const auto name = key.substr(0, slash);
        if (name.empty() || (name.size() > 1 && name.front() == '0') ||
            name.find_first_not_of("0123456789") != std::string_view::npos)
            continue;
        const auto group = parse_ngff05_metadata(store.read(member.first, store.options.metadata_bytes));
        if (group.at("node_type") != "group")
            continue;
        std::uint64_t ordinal = 0;
        const auto parsed = std::from_chars(name.data(), name.data() + name.size(), ordinal);
        zarr_require(parsed.ec == std::errc{}, "numbered collection group is outside the ordinal range");
        ++count;
        highest = std::max(highest, ordinal);
    }
    zarr_require(count && highest == count - 1, "collection numbered groups must be consecutive from zero");
    zarr_require(index < count, "selected series ordinal is outside the collection");
    return std::to_string(index);
}

std::string image_directory(const std::string& path, std::uint64_t index, std::size_t work,
                            const std::atomic<bool>* cancelled) {
    const ZarrStore store(path, qpx_ngff05::collection_limits(work), cancelled, qpx::detail::NgffLayout::v05);
    const auto root_attributes = group_attributes(store, "zarr.json");
    const auto& root = ome05(root_attributes);
    zarr_require(!root.contains("plate"), "screening plates require the screening field provider");
    zarr_require(root.contains("bioformats2raw.layout") && root.at("bioformats2raw.layout").is_number_integer() &&
                 root.at("bioformats2raw.layout") == 3, "collection requires bioformats2raw layout 3");
    std::string selected;
    if (store.contains("OME/zarr.json")) {
        const auto attributes = group_attributes(store, "OME/zarr.json");
        if (attributes.contains("ome")) {
            const auto& ome = ome05(attributes);
            if (ome.contains("series"))
                selected = registered_series(store, ome.at("series"), index, cancelled);
        }
    }
    if (selected.empty())
        selected = numbered_series(store, index, cancelled);
    store.require_current(cancelled);
    return (store.root / std::filesystem::u8path(selected)).u8string();
}

struct CollectionSource {
    static constexpr auto provider_id = "org.qupathxx.ngff05-collection";
    static constexpr auto name = "OME-Zarr NGFF 0.5 Image Collection";
    static constexpr auto version = QPX_NGFF05_VERSION;
    static constexpr auto contract = QPX_NGFF05_CONTRACT;
    static constexpr auto primary_key = "zarr.json";

    static std::shared_ptr<qpx::ImageServer> open(const std::string& path, std::string_view options,
                                               std::size_t work, const std::atomic<bool>* cancelled) {
        const auto directory = image_directory(path, series_index(options), work, cancelled);
        qpx::OmeZarrOpenOptions native_options;
        native_options.work_bytes = work;
        return qpx::detail::open_ngff05_image(directory, native_options, cancelled);
    }
};

using Reader = qpx_image_plugin::SelectedStoreReader<CollectionSource, qpx::SampleType::UInt8,
    qpx::SampleType::Int8, qpx::SampleType::Int16, qpx::SampleType::UInt32, qpx::SampleType::Int32,
    qpx::SampleType::UInt64, qpx::SampleType::Int64, qpx::SampleType::Float32, qpx::SampleType::Float64>;
}

extern "C" QPX_READER_EXPORT qpx_reader_status_v1 QPX_READER_CALL
qpx_reader_entry_v1(std::uint32_t requested_abi, qpx_reader_api_v1* out, qpx_reader_text_v1* error) {
    return Reader::entry(requested_abi, out, error);
}

extern "C" QPX_READER_EXPORT qpx_reader_status_v1 QPX_READER_CALL
qpx_reader_store_entry_v1(std::uint32_t requested_abi, qpx_reader_store_api_v1* out,
                          qpx_reader_text_v1* error) {
    return Reader::store_entry(requested_abi, out, error);
}
