// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/matrix_writer_plugin.h>
#include "../../format-common/hdf5_input.hpp"
#include <cstdlib>

namespace {
using namespace qpx_binary;
using qpx_hdf5::Handle;
using qpx_hdf5::status;
using Request = qpx_matrix_writer_request_v1;
constexpr std::uint64_t axis_limit = 1'000'000;
constexpr std::uint64_t cell_limit = 50'000'000;
constexpr std::size_t axis_page = 256;

std::string string(qpx_reader_string_v1 value, std::size_t limit, qpx_reader_cancel_v1 cancel, bool empty = false) {
    if (empty && !value.size) return {};
    require(value.data && value.size && value.size <= limit, "Invalid Loom writer string descriptor");
    std::string result(value.data, std::size_t(value.size));
    utf8(result, cancel);
    return result;
}

Handle group(hid_t parent, const char* name) {
    return Handle(H5Gcreate2(parent, name, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
}

Handle dataset(hid_t parent, const char* name, hid_t type, hid_t space, hid_t options = H5P_DEFAULT) {
    return Handle(H5Dcreate2(parent, name, type, space, H5P_DEFAULT, options, H5P_DEFAULT));
}

void scalar(hid_t parent, const char* name, hid_t strings, const char* value) {
    const Handle space(H5Screate(H5S_SCALAR));
    const auto field = dataset(parent, name, strings, space);
    status(H5Dwrite(field, strings, H5S_ALL, H5S_ALL, H5P_DEFAULT, &value), "Cannot write Loom file attribute");
}

void write(hid_t target, hid_t type, int rank, const hsize_t* first, const hsize_t* count, const void* bytes) {
    const Handle output(H5Dget_space(target));
    const Handle memory(H5Screate_simple(rank, count, nullptr));
    status(H5Sselect_hyperslab(output, H5S_SELECT_SET, first, nullptr, count, nullptr), "Cannot select Loom output page");
    status(H5Dwrite(target, type, memory, output, H5P_DEFAULT, bytes), "Cannot write Loom page");
}

void axes(hid_t parent, hid_t strings, const Request& request, std::uint32_t axis) {
    const bool feature = axis == QPX_FORMAT_FEATURE_AXIS;
    const hsize_t dimension = feature ? request.features : request.observations;
    const Handle space(H5Screate_simple(1, &dimension, nullptr));
    const auto ids = dataset(parent, "ID", strings, space);
    const auto names = dataset(parent, "Name", strings, space);
    const auto types = feature ? dataset(parent, "Type", strings, space) : Handle{};
    std::array<qpx_matrix_writer_axis_v1, axis_page> rows{};
    std::array<std::string, axis_page> id_values, name_values, type_values;
    std::array<const char*, axis_page> id_data{}, name_data{}, type_data{};
    for (hsize_t first = 0; first < dimension;) {
        poll(request.cancel);
        const auto count = std::min<hsize_t>(axis_page, dimension - first);
        const auto result = request.axis(request.context, axis, first, count, rows.data());
        if (result != QPX_READER_OK) fail("Loom axis page source refused", result);
        for (std::size_t i = 0; i < count; ++i) {
            id_values[i] = string(rows[i].id, 256, request.cancel);
            name_values[i] = string(rows[i].name, 256, request.cancel, true);
            id_data[i] = id_values[i].c_str();
            name_data[i] = name_values[i].c_str();
            if (feature) {
                type_values[i] = string(rows[i].type, 256, request.cancel, true);
                type_data[i] = type_values[i].c_str();
            } else {
                require(!rows[i].type.size, "Loom observation row cannot carry a feature type");
            }
        }
        write(ids, strings, 1, &first, &count, id_data.data());
        write(names, strings, 1, &first, &count, name_data.data());
        if (feature) write(types, strings, 1, &first, &count, type_data.data());
        first += count;
    }
}

void positions(hid_t parent, const Request& request) {
    const hsize_t dimension = request.observations;
    const Handle space(H5Screate_simple(1, &dimension, nullptr));
    const auto x = dataset(parent, "qpx_x", H5T_IEEE_F64LE, space);
    const auto y = dataset(parent, "qpx_y", H5T_IEEE_F64LE, space);
    std::array<double, 2 * axis_page> xy{};
    std::array<double, axis_page> x_data{}, y_data{};
    for (hsize_t first = 0; first < dimension;) {
        poll(request.cancel);
        const auto count = std::min<hsize_t>(axis_page, dimension - first);
        const auto result = request.spatial(request.context, first, count, xy.data());
        if (result != QPX_READER_OK) fail("Loom spatial page source refused", result);
        for (std::size_t i = 0; i < count; ++i) {
            x_data[i] = xy[2 * i];
            y_data[i] = xy[2 * i + 1];
            require(std::isfinite(x_data[i]) && std::isfinite(y_data[i]), "Loom coordinates must be finite");
        }
        write(x, H5T_NATIVE_DOUBLE, 1, &first, &count, x_data.data());
        write(y, H5T_NATIVE_DOUBLE, 1, &first, &count, y_data.data());
        first += count;
    }
}

class StoredPages {
    const Request& request_;
    std::array<qpx_matrix_writer_stored_v1, 4096> page_{};
    std::uint64_t fetched_ = 0, cursor_ = 0, used_ = 0;
public:
    explicit StoredPages(const Request& request) : request_(request) {}
    const qpx_matrix_writer_stored_v1* peek() {
        if (cursor_ == used_) {
            if (fetched_ == request_.entries) return nullptr;
            poll(request_.cancel);
            used_ = std::min<std::uint64_t>(page_.size(), request_.entries - fetched_);
            const auto result = request_.stored(request_.context, fetched_, used_, page_.data());
            if (result != QPX_READER_OK) fail("Loom stored page source refused", result);
            fetched_ += used_;
            cursor_ = 0;
        }
        return &page_[cursor_];
    }
    void advance() { ++cursor_; }
};

void matrix(hid_t file, hid_t layers, const Request& request) {
    const bool real = request.value_type == QPX_FORMAT_CONTINUOUS_FLOAT64;
    const auto type = real ? H5T_IEEE_F64LE : H5T_STD_U64LE;
    const hsize_t dimensions[] = {request.features, request.observations};
    const auto stride = std::max<hsize_t>(1, std::min<hsize_t>({256, request.observations, 65'536 / request.features}));
    const hsize_t chunk[] = {std::min<hsize_t>(request.features, 1024), stride};
    const Handle space(H5Screate_simple(2, dimensions, nullptr));
    const Handle options(H5Pcreate(H5P_DATASET_CREATE));
    status(H5Pset_chunk(options, 2, chunk), "Cannot configure Loom matrix chunks");
    status(H5Pset_deflate(options, 4), "Cannot configure Loom compression");
    const auto values = dataset(file, "matrix", type, space, options);
    const auto presence = dataset(layers, "qpx_stored", H5T_STD_U8LE, space, options);
    std::vector<std::uint64_t> data(request.features * stride);
    std::vector<std::uint8_t> present(data.size());
    StoredPages entries(request);
    std::uint64_t previous = 0;
    bool have_previous = false;
    for (hsize_t first_col = 0; first_col < request.observations;) {
        poll(request.cancel);
        const auto columns = std::min(stride, request.observations - first_col);
        const auto end = first_col + columns;
        const auto cells = request.features * columns;
        std::fill_n(data.begin(), cells, 0);
        std::fill_n(present.begin(), cells, std::uint8_t{0});
        while (const auto* row = entries.peek()) {
            if (row->observation >= end) break;
            require(row->observation >= first_col && row->feature < request.features, "Loom stored row is outside its axes");
            const auto key = row->observation * request.features + row->feature;
            require(!have_previous || key > previous, "Loom stored rows must be unique and ordered");
            if (real) {
                double value;
                std::memcpy(&value, &row->value, sizeof(value));
                require(std::isfinite(value), "Loom continuous value must be finite");
            }
            const auto i = row->feature * columns + (row->observation - first_col);
            data[i] = row->value;
            present[i] = 1;
            previous = key;
            have_previous = true;
            entries.advance();
        }
        const hsize_t first[] = {0, first_col};
        const hsize_t count[] = {request.features, columns};
        // The Windows x64 writer stores the native bits directly as little-endian.
        write(values, type, 2, first, count, data.data());
        write(presence, H5T_NATIVE_UCHAR, 2, first, count, present.data());
        first_col = end;
    }
    require(!entries.peek(), "Loom stored row is outside its axes");
}

void write_loom(hid_t file, const Request& request, const std::string& domain, const std::string& frame) {
    const auto attrs = group(file, "attrs");
    const auto features = group(file, "row_attrs");
    const auto observations = group(file, "col_attrs");
    const auto layers = group(file, "layers");
    group(file, "row_graphs");
    group(file, "col_graphs");
    const Handle strings(H5Tcopy(H5T_C_S1));
    status(H5Tset_size(strings, H5T_VARIABLE), "Cannot configure Loom strings");
    status(H5Tset_cset(strings, H5T_CSET_UTF8), "Cannot configure Loom UTF-8 strings");
    scalar(attrs, "LOOM_SPEC_VERSION", strings, "3.0.0");
    scalar(attrs, "qpx_matrix_domain", strings, domain.c_str());
    axes(features, strings, request, QPX_FORMAT_FEATURE_AXIS);
    axes(observations, strings, request, QPX_FORMAT_OBSERVATION_AXIS);
    if (request.spatial) {
        scalar(attrs, "qpx_coordinate_frame", strings, frame.c_str());
        positions(observations, request);
    }
    matrix(file, layers, request);
    status(H5Fflush(file, H5F_SCOPE_GLOBAL), "Cannot flush staged Loom file");
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size == sizeof(*request) && request->axis &&
                request->observations && request->observations <= axis_limit &&
                request->features && request->features <= axis_limit, "Invalid Loom writer axes");
        require(request->features * request->observations <= cell_limit,
                "Loom dense projection exceeds 50000000 cells");
        require(request->entries <= request->features * request->observations && (request->stored || !request->entries),
                "Invalid Loom stored-entry descriptor");
        const bool real = request->value_type == QPX_FORMAT_CONTINUOUS_FLOAT64;
        require(real || request->value_type == QPX_FORMAT_COUNTS_UINT64, "Unsupported Loom value type");
        const auto domain = real ? string(request->continuous_domain, 128, request->cancel) : std::string("raw-counts");
        require((real && domain != "raw-counts") || (!real && !request->continuous_domain.size), "Invalid Loom value domain");
        const auto frame = string(request->coordinate_frame_json, 4096, request->cancel, !request->spatial);
        require(bool(request->spatial) == !frame.empty(), "Loom positions and frame must be supplied together");
        const auto path = string(request->staging_path, 4096, request->cancel);
        require(std::filesystem::u8path(path).is_absolute(), "Loom staging path must be absolute");
        if (!std::all_of(path.begin(), path.end(), [](unsigned char byte) {return byte < 128;})) {
            const auto* code_page = std::getenv("HDF5_PREFER_WINDOWS_CODE_PAGE");
            require(!code_page || !*code_page, "Unicode Loom staging requires HDF5's default UTF-8 path handling");
        }
        auto lock = qpx_hdf5::library_lock(request->cancel);
        qpx_hdf5::Errors quiet;
        const auto file = H5Fcreate(path.c_str(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT);
        require(file >= 0, "Cannot create a new Loom staging file");
        try { write_loom(file, *request, domain, frame); }
        catch (...) { H5Fclose(file); throw; }
        status(H5Fclose(file), "Cannot close staged Loom file");
        poll(request->cancel);
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid Loom writer descriptor");
        out->abi_version = QPX_MATRIX_WRITER_ABI_V1;
        out->domain = QPX_FORMAT_MATRIX_WRITER;
        out->reserved = 0;
        bool fit = text(out->provider_id, "org.qupathxx.loom-writer");
        fit = text(out->format_id, "loom") && fit;
        fit = text(out->display_name, "Loom 3 writer") && fit;
        fit = text(out->version, "1.0.0") && fit;
        fit = text(out->contract, "loom3-typed-matrix-writer/1") && fit;
        fit = text(out->profile, "windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_matrix_writer_entry_v1(std::uint32_t abi, qpx_matrix_writer_api_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid matrix writer table");
        if (abi != QPX_MATRIX_WRITER_ABI_V1) return QPX_READER_UNSUPPORTED;
        *out = {sizeof(*out), QPX_MATRIX_WRITER_ABI_V1, describe, encode};
        return QPX_READER_OK;
    });
}
