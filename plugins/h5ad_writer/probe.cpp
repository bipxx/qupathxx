// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/matrix_writer_plugin.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <windows.h>

namespace {
void check(bool okay, const char* message) {
    if (!okay) throw std::runtime_error(message);
}
struct AxisRow { std::string id,name,type; };
struct Data {
    std::vector<AxisRow> observations,features;
    std::vector<qpx_matrix_writer_stored_v1> entries;
};
qpx_reader_string_v1 text(const std::string& value) { return {value.data(),value.size()}; }
qpx_reader_status_v1 QPX_FORMAT_CALL axis(void* context, std::uint32_t type,
    std::uint64_t first, std::uint64_t count, qpx_matrix_writer_axis_v1* output) {
    const auto& data = *static_cast<Data*>(context);
    const auto& values = type == QPX_FORMAT_FEATURE_AXIS ? data.features : data.observations;
    if (first > values.size() || count > values.size() - first)
        return QPX_READER_INVALID_REQUEST;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto& row = values[first + i];
        output[i] = {text(row.id),text(row.name),text(row.type)};
    }
    return QPX_READER_OK;
}
qpx_reader_status_v1 QPX_FORMAT_CALL stored(void* context, std::uint64_t first,
    std::uint64_t count, qpx_matrix_writer_stored_v1* output) {
    const auto& entries = static_cast<Data*>(context)->entries;
    if (first > entries.size() || count > entries.size() - first)
        return QPX_READER_INVALID_REQUEST;
    std::copy_n(entries.data() + first, count, output);
    return QPX_READER_OK;
}
std::uint64_t bits(double value) {
    std::uint64_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}
std::int32_t QPX_FORMAT_CALL stop(void*) { return 1; }
qpx_reader_status_v1 QPX_FORMAT_CALL spatial(void*, std::uint64_t first,
    std::uint64_t count, double* xy) {
    for (std::uint64_t i = 0; i < count; ++i) {
        xy[2*i] = double(first + i) + 0.25;
        xy[2*i+1] = -double(first + i) - 0.5;
    }
    return QPX_READER_OK;
}
}

int main(int argc, char** argv) {
    try {
        check(argc == 3, "Expected WRITER_MODULE NEW_OUTPUT_DIRECTORY");
        const auto module_path = std::filesystem::u8path(argv[1]);
        std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)>
            module(LoadLibraryW(module_path.c_str()), FreeLibrary);
        check(bool(module), "Cannot load native H5AD writer");
        auto entry = reinterpret_cast<decltype(&qpx_matrix_writer_entry_v1)>(
            GetProcAddress(module.get(), "qpx_matrix_writer_entry_v1"));
        check(entry != nullptr, "Native H5AD writer entry is missing");
        qpx_matrix_writer_api_v1 api{};
        api.struct_size = sizeof(api);
        std::array<char, 512> message{};
        qpx_reader_text_v1 error{message.data(), message.size(), 0};
        check(entry(2, &api, &error) == QPX_READER_UNSUPPORTED, "Unimplemented H5AD writer ABI was admitted");
        check(entry(1, &api, &error) == QPX_READER_OK && api.abi_version == 1 && api.describe && api.encode,
              "Native H5AD writer table differs");
        const auto output = std::filesystem::absolute(std::filesystem::u8path(argv[2]));
        check(std::filesystem::create_directories(output), "Output directory must be new");
        Data data;
        for (unsigned i = 0; i < 300; ++i)
            data.observations.push_back({"obs-" + std::to_string(i), i == 0 ? u8"μ observation" : "", ""});
        for (unsigned i = 0; i < 4100; ++i)
            data.features.push_back({"feature-" + std::to_string(i), i == 0 ? u8"β feature" : "",
                                    i % 2 ? "Gene" : "Probe"});
        for (unsigned i = 0; i < 4098; ++i)
            data.entries.push_back({0, i, i == 0 ? 0 : (i == 1 ? UINT64_MAX : UINT64_C(9007199254740993) + i)});
        data.entries.push_back({299,0,15});
        data.entries.push_back({299,4099,2});
        const auto emit = [&](const char* file, std::uint32_t kind, const std::string& domain,
                              qpx_reader_status_v1 expected=QPX_READER_OK, bool cancel=false, bool framed=true) {
            const auto path = (output/std::filesystem::u8path(file)).u8string();
            const std::string frame = framed ? R"({"id":"authored","unit":"pixel","c":0,"z":0,"t":0})" : "";
            const qpx_matrix_writer_request_v1 request{sizeof(request),kind,data.observations.size(),
                data.features.size(),data.entries.size(),text(path),text(domain),text(frame),{cancel?stop:nullptr,nullptr},
                &data,axis,stored,spatial};
            const auto result=api.encode(&request,&error);
            if (result!=expected)
                throw std::runtime_error(file+std::string(": ")+std::string(message.data(),std::size_t(error.size)));
        };
        emit("counts.h5ad", QPX_FORMAT_COUNTS_UINT64, "");
        emit(u8"回転.h5ad", QPX_FORMAT_COUNTS_UINT64, "");
        check(std::filesystem::is_regular_file(output/std::filesystem::u8path(u8"回転.h5ad")),
              "Unicode path did not name the staged H5AD");
        emit("missing-frame.h5ad", QPX_FORMAT_COUNTS_UINT64, "", QPX_READER_INVALID_REQUEST, false, false);
        check(!std::filesystem::exists(output/"missing-frame.h5ad"), "Unframed coordinates created a file");
        emit("counts.h5ad", QPX_FORMAT_COUNTS_UINT64, "", QPX_READER_INVALID_REQUEST);
        emit("cancelled.h5ad", QPX_FORMAT_COUNTS_UINT64, "", QPX_READER_CANCELLED, true);
        check(!std::filesystem::exists(output/"cancelled.h5ad"), "Cancelled writer created a file");
        data.entries = {{1,2,bits(-0.0)},{1,3,bits(1.0000000000000002)},{298,4099,bits(-7.5)}};
        emit("real.h5ad", QPX_FORMAT_CONTINUOUS_FLOAT64, "normalized-intensity");
        data.entries[0].value = bits(std::numeric_limits<double>::infinity());
        emit("nonfinite.h5ad", QPX_FORMAT_CONTINUOUS_FLOAT64, "normalized-intensity", QPX_READER_INVALID_REQUEST);
        data.entries = {{1,2,10},{1,2,11}};
        emit("duplicate.h5ad", QPX_FORMAT_COUNTS_UINT64, "", QPX_READER_INVALID_REQUEST);
        data.entries.clear();
        emit("empty.h5ad", QPX_FORMAT_COUNTS_UINT64, "");
        std::cout << "Native H5AD writer ABI, cancellation, new-only and typed CSR checks passed\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
