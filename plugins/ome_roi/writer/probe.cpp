// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/annotation_writer_plugin.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
using Entry = decltype(&qpx_annotation_writer_entry_v1);
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Module {
#ifdef _WIN32
    HMODULE handle;
    explicit Module(const std::filesystem::path& path) : handle(LoadLibraryW(path.c_str())) {}
    ~Module() { if (handle) FreeLibrary(handle); }
    Entry entry() const { return reinterpret_cast<Entry>(GetProcAddress(handle, "qpx_annotation_writer_entry_v1")); }
#else
    void* handle;
    explicit Module(const std::filesystem::path& path) : handle(dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)) {}
    ~Module() { if (handle) dlclose(handle); }
    Entry entry() const { return reinterpret_cast<Entry>(dlsym(handle, "qpx_annotation_writer_entry_v1")); }
#endif
};

qpx_reader_status_v1 QPX_FORMAT_CALL append(void* context, const char* data, std::uint64_t count) {
    try {
        static_cast<std::string*>(context)->append(data, std::size_t(count));
        return QPX_READER_OK;
    } catch (...) {
        return QPX_READER_IO_ERROR;
    }
}
qpx_reader_status_v1 QPX_FORMAT_CALL reject(void*, const char*, std::uint64_t) {
    return QPX_READER_IO_ERROR;
}
std::int32_t QPX_FORMAT_CALL cancelled(void*) { return 1; }
}

int main(int argc, char** argv) {
    try {
        check(argc == 3, "Expected WRITER_MODULE OUTPUT_XML");
        Module module(std::filesystem::u8path(argv[1]));
        check(module.handle, "Cannot load OME ROI writer");
        const auto entry = module.entry();
        check(entry, "Annotation writer entry is missing");
        std::array<char, 512> message{};
        qpx_reader_text_v1 error{message.data(), message.size(), 0};
        qpx_annotation_writer_api_v1 api{};
        api.struct_size = sizeof(api);
        check(entry(2, &api, &error) == QPX_READER_UNSUPPORTED, "Unsupported writer ABI was accepted");
        check(entry(1, &api, &error) == QPX_READER_OK && api.abi_version == 1 &&
              api.struct_size == sizeof(api) && api.describe && api.encode, "Invalid annotation writer table");
        qpx_format_info_v1 info{};
        info.struct_size = sizeof(info);
        std::array<std::array<char, 128>, 6> description{};
        auto text = [&](std::size_t i) { return qpx_reader_text_v1{description[i].data(), description[i].size(), 0}; };
        info.provider_id = text(0); info.format_id = text(1); info.display_name = text(2);
        info.version = text(3); info.contract = text(4); info.profile = text(5);
        check(api.describe(&info, &error) == QPX_READER_OK && info.domain == QPX_FORMAT_ANNOTATION_WRITER &&
              std::string(info.contract.data, std::size_t(info.contract.size)) == "ome-2016-06-vector-roi-writer/1",
              "Unexpected writer description");

        const std::string name = u8"Cell & \"control\" <μ>";
        const std::array<double, 8> xy{1.0000000000000002, 2.25, 3, 4, 4, 6, 1, 5};
        const std::array<double, 4> ellipse{5, 5, 2, 1};
        const std::array<std::uint64_t, 6> counts{1, 2, 2, 2, 4, 3};
        std::array<qpx_annotation_writer_shape_v1, 6> shapes{};
        for (unsigned i = 0; i < shapes.size(); ++i) {
            auto& shape = shapes[i];
            shape = {sizeof(shape), i + 1, 0, 0, i + 1, -1, -1, -1, 0, {}, xy.data(), counts[i]};
        }
        shapes.front().name = {name.data(), name.size()};
        shapes[3].xy = ellipse.data();
        shapes.front().flags = QPX_ANNOTATION_OBJECT_COLOR_RGB | QPX_ANNOTATION_OBJECT_LOCKED;
        shapes.front().rgb = 0xff1088;
        shapes.front().c = 0;
        shapes.front().z = 0;
        shapes.front().t = 0;
        std::string xml;
        qpx_annotation_writer_request_v1 request{sizeof(request), 0, shapes.data(), shapes.size(),
                                                 64 * 1024, {}, append, &xml};
        const auto status = api.encode(&request, &error);
        check(status == QPX_READER_OK, message.data());
        check(xml.find("X=\"1.0000000000000002\"") != std::string::npos &&
              xml.find("StrokeColor=\"-15693569\"") != std::string::npos &&
              xml.find("Locked=\"true\"") != std::string::npos &&
              xml.find("TheC=\"0\" TheZ=\"0\" TheT=\"0\"") != std::string::npos &&
              xml.find(u8"Name=\"Cell &amp; &quot;control&quot; &lt;μ&gt;\"") != std::string::npos,
              "Precision, color, locks, plane or XML escape changed");
        const auto expected = xml;
        xml.clear();
        request.max_output_bytes = expected.size();
        check(api.encode(&request, &error) == QPX_READER_OK && xml == expected, "Exact output ceiling changed bytes");
        xml.clear();
        --request.max_output_bytes;
        check(api.encode(&request, &error) == QPX_READER_INVALID_REQUEST, "Output ceiling was ignored");
        request.max_output_bytes = 64 * 1024;
        const auto preflight = [&] {
            xml.clear();
            check(api.encode(&request, &error) == QPX_READER_INVALID_REQUEST && xml.empty(),
                  "Invalid source reached the XML sink");
        };
        const auto last = shapes.back();
        shapes.back().id = shapes.front().id;
        preflight();
        shapes.back() = last;
        shapes.back().z = -2;
        preflight();
        shapes.back() = last;
        const double invalid[]{std::numeric_limits<double>::infinity(), 0};
        shapes.front().xy = invalid;
        preflight();
        shapes.front().xy = xy.data();
        shapes[3].xy = xy.data();
        preflight();
        shapes[3].xy = ellipse.data();
        const std::string bad_name(1, char(1));
        shapes.front().name = {bad_name.data(), bad_name.size()};
        preflight();
        shapes.front().name = {name.data(), name.size()};
        request.cancel.is_cancelled = cancelled;
        check(api.encode(&request, &error) == QPX_READER_CANCELLED && xml.empty(), "Cancellation was ignored");
        request.cancel = {};
        request.sink = reject;
        check(api.encode(&request, &error) == QPX_READER_IO_ERROR, "Output sink refusal was hidden");

        std::ofstream output(std::filesystem::u8path(argv[2]), std::ios::out | std::ios::binary);
        output.write(expected.data(), std::streamsize(expected.size()));
        output.close();
        check(bool(output), "Cannot save validation XML");
        std::cout << "OME ROI writer ABI, six shapes, exact bounds and refusals passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
