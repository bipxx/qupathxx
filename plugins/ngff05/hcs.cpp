// SPDX-License-Identifier: AGPL-3.0-only
#include "reader_plugin_profile.hpp"
#include "../image-common/uint16_store_reader.hpp"
#include "ome_zarr_internal.hpp"
#include <set>

namespace {
using qpx::detail::ZarrJson;
using qpx::detail::ZarrStore;
using qpx::detail::parse_ngff05_metadata;
using qpx::detail::zarr_require;

bool selection_segment(std::string_view segment) {
    return !segment.empty() && segment.size() <= 255 &&
        std::all_of(segment.begin(), segment.end(), [](unsigned char byte) {
            return (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
                   (byte >= '0' && byte <= '9');
        });
}

struct Field {
    std::string well;
    std::string image;
};

Field selection(std::string_view options) {
    const auto value = parse_ngff05_metadata({options.begin(), options.end()});
    zarr_require(value.is_object() && value.size() == 2 && value.contains("well") &&
                 value.contains("field") && value.at("well").is_string() &&
                 value.at("field").is_string(), "screening selection requires well and field strings");
    Field result{value.at("well").get<std::string>(), value.at("field").get<std::string>()};
    const std::string_view well(result.well);
    const auto slash = well.find('/');
    zarr_require(slash != std::string_view::npos && selection_segment(well.substr(0, slash)) &&
                 selection_segment(well.substr(slash + 1)) && selection_segment(result.image),
                 "screening selection requires an alphanumeric row/column and field");
    return result;
}

ZarrJson group_ome(const ZarrStore& store, const std::string& key) {
    auto group = parse_ngff05_metadata(store.read(key, store.options.metadata_bytes));
    zarr_require(group.at("zarr_format").is_number_integer() && group.at("zarr_format") == 3 &&
                 group.at("node_type") == "group", "screening metadata requires a Zarr 3 group");
    auto& ome = group.at("attributes").at("ome");
    zarr_require(ome.at("version") == "0.5", "screening group requires OME-Zarr 0.5");
    return std::move(ome);
}

std::vector<std::string> axis_names(const ZarrJson& axis) {
    zarr_require(axis.is_array() && !axis.empty(), "missing screening rows or columns");
    std::vector<std::string> names;
    std::set<std::string> seen;
    for (const auto& entry : axis) {
        auto name = entry.at("name").get<std::string>();
        zarr_require(selection_segment(name) && seen.insert(name).second,
                     "invalid or repeated screening row or column name");
        names.push_back(std::move(name));
    }
    return names;
}

std::uint64_t nonnegative(const ZarrJson& value) {
    zarr_require(value.is_number_unsigned() ||
                 (value.is_number_integer() && value.get<std::int64_t>() >= 0),
                 "screening index or acquisition ID must be a nonnegative integer");
    return value.get<std::uint64_t>();
}

std::set<std::uint64_t> plate_acquisitions(const ZarrStore& store, const Field& selected,
                                           const std::atomic<bool>* cancelled) {
    const auto metadata = group_ome(store, "zarr.json");
    const auto& plate = metadata.at("plate");
    zarr_require(plate.at("version") == "0.5", "screening plate requires plate.version 0.5");
    const auto rows = axis_names(plate.at("rows"));
    const auto columns = axis_names(plate.at("columns"));
    const auto& wells = plate.at("wells");
    zarr_require(wells.is_array(), "screening plate requires a well registry");
    std::set<std::string> declared;
    for (const auto& well : wells) {
        qpx::workflow_checkpoint(cancelled);
        const auto row = nonnegative(well.at("rowIndex"));
        const auto column = nonnegative(well.at("columnIndex"));
        const auto path = well.at("path").get<std::string>();
        zarr_require(row < rows.size() && column < columns.size() &&
                     path == rows[row] + "/" + columns[column] && declared.insert(path).second,
                     "screening well path and row or column index disagree");
    }
    zarr_require(declared.count(selected.well), "selected well is not declared in the screening plate");
    std::set<std::uint64_t> acquisitions;
    if (plate.contains("acquisitions")) {
        const auto& records = plate.at("acquisitions");
        zarr_require(records.is_array(), "screening acquisitions must be an array");
        for (const auto& entry : records) {
            qpx::workflow_checkpoint(cancelled);
            zarr_require(acquisitions.insert(nonnegative(entry.at("id"))).second,
                         "repeated screening acquisition ID");
        }
    }
    return acquisitions;
}

std::string field_directory(const std::string& path, const Field& selected, std::size_t work,
                            const std::atomic<bool>* cancelled) {
    qpx::OmeZarrOptions options;
    options.metadata_bytes = std::min<std::size_t>(256 * 1024, work / 128);
    options.inventory_bytes = work / 4;
    const ZarrStore store(path, options, cancelled, qpx::detail::NgffLayout::v05);
    const auto acquisitions = plate_acquisitions(store, selected, cancelled);
    const auto metadata = group_ome(store, selected.well + "/zarr.json");
    const auto& well = metadata.at("well");
    zarr_require(!well.contains("version") || well.at("version") == "0.5",
                 "unsupported screening well version");
    const auto& images = well.at("images");
    zarr_require(images.is_array(), "screening well requires a field registry");
    std::set<std::string> declared;
    for (const auto& image : images) {
        qpx::workflow_checkpoint(cancelled);
        const auto name = image.at("path").get<std::string>();
        zarr_require(selection_segment(name) && declared.insert(name).second,
                     "invalid or repeated screening field name");
        if (image.contains("acquisition"))
            zarr_require(acquisitions.count(nonnegative(image.at("acquisition"))),
                         "screening field refers to an unknown acquisition");
        else
            zarr_require(acquisitions.size() <= 1, "screening field is missing its acquisition");
    }
    zarr_require(declared.count(selected.image), "selected field is not declared in the screening well");
    const auto key = selected.well + "/" + selected.image;
    zarr_require(store.contains(key + "/zarr.json"), "declared screening field group is missing");
    store.require_current(cancelled);
    return (store.root / std::filesystem::u8path(key)).u8string();
}

struct HcsSource {
    static constexpr auto provider_id = "org.qupathxx.ngff05-hcs";
    static constexpr auto name = "OME-Zarr NGFF 0.5 Screening Plate";
    static constexpr auto version = QPX_NGFF05_VERSION;
    static constexpr auto contract = QPX_NGFF05_CONTRACT;
    static constexpr auto primary_key = "zarr.json";

    static std::shared_ptr<qpx::ImageServer> open(const std::string& path, std::string_view options,
                                               std::size_t work, const std::atomic<bool>* cancelled) {
        const auto directory = field_directory(path, selection(options), work, cancelled);
        qpx::OmeZarrOpenOptions native_options;
        native_options.work_bytes = work;
        return qpx::detail::open_ngff05_image(directory, native_options, cancelled);
    }
};
using Reader = qpx_image_plugin::SelectedStoreReader<HcsSource, qpx::SampleType::UInt8,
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
