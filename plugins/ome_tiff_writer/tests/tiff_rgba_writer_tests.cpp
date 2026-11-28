// SPDX-License-Identifier: AGPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <qupathxx/image_writer_plugin.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
void check(bool condition, std::string_view message) {
    if (!condition)
        throw std::runtime_error(std::string(message));
}

struct Module {
    HMODULE handle;
    ~Module() {
        if (handle)
            FreeLibrary(handle);
    }
};

struct Error {
    std::array<char, 512> buffer{};
    qpx_reader_text_v1 text{buffer.data(), buffer.size(), 0};
};

void expect_status(qpx_reader_status_v1 status, qpx_reader_status_v1 expected, const Error& error,
                   std::string_view name) {
    if (status != expected) {
        const auto count = std::min<std::size_t>(error.buffer.size(), error.text.size);
        throw std::runtime_error(std::string(name) + " returned " + std::to_string(status) +
                                 ", expected " + std::to_string(expected) + " (" +
                                 std::string(error.buffer.data(), count) + ")");
    }
    if (expected != QPX_READER_OK)
        check(error.text.size > 0 && error.text.size <= error.buffer.size(),
              "Writer refusal omitted its diagnostic");
}

void check_descriptor(const qpx_image_writer_api_v1& api) {
    qpx_format_info_v1 info{};
    info.struct_size = static_cast<std::uint32_t>(sizeof(info));
    const std::array<qpx_reader_text_v1*, 6> fields{
        &info.provider_id, &info.format_id, &info.display_name, &info.version, &info.contract, &info.profile};
    constexpr std::array<std::string_view, 6> expected{
        "org.qupathxx.tiff-rgba-writer", "tiff-rgba", "TIFF straight-RGBA crop writer", "1.0.0",
        "tiff-6-rgba-raw/1", "windows-x64-msvc1944-release-md"};
    std::array<std::array<char, 128>, expected.size()> buffers{};
    for (std::size_t i = 0; i < fields.size(); ++i)
        *fields[i] = {buffers[i].data(), buffers[i].size(), 0};
    Error error;
    expect_status(api.describe(&info, &error.text), QPX_READER_OK, error, "describe");
    check(info.struct_size == sizeof(info) && info.abi_version == QPX_IMAGE_WRITER_ABI_V1 &&
              info.domain == QPX_FORMAT_IMAGE_WRITER && info.reserved == 0,
          "Unexpected TIFF writer descriptor ABI or domain");
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const auto& field = *fields[i];
        check(field.data == buffers[i].data() && field.capacity == buffers[i].size() &&
                  field.size == expected[i].size() &&
                  std::string_view(field.data, expected[i].size()) == expected[i],
              expected[i]);
    }
}

constexpr qpx_reader_string_v1 descriptor(std::string_view text) {
    return {text.data(), text.size()};
}

constexpr std::array<qpx_reader_string_v1, 5> tiff_names{
    descriptor("Channel 1"), descriptor("Channel 2"), descriptor("Channel 3"),
    descriptor("Channel 4"), descriptor("Channel 5")};
constexpr std::array<qpx_reader_string_v1, 4> png_names{
    descriptor("Red"), descriptor("Green"), descriptor("Blue"), descriptor("Alpha")};
constexpr auto tiff_provenance = descriptor(R"({"schema":"qpx.raw-image-export/1","reader":"tiff"})");
constexpr auto png_provenance = descriptor(R"({"schema":"qpx.raw-image-export/1","reader":"org.qupathxx.png"})");

struct EncodeIo {
    const std::vector<std::uint8_t>& pixels;
    std::size_t sample_bytes;
    std::vector<std::uint8_t> encoded{};
    std::uint64_t consumed = 0;
    bool samples_called = false;
};

qpx_reader_status_v1 QPX_FORMAT_CALL read_samples(void* context, std::uint32_t channel,
                                                   std::uint64_t first, std::uint64_t count,
                                                   char* output) noexcept {
    auto& io = *static_cast<EncodeIo*>(context);
    io.samples_called = true;
    const auto pixel_bytes = 4 * io.sample_bytes;
    const auto pixels = io.pixels.size() / pixel_bytes;
    if (channel >= 4 || !output || !count || count > 8192 || first >= pixels ||
        count > pixels - first || channel != io.consumed / pixels || first != io.consumed % pixels)
        return QPX_READER_INVALID_REQUEST;
    for (std::size_t i = 0; i < count; ++i) {
        const auto offset = (first + i) * pixel_bytes + channel * io.sample_bytes;
        std::memcpy(output + i * io.sample_bytes, io.pixels.data() + offset, io.sample_bytes);
    }
    io.consumed += count;
    return QPX_READER_OK;
}

qpx_reader_status_v1 QPX_FORMAT_CALL write_bytes(void* context, const char* bytes,
                                                 std::uint64_t count) noexcept {
    auto& io = *static_cast<EncodeIo*>(context);
    try {
        const auto* first = reinterpret_cast<const std::uint8_t*>(bytes);
        io.encoded.insert(io.encoded.end(), first, first + count);
        return QPX_READER_OK;
    } catch (...) {
        return QPX_READER_INTERNAL_ERROR;
    }
}

qpx_image_writer_request_v1 make_request(EncodeIo& io, std::uint32_t width, std::uint32_t height) {
    return {static_cast<std::uint32_t>(sizeof(qpx_image_writer_request_v1)),
            io.sample_bytes == 1 ? QPX_READER_UINT8 : QPX_READER_UINT16, 4, 0, width, height,
            1024u * 1024, 0, 0, tiff_names.data(), tiff_provenance, {}, &io, read_samples, write_bytes};
}

void verify_tiff(const EncodeIo& io, const qpx_image_writer_request_v1& request,
                 std::size_t rows_per_strip) {
    const auto& bytes = io.encoded;
    const auto little = [&](std::size_t offset, unsigned width) {
        check(offset <= bytes.size() && width <= bytes.size() - offset, "TIFF field outside the file");
        std::uint32_t value = 0;
        for (unsigned i = 0; i < width; ++i)
            value |= std::uint32_t(bytes[offset + i]) << (8 * i);
        return value;
    };
    check(little(0, 2) == 0x4949 && little(2, 2) == 42, "Expected little-endian Classic TIFF");
    const auto ifd = little(4, 4);
    check(ifd == 8, "Unexpected first IFD location");
    const auto entries = little(ifd, 2);
    check(entries == 16, "Unexpected straight-RGBA TIFF tag count");
    const auto ifd_end = ifd + 2 + entries * 12 + 4;
    check(little(ifd_end - 4, 4) == 0, "Expected one TIFF directory");

    struct Tag {
        std::uint32_t type, count;
        std::size_t slot;
    };
    std::map<std::uint32_t, Tag> tags;
    std::uint32_t previous = 0;
    for (std::uint32_t i = 0; i < entries; ++i) {
        const auto offset = ifd + 2 + 12 * i;
        const auto tag = little(offset, 2);
        check(tag > previous, "TIFF tags must be unique and ordered");
        tags.emplace(tag, Tag{little(offset + 2, 2), little(offset + 4, 4), offset + 8});
        previous = tag;
    }
    check(tags.count(270) == 0 && tags.count(34675) == 0, "Unexpected ImageDescription or ICC profile");
    constexpr std::uint32_t short_type = 3, long_type = 4, rational_type = 5;
    const auto tag_data = [&](std::uint32_t id, std::uint32_t type, std::size_t count) -> std::size_t {
        const auto& entry = tags.at(id);
        check(entry.type == type && entry.count == count,
              "Unexpected TIFF tag type or count for " + std::to_string(id));
        const auto length = count * (type == short_type ? 2u : type == long_type ? 4u : 8u);
        if (length <= 4)
            return entry.slot;
        const auto offset = little(entry.slot, 4);
        check(offset >= ifd_end && offset % 2 == 0 && offset <= bytes.size() &&
                  length <= bytes.size() - offset,
              "Invalid TIFF tag data offset");
        return offset;
    };
    const auto scalar = [&](std::uint32_t id, std::uint32_t type, std::uint64_t expected) {
        check(little(tag_data(id, type, 1), type == short_type ? 2u : 4u) == expected,
              "Unexpected TIFF scalar value for tag " + std::to_string(id));
    };
    scalar(256, long_type, request.width);
    scalar(257, long_type, request.height);
    scalar(259, short_type, 1);
    scalar(262, short_type, 2);
    scalar(274, short_type, 1);
    scalar(277, short_type, 4);
    scalar(278, long_type, rows_per_strip);
    scalar(284, short_type, 1);
    scalar(296, short_type, request.pitch_x ? 3u : 1u);
    scalar(338, short_type, 2);
    const auto bits = tag_data(258, short_type, 4);
    const auto formats = tag_data(339, short_type, 4);
    for (std::size_t c = 0; c < 4; ++c) {
        check(little(bits + 2 * c, 2) == 8 * io.sample_bytes, "Wrong BitsPerSample for RGBA channel");
        check(little(formats + 2 * c, 2) == 1, "Wrong SampleFormat for RGBA channel");
    }
    const auto check_resolution = [&](std::uint32_t id, double pitch) {
        const auto offset = tag_data(id, rational_type, 1);
        const auto numerator = little(offset, 4);
        const auto denominator = little(offset + 4, 4);
        check(numerator && denominator, "TIFF resolution rational has a zero component");
        if (pitch > 0) {
            const auto actual_pitch = 10000.0 * denominator / numerator;
            check(std::abs(actual_pitch / pitch - 1.0) <= 1e-8, "TIFF XY pitch changed");
        } else {
            check(numerator == 1 && denominator == 1, "Expected unitless 1:1 resolution");
        }
    };
    check_resolution(282, request.pitch_x);
    check_resolution(283, request.pitch_y);

    const auto strips = (request.height + rows_per_strip - 1) / rows_per_strip;
    const auto offsets = tag_data(273, long_type, strips);
    const auto counts = tag_data(279, long_type, strips);
    const auto row_bytes = request.width * 4 * io.sample_bytes;
    std::vector<std::uint8_t> packed;
    std::size_t next = little(offsets, 4);
    check(next >= ifd_end, "TIFF strips overlap the directory");
    for (std::size_t i = 0; i < strips; ++i) {
        const auto offset = little(offsets + i * 4, 4);
        const auto length = little(counts + i * 4, 4);
        const auto rows = std::min<std::size_t>(rows_per_strip, request.height - i * rows_per_strip);
        check(offset == next && length == rows * row_bytes && offset <= bytes.size() &&
                  length <= bytes.size() - offset,
              "TIFF strip offset or byte count differs from its row extent");
        packed.insert(packed.end(), bytes.data() + offset, bytes.data() + offset + length);
        next += length;
    }
    check(next == bytes.size() && packed == io.pixels, "TIFF did not preserve the exact interleaved RGBA bytes");
}

void encode_and_verify(const qpx_image_writer_api_v1& api, const qpx_image_writer_request_v1& request,
                       const EncodeIo& io, std::size_t rows_per_strip, std::string_view name) {
    Error error;
    expect_status(api.encode(&request, &error.text), QPX_READER_OK, error, name);
    check(io.consumed == io.pixels.size() / io.sample_bytes, "Writer did not consume each sample once");
    verify_tiff(io, request, rows_per_strip);
}

void check_valid_encodes(const qpx_image_writer_api_v1& api) {
    const std::vector<std::uint8_t> pixels8{
        11, 23, 37, 0, 17, 251, 5, 255, 43, 61, 71, 128,
        73, 89, 29, 1, 97, 41, 31, 0, 53, 83, 47, 170};
    EncodeIo tiff{pixels8, 1};
    auto request = make_request(tiff, 3, 2);
    request.pitch_x = 0.37;
    request.pitch_y = 1.23456789;
    encode_and_verify(api, request, tiff, 2, "calibrated TIFF UInt8 crop");

    const std::vector<std::uint8_t> pixels16{
        0x34, 0x12, 0xcd, 0xab, 0x90, 0x78, 0x00, 0x00,
        0x2a, 0x42, 0x7e, 0x85, 0x13, 0x57, 0xff, 0xff,
        0xfe, 0x01, 0x6a, 0x80, 0xa5, 0x02, 0x01, 0x80,
        0x10, 0x02, 0x20, 0x40, 0x45, 0x59, 0x00, 0x00};
    EncodeIo png{pixels16, 2};
    request = make_request(png, 2, 2);
    request.channel_names = png_names.data();
    request.provenance_json = png_provenance;
    encode_and_verify(api, request, png, 2, "unitless PNG UInt16 crop");

    constexpr std::uint32_t width = 257, height = 131;
    std::vector<std::uint8_t> multi_pixels(width * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto offset = (y * width + x) * 4;
            multi_pixels[offset] = static_cast<std::uint8_t>((x + 3 * y) % 256);
            multi_pixels[offset + 1] = static_cast<std::uint8_t>((13 * x + 5 * y + 19) % 256);
            multi_pixels[offset + 2] = static_cast<std::uint8_t>((7 * x + 11 * y + 37) % 256);
            multi_pixels[offset + 3] = (x + y) % 5 == 0 ? std::uint8_t{0} :
                static_cast<std::uint8_t>((3 * x + 17 * y + 43) % 256);
        }
    }
    EncodeIo multi{multi_pixels, 1};
    // A 1,028-byte row yields two 63-row strips and a five-row tail.
    encode_and_verify(api, make_request(multi, width, height), multi, 63, "multi-strip TIFF UInt8 crop");
}

std::int32_t QPX_FORMAT_CALL cancel(void* context) noexcept {
    ++*static_cast<unsigned*>(context);
    return 1;
}

void check_refusals(const qpx_image_writer_api_v1& api) {
    const std::vector<std::uint8_t> pixels{11, 23, 37, 0};
    const auto refuses = [&](std::string_view name, auto change, qpx_reader_status_v1 status = QPX_READER_INVALID_REQUEST) {
        EncodeIo io{pixels, 1};
        auto request = make_request(io, 1, 1);
        change(request);
        Error error;
        expect_status(api.encode(&request, &error.text), status, error, name);
        check(!io.samples_called && io.encoded.empty(), "Refused TIFF request read samples or emitted bytes");
    };
    refuses("three channels", [](auto& request) { request.channels = 3; });
    refuses("five channels", [](auto& request) { request.channels = 5; });
    refuses("Float32", [](auto& request) { request.sample_type = QPX_READER_FLOAT32; });
    refuses("Int16", [](auto& request) { request.sample_type = QPX_READER_INT16; });
    refuses("UInt32", [](auto& request) { request.sample_type = QPX_READER_UINT32; });
    refuses("missing provenance", [](auto& request) { request.provenance_json = {}; });
    refuses("short provenance", [](auto& request) { request.provenance_json = descriptor("{"); });
    const std::string oversized(128u * 1024 + 1, ' ');
    refuses("oversized provenance", [&](auto& request) { request.provenance_json = descriptor(oversized); });
    refuses("wrong provenance schema", [](auto& request) {
        request.provenance_json = descriptor(R"({"schema":"qpx.raw-region/1","reader":"tiff"})");
    });
    refuses("OME-Zarr provenance", [](auto& request) {
        request.provenance_json = descriptor(R"({"schema":"qpx.raw-image-export/1","reader":"ome-zarr"})");
    });
    refuses("PNG ICC provenance", [](auto& request) {
        request.provenance_json = descriptor(R"({"schema":"qpx.raw-image-export/1","reader":"org.qupathxx.png-icc"})");
    });
    refuses("ICC marker in TIFF provenance", [](auto& request) {
        request.provenance_json = descriptor(
            R"({"schema":"qpx.raw-image-export/1","reader":"tiff","icc_profile_sha256":null})");
    });
    refuses("wrong PNG channel names", [](auto& request) { request.provenance_json = png_provenance; });
    refuses("single-axis pitch", [](auto& request) { request.pitch_x = 0.5; });
    refuses("out-of-range pitch", [](auto& request) {
        request.pitch_x = 1e-8;
        request.pitch_y = 0.75;
    });
    refuses("output limit including header", [&](auto& request) { request.max_output_bytes = pixels.size(); });
    unsigned cancel_calls = 0;
    refuses("cancelled encode", [&](auto& request) { request.cancel = {cancel, &cancel_calls}; }, QPX_READER_CANCELLED);
    check(cancel_calls > 0, "Writer did not call the cancellation callback");
    refuses("short request struct", [](auto& request) { --request.struct_size; });
    refuses("nonzero reserved field", [](auto& request) { request.reserved = 1; });
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        check(argc == 2, "Usage: qpx_tiff_rgba_writer_tests <qpx_tiff_rgba_writer.dll>");
        const auto path = std::filesystem::absolute(std::filesystem::path(argv[1]));
        const Module module{LoadLibraryW(path.c_str())};
        if (!module.handle)
            throw std::runtime_error("Cannot load TIFF RGBA writer DLL (Win32 error " +
                                     std::to_string(GetLastError()) + ")");
        const auto address = GetProcAddress(module.handle, "qpx_image_writer_entry_v1");
        check(address != nullptr, "Writer DLL omitted qpx_image_writer_entry_v1");
        decltype(&qpx_image_writer_entry_v1) entry = nullptr;
        static_assert(sizeof(entry) == sizeof(address));
        std::memcpy(&entry, &address, sizeof(entry));
        qpx_image_writer_api_v1 api{};
        api.struct_size = static_cast<std::uint32_t>(sizeof(api));
        Error error;
        expect_status(entry(QPX_IMAGE_WRITER_ABI_V1, &api, &error.text), QPX_READER_OK, error, "writer entry");
        check(api.struct_size == sizeof(api) && api.abi_version == QPX_IMAGE_WRITER_ABI_V1 && api.describe && api.encode,
              "Incomplete TIFF RGBA writer table");
        check_descriptor(api);
        check_valid_encodes(api);
        check_refusals(api);
        std::cout << "Straight-RGBA TIFF ABI, exact sample bytes, strip layout, calibration and refusals passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
