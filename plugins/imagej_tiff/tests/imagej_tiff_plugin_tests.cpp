// SPDX-License-Identifier: AGPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <qupathxx/reader_plugin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t width = 3, height = 3, rows_per_strip = 2;
constexpr std::uint32_t channel_count = 3, slice_count = 2, frame_count = 4;
constexpr std::uint32_t plane_count = channel_count * slice_count * frame_count;
constexpr std::uint32_t labl = 0x6c61626cu, info = 0x696e666fu, rang = 0x72616e67u;
constexpr std::uint64_t open_budget = 4u * 1024u * 1024u;

enum Axis : std::size_t { channel_axis, z_axis, time_axis };
using Axes = std::array<Axis, 3>;
struct Plane { std::uint32_t c, z, t; };
struct Fixture {
    bool big_endian = false;
    std::uint32_t sample_type = QPX_READER_UINT8;
    const char* order = nullptr;
    Axes slow_to_fast{time_axis, z_axis, channel_axis};
    std::string properties;
    std::uint32_t images = plane_count;
    bool overlap_strips = false;
};

void check(bool condition, std::string_view message) {
    if (!condition)
        throw std::runtime_error(std::string(message));
}

struct TextBuffer {
    std::array<char, 512> storage{};
    qpx_reader_text_v1 text{storage.data(), storage.size(), 0};

    std::string_view view() const {
        return {storage.data(), static_cast<std::size_t>(std::min(text.size, text.capacity))};
    }
};

void expect_status(qpx_reader_status_v1 actual, qpx_reader_status_v1 expected,
                   const TextBuffer& error, std::string_view label, std::string_view reason = {}) {
    if (actual != expected || (actual == QPX_READER_OK && error.text.size != 0) ||
        (!reason.empty() && error.view().find(reason) == std::string_view::npos)) {
        throw std::runtime_error(std::string(label) + " returned status " + std::to_string(actual) +
                                 ", expected " + std::to_string(expected) + " (" +
                                 std::string(error.view()) + ")");
    }
}

std::uint32_t bytes_per_sample(std::uint32_t type) {
    if (type == QPX_READER_UINT8)
        return 1;
    if (type == QPX_READER_UINT16)
        return 2;
    check(type == QPX_READER_FLOAT32, "Unknown fixture sample type");
    return 4;
}

constexpr std::array<std::uint32_t, width * height> float_preview_bits{
    0x80000000u, 0x7fc01234u, 0xff800000u, 0xbf000000u, 0u,
    0x3e800000u, 0x3f000000u, 0x3f800000u, 0x40000000u};

std::uint32_t sample_bits(std::uint32_t type, Plane plane, std::uint32_t y, std::uint32_t x) {
    const auto index = (((plane.t * slice_count + plane.z) * channel_count + plane.c) * height + y) *
                       width + x;
    if (type == QPX_READER_UINT8)
        return index + 17;
    if (type == QPX_READER_UINT16)
        return 513 + index * 251;
    if (plane.c == 0 && plane.z == 0 && plane.t == 0)
        return float_preview_bits[y * width + x];
    if (plane.c == 1 && plane.z == 1 && plane.t == 3 && y == 1)
        return float_preview_bits[x];
    return 0x3e000000u + index * 0x20000u;
}

std::vector<Plane> planes_in_file(const Axes& slow_to_fast) {
    constexpr std::array<std::uint32_t, 3> sizes{channel_count, slice_count, frame_count};
    const auto [slow, middle, fast] = slow_to_fast;
    std::array<std::uint32_t, 3> index{};
    std::vector<Plane> pages;
    for (index[slow] = 0; index[slow] < sizes[slow]; ++index[slow])
        for (index[middle] = 0; index[middle] < sizes[middle]; ++index[middle])
            for (index[fast] = 0; index[fast] < sizes[fast]; ++index[fast])
                pages.push_back({index[channel_axis], index[z_axis], index[time_axis]});
    return pages;
}

void write_word(Bytes& bytes, std::size_t offset, std::uint32_t value, unsigned size,
                bool big_endian) {
    for (unsigned i = 0; i < size; ++i) {
        const auto shift = 8u * (big_endian ? size - 1u - i : i);
        bytes[offset + i] = static_cast<std::uint8_t>(value >> shift);
    }
}

void append_word(Bytes& bytes, std::uint32_t value, unsigned size, bool big_endian) {
    const auto offset = bytes.size();
    bytes.resize(offset + size);
    write_word(bytes, offset, value, size, big_endian);
}

struct Tag {
    std::uint16_t id, type;
    std::uint32_t count;
    Bytes bytes;
    std::uint32_t location = 0;
};

class TiffWriter {
    bool big_endian_;
    Bytes contents_;
    std::size_t next_ifd_field_ = 4;

    void word(std::uint32_t value, unsigned byte_count) {
        append_word(contents_, value, byte_count, big_endian_);
    }

    std::uint32_t size() const { return static_cast<std::uint32_t>(contents_.size()); }

    void align() {
        if (contents_.size() % 2 != 0)
            contents_.push_back(0);
    }

public:
    explicit TiffWriter(bool big_endian)
        : big_endian_(big_endian),
          contents_(2, static_cast<std::uint8_t>(big_endian ? 'M' : 'I')) {
        word(42, 2);
        word(0, 4);
    }

    std::uint32_t payload(const Bytes& data) {
        align();
        const auto offset = size();
        contents_.insert(contents_.end(), data.begin(), data.end());
        return offset;
    }

    Tag number(std::uint16_t id, std::uint32_t value) const {
        Tag tag{id, 3, 1, {}};
        append_word(tag.bytes, value, 2, big_endian_);
        return tag;
    }

    Tag numbers(std::uint16_t id, const std::vector<std::uint32_t>& values) const {
        Tag tag{id, 4, static_cast<std::uint32_t>(values.size()), {}};
        for (const auto value : values)
            append_word(tag.bytes, value, 4, big_endian_);
        return tag;
    }

    Tag resolution(std::uint16_t id, std::uint32_t numerator) const {
        Tag tag{id, 5, 1, {}};
        append_word(tag.bytes, numerator, 4, big_endian_);
        append_word(tag.bytes, 1, 4, big_endian_);
        return tag;
    }

    void directory(std::vector<Tag> tags) {
        std::sort(tags.begin(), tags.end(), [](const Tag& a, const Tag& b) { return a.id < b.id; });
        for (auto& tag : tags)
            if (tag.bytes.size() > 4)
                tag.location = payload(tag.bytes);
        align();
        write_word(contents_, next_ifd_field_, size(), 4, big_endian_);
        word(static_cast<std::uint32_t>(tags.size()), 2);
        for (const auto& tag : tags) {
            word(tag.id, 2);
            word(tag.type, 2);
            word(tag.count, 4);
            if (tag.bytes.size() > 4) {
                word(tag.location, 4);
            } else {
                contents_.insert(contents_.end(), tag.bytes.begin(), tag.bytes.end());
                contents_.resize(contents_.size() + 4 - tag.bytes.size(), 0);
            }
        }
        next_ifd_field_ = contents_.size();
        word(0, 4);
    }

    void save(const fs::path& path) const {
        std::ofstream stream(path, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(contents_.data()),
                     static_cast<std::streamsize>(contents_.size()));
        stream.close();
        check(static_cast<bool>(stream), "Unable to write fixture " + path.u8string());
    }
};

struct MetadataBlock { std::uint32_t type; std::vector<Bytes> items; };
struct Metadata {
    std::vector<std::uint32_t> counts;
    Bytes data;
    bool write_counts = true;
    bool write_data = true;
    std::uint16_t data_type = 7;
};

Metadata make_metadata(bool big_endian, const std::vector<MetadataBlock>& blocks) {
    Metadata metadata;
    metadata.data = big_endian ? Bytes{'I', 'J', 'I', 'J'} : Bytes{'J', 'I', 'J', 'I'};
    for (const auto& block : blocks) {
        append_word(metadata.data, block.type, 4, big_endian);
        append_word(metadata.data, static_cast<std::uint32_t>(block.items.size()), 4, big_endian);
    }
    metadata.counts.push_back(static_cast<std::uint32_t>(metadata.data.size()));
    for (const auto& block : blocks) {
        for (const auto& item : block.items) {
            metadata.counts.push_back(static_cast<std::uint32_t>(item.size()));
            metadata.data.insert(metadata.data.end(), item.begin(), item.end());
        }
    }
    return metadata;
}

Bytes utf16(std::u16string_view label, bool big_endian) {
    Bytes bytes;
    for (const auto unit : label)
        append_word(bytes, unit, 2, big_endian);
    return bytes;
}

MetadataBlock channel_labels(const Fixture& fixture, bool big_endian, bool varying = false) {
    const std::array<Bytes, channel_count> labels{
        utf16(u"DAPI", big_endian), utf16(u"\u03b1-SMA", big_endian),
        utf16(u"\U0001f52c marker", big_endian)};
    MetadataBlock block{labl, {}};
    for (const auto page : planes_in_file(fixture.slow_to_fast))
        block.items.push_back(varying && page.c == 1 && page.z == 1 ?
                              utf16(u"another slice", big_endian) : labels[page.c]);
    return block;
}

fs::path write_fixture(const fs::path& root, const std::string& name, const Fixture& fixture,
                       const Metadata* metadata = nullptr) {
    std::string description = "ImageJ=1.54p\nimages=" + std::to_string(fixture.images) +
                              "\nchannels=" + std::to_string(channel_count) +
                              "\nslices=" + std::to_string(slice_count) +
                              "\nframes=" + std::to_string(frame_count) + '\n';
    if (fixture.order)
        description += std::string("order=") + fixture.order + '\n';
    description += fixture.properties;
    description.push_back('\0');

    TiffWriter tiff(fixture.big_endian);
    bool first = true;
    const auto sample_size = bytes_per_sample(fixture.sample_type);
    const auto sample_format = fixture.sample_type == QPX_READER_FLOAT32 ? 3u : 1u;
    for (const auto page : planes_in_file(fixture.slow_to_fast)) {
        std::vector<std::uint32_t> offsets, lengths;
        for (std::uint32_t y = 0; y < height; y += rows_per_strip) {
            Bytes strip;
            for (auto row = y; row < std::min(y + rows_per_strip, height); ++row)
                for (std::uint32_t x = 0; x < width; ++x)
                    append_word(strip, sample_bits(fixture.sample_type, page, row, x), sample_size,
                                fixture.big_endian);
            offsets.push_back(tiff.payload(strip));
            lengths.push_back(static_cast<std::uint32_t>(strip.size()));
        }
        if (first && fixture.overlap_strips)
            offsets[1] = offsets[0];
        std::vector<Tag> tags{
            tiff.number(256, width), tiff.number(257, height), tiff.number(258, sample_size * 8),
            tiff.number(259, 1), tiff.number(262, 1), tiff.numbers(273, offsets),
            tiff.number(274, 1), tiff.number(277, 1), tiff.number(278, rows_per_strip),
            tiff.numbers(279, lengths), tiff.resolution(282, 4), tiff.resolution(283, 2),
            tiff.number(296, 1), tiff.number(339, sample_format)};
        if (first) {
            const auto* data = reinterpret_cast<const std::uint8_t*>(description.data());
            tags.push_back({270, 2, static_cast<std::uint32_t>(description.size()),
                            Bytes(data, data + description.size())});
            if (metadata && metadata->write_counts)
                tags.push_back(tiff.numbers(50838, metadata->counts));
            if (metadata && metadata->write_data)
                tags.push_back({50839, metadata->data_type,
                                static_cast<std::uint32_t>(metadata->data.size()), metadata->data});
            first = false;
        }
        tiff.directory(std::move(tags));
    }
    const auto path = root / (name + ".tif");
    tiff.save(path);
    return path;
}

struct ModuleCloser {
    void operator()(HMODULE module) const noexcept { FreeLibrary(module); }
};
using Module = std::unique_ptr<std::remove_pointer_t<HMODULE>, ModuleCloser>;
using Image = std::unique_ptr<void, decltype(qpx_reader_api_v1::destroy)>;

qpx_reader_api_v1 load_api(HMODULE module) {
    const auto address = GetProcAddress(module, "qpx_reader_entry_v1");
    check(address != nullptr, "Cannot find qpx_reader_entry_v1");
    qpx_reader_entry_fn_v1 entry = nullptr;
    static_assert(sizeof(entry) == sizeof(address), "Win32 function pointer size");
    std::memcpy(&entry, &address, sizeof(entry));

    TextBuffer error, provider, name, version, contract;
    qpx_reader_api_v1 api{};
    api.struct_size = static_cast<std::uint32_t>(sizeof(api));
    expect_status(entry(QPX_READER_ABI_V1, &api, &error.text), QPX_READER_OK, error, "ABI entry");
    check(api.abi_version == QPX_READER_ABI_V1 && api.struct_size == sizeof(api) &&
          api.describe && api.open && api.destroy && api.metadata && api.level && api.channel_name &&
          api.read_rgba && api.read_raw, "Incomplete reader ABI table");

    qpx_reader_info_v1 description{};
    description.struct_size = static_cast<std::uint32_t>(sizeof(description));
    description.provider_id = provider.text;
    description.display_name = name.text;
    description.version = version.text;
    description.contract = contract.text;
    expect_status(api.describe(&description, &error.text), QPX_READER_OK, error, "describe");
    provider.text = description.provider_id;
    name.text = description.display_name;
    version.text = description.version;
    contract.text = description.contract;
    check(description.abi_version == QPX_READER_ABI_V1 &&
          description.capabilities == (QPX_READER_CAP_RGBA | QPX_READER_CAP_RAW) &&
          provider.view() == "org.qupathxx.imagej-tiff" && name.view() == "ImageJ TIFF hyperstack" &&
          version.view() == "1.1.0" && contract.view() == "imagej-classic-tiff-hyperstack/1",
          "Unexpected reader descriptor");
    return api;
}

Image open_image(const qpx_reader_api_v1& api, const fs::path& path,
                 qpx_reader_status_v1 expected = QPX_READER_OK, std::string_view reason = {},
                 std::uint64_t budget = open_budget, qpx_reader_cancel_v1 cancel = {}) {
    const auto utf8_path = path.u8string();
    qpx_reader_open_v1 request{};
    request.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.path = {utf8_path.data(), utf8_path.size()};
    request.work_bytes = budget;
    request.cancel = cancel;
    TextBuffer error;
    void* handle = nullptr;
    const auto status = api.open(&request, &handle, &error.text);
    Image image(handle, api.destroy);
    expect_status(status, expected, error, path.filename().u8string(), reason);
    check((image != nullptr) == (expected == QPX_READER_OK),
          path.filename().u8string() + " published an incorrect open handle");
    return image;
}

qpx_reader_metadata_v1 image_metadata(const qpx_reader_api_v1& api, void* image, std::uint32_t type) {
    TextBuffer error, vendor, order;
    qpx_reader_metadata_v1 metadata{};
    metadata.struct_size = static_cast<std::uint32_t>(sizeof(metadata));
    metadata.vendor = vendor.text;
    metadata.dimension_order = order.text;
    expect_status(api.metadata(image, &metadata, {}, &error.text), QPX_READER_OK, error, "metadata");
    vendor.text = metadata.vendor;
    order.text = metadata.dimension_order;
    check(metadata.width == std::int64_t(width) && metadata.height == std::int64_t(height) &&
          metadata.channels == channel_count &&
          metadata.z_planes == slice_count && metadata.timepoints == frame_count &&
          metadata.sample_type == type && metadata.has_raw == 1 && metadata.level_count == 1 &&
          metadata.series == 0 && metadata.series_count == 1 && vendor.view() == "ImageJ TIFF" &&
          order.view() == "CXYZT", "Unexpected packed image metadata");
    metadata.vendor = metadata.dimension_order = {};
    return metadata;
}

using Names = std::array<std::string_view, channel_count>;
constexpr Names default_names{"Channel 1", "Channel 2", "Channel 3"};

void check_names(const qpx_reader_api_v1& api, void* image, const Names& names) {
    for (std::uint32_t c = 0; c < channel_count; ++c) {
        TextBuffer name, error;
        expect_status(api.channel_name(image, c, &name.text, &error.text), QPX_READER_OK, error,
                      "channel_name");
        check(name.view() == names[c], "Unexpected channel name for channel " + std::to_string(c));
    }
}

struct Pixels {
    Bytes data, validity;
    qpx_reader_pixels_v1 output{};

    Pixels(const qpx_reader_region_v1& region, std::uint32_t type) {
        const bool raw = region.channels != 0;
        const auto bands = raw ? region.channels : 4u;
        const auto channel_stride = bytes_per_sample(type);
        const auto stride = std::uint64_t(bands) * channel_stride;
        const auto row_stride = std::uint64_t(region.width) * stride;
        const auto count = std::uint64_t(region.width) * std::uint64_t(region.height);
        data.assign(static_cast<std::size_t>(count * stride), 0xcd);
        if (raw)
            validity.assign(static_cast<std::size_t>(count), 0xcd);
        output = {static_cast<std::uint32_t>(sizeof(output)), type, region.width, region.height,
                  bands, 0, row_stride, stride, channel_stride, data.data(), data.size(), 0,
                  raw ? validity.data() : nullptr, validity.size(), 0};
    }

    void read(const qpx_reader_api_v1& api, void* image, const qpx_reader_region_v1& region,
              std::string_view label) {
        TextBuffer error;
        const auto status = region.channels ? api.read_raw(image, &region, &output, {}, &error.text)
                                            : api.read_rgba(image, &region, &output, &error.text);
        expect_status(status, QPX_READER_OK, error, label);
        check(output.written == data.size() && output.validity_written == validity.size(),
              "Reader returned incorrect sample or validity lengths");
    }
};

void check_pixels(const qpx_reader_api_v1& api, void* image, std::uint32_t type,
                  const std::string& label) {
    const auto sample_size = bytes_per_sample(type);
    const auto raw_error = label + " returned incorrect raw sample bits";
    for (std::uint32_t t = 0; t < frame_count; ++t) {
        for (std::uint32_t z = 0; z < slice_count; ++z) {
            qpx_reader_region_v1 region{static_cast<std::uint32_t>(sizeof(region)), 0, 0, 0,
                                        width, height, 0, channel_count, z, t};
            Pixels pixels(region, type);
            pixels.read(api, image, region, label);
            check(pixels.validity == Bytes(width * height, 1), "Unexpected in-bounds validity mask");
            for (std::uint32_t y = 0; y < height; ++y) {
                for (std::uint32_t x = 0; x < width; ++x) {
                    for (std::uint32_t c = 0; c < channel_count; ++c) {
                        const auto bits = sample_bits(type, {c, z, t}, y, x);
                        const auto offset = ((y * width + x) * channel_count + c) * sample_size;
                        check(std::memcmp(pixels.data.data() + offset, &bits, sample_size) == 0,
                              raw_error);
                    }
                }
            }
        }
    }

    qpx_reader_region_v1 region{static_cast<std::uint32_t>(sizeof(region)), 0, 0, 0,
                                width, height, 0, 0, 0, 0};
    Pixels rgba(region, QPX_READER_UINT8);
    rgba.read(api, image, region, label);
    constexpr std::array<std::uint8_t, width * height> float_gray{0, 0, 0, 0, 0, 64, 128, 255, 255};
    const auto rgba_error = label + " returned incorrect RGBA values";
    for (std::uint32_t i = 0; i < width * height; ++i) {
        const auto bits = sample_bits(type, {0, 0, 0}, i / width, i % width);
        const auto gray = type == QPX_READER_UINT8 ? bits :
                          type == QPX_READER_UINT16 ? (bits * 255 + 32767) / 65535 : float_gray[i];
        const auto alpha = type == QPX_READER_FLOAT32 && (i == 1 || i == 2) ? 0u : 255u;
        const auto* pixel = rgba.data.data() + 4u * i;
        check(pixel[0] == gray && pixel[1] == gray && pixel[2] == gray && pixel[3] == alpha,
              rgba_error);
    }
}

void test_orders(const qpx_reader_api_v1& api, const fs::path& root) {
    struct OrderCase { const char* name; const char* spelling; Axes slow_to_fast; };
    constexpr OrderCase orders[]{
        {"default", nullptr, {time_axis, z_axis, channel_axis}},
        {"czt", "czt", {time_axis, z_axis, channel_axis}},
        {"ctz", "ctz", {z_axis, time_axis, channel_axis}},
        {"zct", "zct", {time_axis, channel_axis, z_axis}},
        {"ztc", "ztc", {channel_axis, time_axis, z_axis}},
        {"tcz", "tcz", {z_axis, channel_axis, time_axis}},
        {"tzc", "tzc", {channel_axis, z_axis, time_axis}},
        {"xyctz", "XYCTZ", {z_axis, time_axis, channel_axis}},
        {"xyztc", "XYZTC", {channel_axis, time_axis, z_axis}},
        {"xytcz", "XYTCZ", {z_axis, channel_axis, time_axis}}};
    for (const auto& order : orders) {
        for (const bool big_endian : {false, true}) {
            for (const auto type : {QPX_READER_UINT8, QPX_READER_UINT16, QPX_READER_FLOAT32}) {
                Fixture fixture;
                fixture.order = order.spelling;
                fixture.slow_to_fast = order.slow_to_fast;
                fixture.big_endian = big_endian;
                fixture.sample_type = type;
                const auto label = std::string(order.name) + (big_endian ? "-be-" : "-le-") +
                                   std::to_string(bytes_per_sample(type));
                const auto image = open_image(api, write_fixture(root, label, fixture));
                image_metadata(api, image.get(), type);
                check_names(api, image.get(), default_names);
                check_pixels(api, image.get(), type, label);
            }
        }
    }
}

void test_channel_metadata(const qpx_reader_api_v1& api, const fs::path& root) {
    constexpr Names labeled{"DAPI", u8"\u03b1-SMA", u8"\U0001f52c marker"};
    for (const bool big_endian : {false, true}) {
        Fixture fixture;
        fixture.order = "xYtCz";
        fixture.slow_to_fast = {z_axis, channel_axis, time_axis};
        fixture.big_endian = !big_endian; // IJMetadata byte order is independent of TIFF.
        auto metadata = make_metadata(big_endian, {{info, {{0xff, 0, 1}}},
                                                    channel_labels(fixture, big_endian),
                                                    {rang, {{0, 0, 0, 0}, {0x55}}}});
        if (big_endian)
            metadata.data_type = 1;
        const auto image = open_image(api, write_fixture(root, big_endian ? "ijij" : "jiji",
                                                        fixture, &metadata));
        check_names(api, image.get(), labeled);
    }

    Fixture fixture;
    fixture.order = "ztc";
    fixture.slow_to_fast = {channel_axis, time_axis, z_axis};
    auto labels = channel_labels(fixture, false, true);
    labels.items.back().clear();
    const auto mixed = make_metadata(false, {labels});
    const auto image = open_image(api, write_fixture(root, "varying-labels", fixture, &mixed));
    check_names(api, image.get(), {"DAPI", "Channel 2", "Channel 3"});

    const auto no_items = make_metadata(false, {});
    const auto inline_image = open_image(api, write_fixture(root, "inline-metadata", fixture, &no_items));
    check_names(api, inline_image.get(), default_names);
    const auto zero_labels = make_metadata(true, {{labl, {}}});
    const auto zero_image = open_image(api, write_fixture(root, "empty-label-block", fixture, &zero_labels));
    check_names(api, zero_image.get(), default_names);
}

void check_calibration(const qpx_reader_api_v1& api, const fs::path& path, double pitch_x,
                       double pitch_y, double pitch_z, double frame_seconds) {
    const auto image = open_image(api, path);
    const auto metadata = image_metadata(api, image.get(), QPX_READER_UINT8);
    const auto flags = (pitch_x > 0 ? QPX_READER_CALIBRATION_X : 0u) |
                       (pitch_y > 0 ? QPX_READER_CALIBRATION_Y : 0u) |
                       (pitch_z > 0 ? QPX_READER_CALIBRATION_Z : 0u) |
                       (frame_seconds > 0 ? QPX_READER_CALIBRATION_TIME : 0u);
    const auto close = [](double actual, double expected) {
        return std::abs(actual - expected) <= 1e-12 * std::abs(expected);
    };
    check(metadata.calibration_flags == flags && close(metadata.pixel_width_um, pitch_x) &&
          close(metadata.pixel_height_um, pitch_y) && close(metadata.z_spacing_um, pitch_z) &&
          close(metadata.time_interval_seconds, frame_seconds),
          "Unexpected calibration for " + path.filename().u8string());
}

void test_calibration(const qpx_reader_api_v1& api, const fs::path& root) {
    struct Spatial { const char* unit; double microns; };
    constexpr Spatial spatial[]{
        {"m", 1000000}, {"nm", .001}, {"mm", 1000}, {"cm", 10000}, {"inch", 25400},
        {u8"\u00b5m", 1}, {u8"\u03bcm", 1}, {"\\u00B5m", 1}, {"micrometers", 1}, {"pixels", 0}};
    Fixture fixture;
    for (std::size_t i = 0; i < std::size(spatial); ++i) {
        const auto [unit, microns] = spatial[i];
        fixture.properties = std::string("unit=") + unit + "\nspacing=1.5\n";
        const auto path = write_fixture(root, "spatial-" + std::to_string(i), fixture);
        check_calibration(api, path, microns / 4, microns / 2, microns * 1.5, 0);
    }
    struct Time { const char* unit; const char* fps; double seconds; };
    constexpr Time times[]{
        {"us", "500000", .000002}, {u8"\u00b5s", "500000", .000002},
        {u8"\u03bcs", "500000", .000002}, {"\\u00b5s", "500000", .000002},
        {"ms", "500", .002}, {"seconds", "0.50004", 2},
        {"min", "0.008333333333333333", 120}, {"hr", "0.0001388888888888889", 7200}};
    for (std::size_t i = 0; i < std::size(times); ++i) {
        const auto [unit, fps, seconds] = times[i];
        fixture.properties = std::string("tunit=") + unit + "\nfinterval=2\nfps=" + fps + '\n';
        const auto path = write_fixture(root, "time-" + std::to_string(i), fixture);
        check_calibration(api, path, 0, 0, 0, seconds);
    }
    fixture.properties = "unit=m\nyunit=cm\nzunit=nm\nspacing=1.5\nfps=4\n";
    check_calibration(api, write_fixture(root, "axis-overrides-fps-only", fixture),
                      250000, 5000, .0015, .25);
}

std::int32_t QPX_READER_CALL cancel_now(void*) { return 1; }

void test_padded_and_bounded_reads(const qpx_reader_api_v1& api, const fs::path& root) {
    Fixture fixture;
    fixture.sample_type = QPX_READER_UINT16;
    const auto path = write_fixture(root, "padded", fixture);
    open_image(api, path, QPX_READER_CANCELLED, "cancelled", open_budget, {cancel_now, nullptr});
    const auto image = open_image(api, path);
    qpx_reader_region_v1 region{static_cast<std::uint32_t>(sizeof(region)), 0, -1, 1, 5, 3, 1, 2, 1, 3};
    Pixels pixels(region, fixture.sample_type);
    pixels.output.written = pixels.output.validity_written = 1;
    TextBuffer error;
    expect_status(api.read_raw(image.get(), &region, &pixels.output, {cancel_now, nullptr}, &error.text),
                  QPX_READER_CANCELLED, error, "cancelled raw read", "cancelled");
    check(!pixels.output.written && !pixels.output.validity_written, "Cancelled read published pixels");
    pixels.read(api, image.get(), region, "padded raw read");
    check(pixels.validity == Bytes{0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0},
          "Incorrect partial out-of-bounds validity mask");
    for (std::uint32_t y = 0; y < 3; ++y) {
        for (std::uint32_t x = 0; x < 5; ++x) {
            for (std::uint32_t c = 0; c < 2; ++c) {
                const auto pixel = y * 5 + x;
                const auto bits = pixels.validity[pixel] ? sample_bits(fixture.sample_type,
                                                                      {c + 1, 1, 3}, y + 1, x - 1) : 0u;
                check(std::memcmp(pixels.data.data() + (pixel * 2 + c) * 2, &bits, 2) == 0,
                      "Incorrect raw sample or nonzero out-of-bounds bytes");
            }
        }
    }

    const auto large_metadata = make_metadata(false, {{info, {Bytes(256u * 1024u, 0x45)}}});
    const auto metadata_path = write_fixture(root, "metadata-budget", fixture, &large_metadata);
    // Leave room for the encoded input and fixed overhead, with less than 256 KiB for metadata.
    const auto budget = fs::file_size(metadata_path) + 64u * 1024u + 8u * metadata_path.u8string().size();
    open_image(api, metadata_path, QPX_READER_INVALID_REQUEST, "IJMetadata exceeds work budget", budget);
    open_image(api, metadata_path);
}

void test_metadata_refusals(const qpx_reader_api_v1& api, const fs::path& root) {
    const Fixture fixture;
    const auto labels = channel_labels(fixture, false);
    const auto valid_metadata = make_metadata(false, {labels});
    const auto refuse = [&](const char* name, const Metadata& metadata, std::string_view reason) {
        open_image(api, write_fixture(root, name, fixture, &metadata), QPX_READER_IO_ERROR, reason);
    };
    auto bad = valid_metadata;
    bad.write_data = false;
    refuse("counts-without-metadata", bad, "Unmatched");
    bad = valid_metadata;
    bad.write_counts = false;
    refuse("metadata-without-counts", bad, "Unmatched");
    bad = valid_metadata;
    bad.data.front() = 'X';
    refuse("bad-magic", bad, "magic");
    bad = valid_metadata;
    --bad.counts.back();
    refuse("bad-byte-total", bad, "byte count sum");
    bad = valid_metadata;
    bad.counts.back() = UINT32_MAX;
    refuse("byte-count-overflow", bad, "byte count sum");
    bad = valid_metadata;
    ++bad.counts.front();
    refuse("bad-header-size", bad, "header length");
    bad = valid_metadata;
    write_word(bad.data, 8, UINT32_MAX, 4, false);
    refuse("item-count-overflow", bad, "item count sum");
    refuse("duplicate-labl", make_metadata(false, {labels, {labl, {}}}), "Duplicate");
    auto malformed = labels;
    malformed.items.pop_back();
    refuse("wrong-labl-count", make_metadata(false, {malformed}), "labl count");
    malformed = labels;
    malformed.items.front().push_back(0x41);
    refuse("odd-label-length", make_metadata(false, {malformed}), "UTF-16 label byte length");
    malformed.items.front() = utf16(std::u16string(513, u'x'), false);
    refuse("long-utf16-label", make_metadata(false, {malformed}), "UTF-16 label byte length");
    malformed.items.front() = utf16(std::u16string(129, u'\u03b1'), false);
    refuse("long-utf8-label", make_metadata(false, {malformed}), "UTF-8 label exceeds");
    struct InvalidLabel { const char* name; char16_t code; const char* reason; };
    constexpr InvalidLabel invalid[]{
        {"lone-high-surrogate", 0xd800, "surrogate"}, {"lone-low-surrogate", 0xdc00, "surrogate"},
        {"label-nul", 0, "Forbidden code point"}, {"label-control", 0x1f, "Forbidden code point"},
        {"label-del", 0x7f, "Forbidden code point"}, {"label-fffe", 0xfffe, "Forbidden code point"},
        {"label-ffff", 0xffff, "Forbidden code point"}};
    for (const auto& entry : invalid) {
        malformed.items.front() = utf16(std::u16string{u'A', entry.code}, false);
        refuse(entry.name, make_metadata(false, {malformed}), entry.reason);
    }
}

void test_description_and_strip_refusals(const qpx_reader_api_v1& api, const fs::path& root) {
    Fixture fixture;
    const auto refuse = [&](const char* name, qpx_reader_status_v1 status, std::string_view reason) {
        open_image(api, write_fixture(root, name, fixture), status, reason);
    };
    fixture.order = "xyccz";
    refuse("invalid-order", QPX_READER_IO_ERROR, "dimension order");
    fixture.order = nullptr;
    fixture.properties = "finterval=2\nfps=0.50006\n";
    refuse("conflicting-time", QPX_READER_IO_ERROR, "Conflicting");
    fixture.properties = "unit=furlongs\n";
    refuse("unknown-spatial-unit", QPX_READER_UNSUPPORTED, "spatial unit");
    fixture.properties = "tunit=fortnights\nfinterval=1\n";
    refuse("unknown-time-unit", QPX_READER_UNSUPPORTED, "time unit");
    fixture.properties = "xorigin=1\n";
    refuse("nonzero-origin", QPX_READER_IO_ERROR, "zero spatial origin");
    fixture.properties = "inverty=true\n";
    refuse("inverted-y", QPX_READER_IO_ERROR, "non-inverted");
    fixture.properties.clear();
    ++fixture.images;
    refuse("mismatched-image-count", QPX_READER_IO_ERROR, "declared image count");
    fixture.images = plane_count;
    fixture.overlap_strips = true;
    refuse("overlapping-strips", QPX_READER_IO_ERROR, "overlap");
}

fs::path create_fixture_directory() {
    const auto parent = fs::absolute(fs::temp_directory_path());
    const auto prefix = "qpx-imagej-tiff-tests-" + std::to_string(GetCurrentProcessId()) + '-';
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        auto path = parent / (prefix + std::to_string(attempt));
        if (fs::create_directory(path))
            return path;
    }
    throw std::runtime_error("Unable to create a unique fixture directory");
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    fs::path root;
    try {
        check(argc == 2, "Expected the path to qpx_imagej_tiff_plugin.dll");
        const auto dll = fs::absolute(fs::path(argv[1]));
        const Module module(LoadLibraryW(dll.c_str()));
        check(module != nullptr, "LoadLibraryW failed with error " + std::to_string(GetLastError()));
        const auto api = load_api(module.get());
        root = create_fixture_directory();
        test_orders(api, root);
        test_channel_metadata(api, root);
        test_calibration(api, root);
        test_padded_and_bounded_reads(api, root);
        test_metadata_refusals(api, root);
        test_description_and_strip_refusals(api, root);
        check(fs::remove_all(root) != 0, "Unable to remove fixture directory");
        std::cout << "ImageJ TIFF plugin tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        if (!root.empty())
            std::cerr << "Fixtures kept in " << root.u8string() << '\n';
        return 1;
    }
}
