// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/matrix_writer_plugin.h>
#include "../format-common/hdf5_input.hpp"
#include <cstdlib>

namespace {
using namespace qpx_binary;
using qpx_hdf5::Handle;
using qpx_hdf5::status;
constexpr std::uint64_t axis_limit = 2'000'000, entry_limit = 50'000'000;
constexpr std::size_t strings_per_page = 256, entries_per_page = 4096;
using Request = qpx_matrix_writer_request_v1;

std::string copy_string(qpx_reader_string_v1 value, std::size_t limit,
                        qpx_reader_cancel_v1 cancel, bool optional = false) {
    require(value.size <= limit && (value.size ? value.data != nullptr : optional),
            "Invalid H5AD writer string descriptor");
    std::string result = value.size ? std::string(value.data, std::size_t(value.size)) : std::string{};
    utf8(result, cancel);
    return result;
}

Handle variable_utf8() {
    Handle type(H5Tcopy(H5T_C_S1));
    status(H5Tset_size(type, H5T_VARIABLE), "Cannot configure H5AD variable string size");
    status(H5Tset_cset(type, H5T_CSET_UTF8), "Cannot configure H5AD UTF-8 strings");
    return type;
}

void string_attr(hid_t object, const char* name, const char* value, hid_t strings) {
    Handle scalar(H5Screate(H5S_SCALAR));
    Handle attr(H5Acreate2(object, name, strings, scalar, H5P_DEFAULT, H5P_DEFAULT));
    status(H5Awrite(attr, strings, &value), "Cannot write H5AD string attribute");
}

void encoding(hid_t object, const char* kind, const char* version, hid_t strings) {
    string_attr(object, "encoding-type", kind, strings);
    string_attr(object, "encoding-version", version, strings);
}

Handle group(hid_t file, const char* name) {
    return Handle(H5Gcreate2(file, name, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
}

Handle vector_dataset(hid_t parent, const char* name, hid_t type, std::uint64_t count) {
    const hsize_t size = count;
    Handle space(H5Screate_simple(1, &size, nullptr));
    return Handle(H5Dcreate2(parent, name, type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
}

void write_page(hid_t dataset, hid_t type, std::uint64_t first, std::uint64_t count, const void* bytes) {
    if (!count)
        return;
    const hsize_t offset = first, size = count;
    Handle file_space(H5Dget_space(dataset));
    Handle memory_space(H5Screate_simple(1, &size, nullptr));
    status(H5Sselect_hyperslab(file_space, H5S_SELECT_SET, &offset, nullptr, &size, nullptr),
           "Cannot select H5AD output page");
    status(H5Dwrite(dataset, type, memory_space, file_space, H5P_DEFAULT, bytes), "Cannot write H5AD page");
}

void write_axis(hid_t file, const char* path, const Request& request, std::uint32_t axis,
                std::uint64_t count, hid_t strings) {
    auto frame = group(file, path);
    encoding(frame, "dataframe", "0.2.0", strings);
    string_attr(frame, "_index", "_index", strings);
    const bool feature = axis == QPX_FORMAT_FEATURE_AXIS;
    const std::array<const char*, 2> columns{feature ? "feature_name" : "observation_name", "feature_type"};
    const hsize_t column_count = feature ? 2 : 1;
    Handle column_space(H5Screate_simple(1, &column_count, nullptr));
    Handle column_attr(H5Acreate2(frame, "column-order", strings, column_space, H5P_DEFAULT, H5P_DEFAULT));
    status(H5Awrite(column_attr, strings, columns.data()), "Cannot write H5AD column order");
    const auto ids = vector_dataset(frame, "_index", strings, count);
    const auto names = vector_dataset(frame, columns[0], strings, count);
    Handle types;
    if (feature)
        types = vector_dataset(frame, columns[1], strings, count);
    encoding(ids, "string-array", "0.2.0", strings);
    encoding(names, "string-array", "0.2.0", strings);
    if (feature)
        encoding(types, "string-array", "0.2.0", strings);

    std::array<qpx_matrix_writer_axis_v1, strings_per_page> rows{};
    std::array<std::string, strings_per_page> id_text, name_text, type_text;
    std::array<const char*, strings_per_page> id_data{}, name_data{}, type_data{};
    for (std::uint64_t first = 0; first < count;) {
        poll(request.cancel);
        const auto page = std::min<std::uint64_t>(strings_per_page, count - first);
        const auto result = request.axis(request.context, axis, first, page, rows.data());
        if (result != QPX_READER_OK)
            fail("H5AD axis page source refused", result);
        for (std::size_t i = 0; i < page; ++i) {
            id_text[i] = copy_string(rows[i].id, 256, request.cancel);
            name_text[i] = copy_string(rows[i].name, 256, request.cancel, true);
            id_data[i] = id_text[i].c_str();
            name_data[i] = name_text[i].c_str();
            if (feature) {
                type_text[i] = copy_string(rows[i].type, 256, request.cancel, true);
                type_data[i] = type_text[i].c_str();
            } else {
                require(!rows[i].type.size, "H5AD observation row cannot carry a feature type");
            }
        }
        write_page(ids, strings, first, page, id_data.data());
        write_page(names, strings, first, page, name_data.data());
        if (feature)
            write_page(types, strings, first, page, type_data.data());
        first += page;
    }
}

void write_sparse(hid_t file, const Request& request, hid_t strings) {
    auto x = group(file, "X");
    encoding(x, "csr_matrix", "0.1.0", strings);
    const hsize_t rank = 2;
    const std::int64_t shape[] = {std::int64_t(request.observations), std::int64_t(request.features)};
    Handle shape_space(H5Screate_simple(1, &rank, nullptr));
    Handle shape_attr(H5Acreate2(x, "shape", H5T_STD_I64LE, shape_space, H5P_DEFAULT, H5P_DEFAULT));
    status(H5Awrite(shape_attr, H5T_NATIVE_INT64, shape), "Cannot write H5AD matrix shape");
    const bool continuous = request.value_type == QPX_FORMAT_CONTINUOUS_FLOAT64;
    const auto values = vector_dataset(x, "data", continuous ? H5T_IEEE_F64LE : H5T_STD_U64LE, request.entries);
    const auto indices = vector_dataset(x, "indices", H5T_STD_I64LE, request.entries);
    const auto indptr = vector_dataset(x, "indptr", H5T_STD_I64LE, request.observations + 1);
    std::array<qpx_matrix_writer_stored_v1, entries_per_page> entries{};
    std::array<std::int64_t, entries_per_page> index_data{}, offsets{};
    std::array<std::uint64_t, entries_per_page> counts{};
    std::array<double, entries_per_page> reals{};
    std::uint64_t next_row = 0, offset_start = 0;
    std::size_t offset_count = 0;
    const auto flush_offsets = [&] {
        write_page(indptr, H5T_NATIVE_INT64, offset_start, offset_count, offsets.data());
        offset_start += offset_count;
        offset_count = 0;
    };
    const auto add_offsets = [&](std::uint64_t through, std::uint64_t entry) {
        while (next_row <= through) {
            offsets[offset_count++] = std::int64_t(entry);
            ++next_row;
            if (offset_count == offsets.size()) {
                poll(request.cancel);
                flush_offsets();
            }
        }
    };
    qpx_matrix_writer_stored_v1 previous{};
    for (std::uint64_t first = 0; first < request.entries;) {
        poll(request.cancel);
        const auto page = std::min<std::uint64_t>(entries_per_page, request.entries - first);
        const auto source = request.stored(request.context, first, page, entries.data());
        if (source != QPX_READER_OK)
            fail("H5AD stored-entry page source refused", source);
        for (std::size_t i = 0; i < page; ++i) {
            const auto& row = entries[i];
            require(row.observation < request.observations && row.feature < request.features,
                    "H5AD stored entry is outside its axis");
            require(first + i == 0 || row.observation > previous.observation ||
                    (row.observation == previous.observation && row.feature > previous.feature),
                    "H5AD stored entries must be unique and strictly ordered");
            previous = row;
            add_offsets(row.observation, first + i);
            index_data[i] = std::int64_t(row.feature);
            if (continuous) {
                static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
                std::memcpy(&reals[i], &row.value, sizeof(double));
                require(std::isfinite(reals[i]), "H5AD continuous stored value must be finite");
            } else {
                counts[i] = row.value;
            }
        }
        write_page(indices, H5T_NATIVE_INT64, first, page, index_data.data());
        if (continuous)
            write_page(values, H5T_NATIVE_DOUBLE, first, page, reals.data());
        else
            write_page(values, H5T_NATIVE_UINT64, first, page, counts.data());
        first += page;
    }
    add_offsets(request.observations, request.entries);
    flush_offsets();
}

void write_anndata(hid_t file, const Request& request, const std::string& domain,
                   const std::string& frame) {
    const auto strings = variable_utf8();
    encoding(file, "anndata", "0.1.0", strings);
    write_axis(file, "obs", request, QPX_FORMAT_OBSERVATION_AXIS, request.observations, strings);
    write_axis(file, "var", request, QPX_FORMAT_FEATURE_AXIS, request.features, strings);
    write_sparse(file, request, strings);
    if (request.spatial) {
        const auto obsm = group(file, "obsm");
        encoding(obsm, "dict", "0.1.0", strings);
        const hsize_t dimensions[]{request.observations, 2};
        const Handle space(H5Screate_simple(2, dimensions, nullptr));
        const Handle xy(H5Dcreate2(obsm, "spatial", H5T_IEEE_F64LE, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
        encoding(xy, "array", "0.2.0", strings);
        std::array<double, 2 * strings_per_page> values{};
        for (std::uint64_t first = 0; first < request.observations;) {
            poll(request.cancel);
            const auto page = std::min<std::uint64_t>(strings_per_page, request.observations - first);
            const auto result = request.spatial(request.context, first, page, values.data());
            if (result != QPX_READER_OK)
                fail("H5AD spatial page source refused", result);
            for (std::size_t i = 0; i < page * 2; ++i)
                require(std::isfinite(values[i]), "H5AD spatial coordinates must be finite");
            const hsize_t start[]{first, 0}, count[]{page, 2};
            const Handle memory(H5Screate_simple(2, count, nullptr));
            status(H5Sselect_hyperslab(space, H5S_SELECT_SET, start, nullptr, count, nullptr),
                   "Cannot select H5AD spatial output page");
            status(H5Dwrite(xy, H5T_NATIVE_DOUBLE, memory, space, H5P_DEFAULT, values.data()),
                   "Cannot write H5AD spatial page");
            first += page;
        }
    }
    if (!domain.empty() || !frame.empty()) {
        auto uns = group(file, "uns");
        encoding(uns, "dict", "0.1.0", strings);
        Handle scalar(H5Screate(H5S_SCALAR));
        const auto store = [&](const char* key, const std::string& metadata) {
            if (metadata.empty()) return;
            Handle value(H5Dcreate2(uns, key, strings, scalar, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
            encoding(value, "string", "0.2.0", strings);
            const auto data = metadata.c_str();
            status(H5Dwrite(value, strings, H5S_ALL, H5S_ALL, H5P_DEFAULT, &data), "Cannot write H5AD provenance");
        };
        store("qpx_matrix_domain", domain);
        store("qpx_coordinate_frame", frame);
    }
    status(H5Fflush(file, H5F_SCOPE_GLOBAL), "Cannot flush staged H5AD file");
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size == sizeof(*request) && request->axis &&
                (request->stored || !request->entries) && request->observations &&
                request->observations <= axis_limit && request->features && request->features <= axis_limit &&
                request->entries <= entry_limit &&
                request->entries <= request->observations * request->features,
                "Invalid H5AD writer request or matrix bounds");
        const bool continuous = request->value_type == QPX_FORMAT_CONTINUOUS_FLOAT64;
        require(continuous || request->value_type == QPX_FORMAT_COUNTS_UINT64, "Unsupported H5AD writer value type");
        const auto domain = copy_string(request->continuous_domain, 256, request->cancel, !continuous);
        require(continuous || domain.empty(), "H5AD counts must not declare a continuous value domain");
        const auto frame = copy_string(request->coordinate_frame_json, 4096, request->cancel, !request->spatial);
        require(bool(request->spatial) == !frame.empty(), "H5AD coordinates and frame provenance must be supplied together");
        const auto path = copy_string(request->staging_path, 4096, request->cancel);
        require(std::filesystem::u8path(path).is_absolute(), "H5AD writer staging path must be absolute");
        if (!std::all_of(path.begin(), path.end(), [](unsigned char byte) {return byte < 128;})) {
            const auto* code_page = std::getenv("HDF5_PREFER_WINDOWS_CODE_PAGE");
            require(!code_page || !*code_page, "Unicode H5AD staging requires HDF5's default UTF-8 path handling");
        }
        auto lock = qpx_hdf5::library_lock(request->cancel);
        qpx_hdf5::Errors quiet;
        const hid_t file = H5Fcreate(path.c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
        require(file >= 0, "Cannot create a new H5AD staging file");
        try { write_anndata(file, *request, domain, frame); }
        catch (...) { H5Fclose(file); throw; }
        status(H5Fclose(file), "Cannot close staged H5AD file");
        poll(request->cancel);
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid H5AD writer descriptor");
        out->abi_version = QPX_MATRIX_WRITER_ABI_V1;
        out->domain = QPX_FORMAT_MATRIX_WRITER;
        out->reserved = 0;
        bool fit = text(out->provider_id, "org.qupathxx.h5ad-writer");
        fit = text(out->format_id, "h5ad") && fit;
        fit = text(out->display_name, "AnnData H5AD writer") && fit;
        fit = text(out->version, "1.0.0") && fit;
        fit = text(out->contract, "anndata-csr-writer/1") && fit;
        fit = text(out->profile, "windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_matrix_writer_entry_v1(std::uint32_t requested_abi, qpx_matrix_writer_api_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid matrix writer table");
        if (requested_abi != QPX_MATRIX_WRITER_ABI_V1)
            return QPX_READER_UNSUPPORTED;
        *out = {sizeof(*out), QPX_MATRIX_WRITER_ABI_V1, describe, encode};
        return QPX_READER_OK;
    });
}
