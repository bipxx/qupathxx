// SPDX-License-Identifier: AGPL-3.0-only
#include "qupathxx/fluorescence_display.hpp"
#include "qupathxx/core.hpp"
#include "qupathxx/dark_flat_workflow.hpp"
#include "qupathxx/linear_unmixing_workflow.hpp"
#include "qupathxx/workflow.hpp"
#include "reader_plugin.hpp"
#include "sha256.hpp"
#include "tiff_metadata_export.hpp"
#include "utf8_text.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace qpx {
namespace {
using Value = ImageDataValue;
constexpr auto display_property = "qupathxx.fluorescence-display-profile/1";
constexpr auto original_domain = "original-channel-samples";
constexpr auto corrected_domain = "qpx.dark-flat-corrected-samples/1";
constexpr auto unmixed_domain = "qpx.linear-unmixed-samples/1";
constexpr std::size_t max_channels = 256;
constexpr std::size_t max_metadata_text = 4096; // ImageDataProperties string limit.
constexpr std::size_t max_icc_bytes = 16u * 1024 * 1024;

bool is_digest(std::string_view value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool is_signature(std::string_view value) {
    return value.size() == 4 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return c >= 0x20 && c <= 0x7e;
    });
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool is_version(std::string_view value) {
    if (value.size() < 5 || value.size() > 7 || value.front() == '0') return false;
    const auto major_end = value.size() - 4;
    if (value[major_end] != '.' || !is_digit(value[major_end + 1]) ||
        value[major_end + 2] != '.' || !is_digit(value.back())) return false;
    unsigned int major = 0;
    const auto* end = value.data() + major_end;
    const auto parsed = std::from_chars(value.data(), end, major);
    return parsed.ec == std::errc{} && parsed.ptr == end && major > 0 && major <= 255;
}

void hash_text(Sha256& hash, std::string_view text) {
    hash.integer(text.size());
    hash.update(text.data(), text.size());
}

std::uint64_t double_bits(double value) {
    static_assert(sizeof(double) == sizeof(std::uint64_t) && std::numeric_limits<double>::is_iec559,
        "Display profile identity requires IEEE-754 binary64");
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool same_optional_real(const std::optional<double>& a, const std::optional<double>& b) {
    return a.has_value() == b.has_value() && (!a || double_bits(*a) == double_bits(*b));
}

void hash_optional_real(Sha256& hash, const std::optional<double>& value) {
    hash.integer(value.has_value());
    if (value) hash.integer(double_bits(*value));
}

template<class T> const T& typed(const Value& value) {
    const auto* result = std::get_if<T>(&value.value);
    if (!result) throw std::invalid_argument("Incorrect display metadata field type");
    return *result;
}

const Value::Map& object(const Value& value, std::size_t fields) {
    const auto& map = typed<Value::Map>(value);
    if (map.size() != fields) throw std::invalid_argument("Unexpected display metadata field count");
    return map;
}

const Value& field(const Value::Map& map, const char* key) {
    const auto it = map.find(key);
    if (it == map.end()) throw std::invalid_argument(std::string("Missing display metadata field: ") + key);
    return it->second;
}

template<class T> const T& field(const Value::Map& map, const char* key) {
    return typed<T>(field(map, key));
}

std::uint32_t uint32_field(const Value::Map& map, const char* key) {
    const auto n = field<std::int64_t>(map, key);
    if (n < 0 || n > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
        throw std::invalid_argument(std::string("Display metadata integer out of range: ") + key);
    return static_cast<std::uint32_t>(n);
}

Value optional_real_value(const std::optional<double>& value) { return value ? Value{*value} : Value{}; }

std::optional<double> optional_real(const Value& value) {
    if (std::holds_alternative<std::monostate>(value.value)) return std::nullopt;
    return typed<double>(value);
}

std::uint32_t be32(const std::uint8_t* bytes) {
    return (std::uint32_t(bytes[0]) << 24) | (std::uint32_t(bytes[1]) << 16) |
        (std::uint32_t(bytes[2]) << 8) | std::uint32_t(bytes[3]);
}

std::uint32_t be16(const std::uint8_t* bytes) {
    return (std::uint32_t(bytes[0]) << 8) | std::uint32_t(bytes[1]);
}

std::string_view signature(const std::uint8_t* bytes) {
    return {reinterpret_cast<const char*>(bytes), 4};
}

void append_utf8(std::string& text, std::uint32_t code) {
    if (code <= 0x7f) {
        text += static_cast<char>(code);
    } else {
        if (code <= 0x7ff) {
            text += static_cast<char>(0xc0 | (code >> 6));
        } else if (code <= 0xffff) {
            text += static_cast<char>(0xe0 | (code >> 12));
            text += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        } else {
            text += static_cast<char>(0xf0 | (code >> 18));
            text += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
            text += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        }
        text += static_cast<char>(0x80 | (code & 0x3f));
    }
}

std::string utf16be_description(const std::uint8_t* bytes, std::size_t length) {
    std::string text;
    for (std::size_t i = 0; i < length; i += 2) {
        auto code = be16(bytes + i);
        if (code >= 0xd800 && code <= 0xdbff) {
            i += 2;
            if (i == length) throw std::invalid_argument("Truncated ICC UTF-16 surrogate pair");
            const auto low = be16(bytes + i);
            if (low < 0xdc00 || low > 0xdfff) throw std::invalid_argument("Invalid ICC UTF-16 surrogate pair");
            code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
        } else if (code >= 0xdc00 && code <= 0xdfff) {
            throw std::invalid_argument("Unpaired ICC UTF-16 low surrogate");
        }
        append_utf8(text, code);
        if (text.size() > max_metadata_text) throw std::invalid_argument("ICC description is too long");
    }
    return text;
}

std::string icc_description(const std::uint8_t* tag, std::size_t size) {
    if (signature(tag) == "desc") {
        if (size < 12) throw std::invalid_argument("Truncated ICC desc tag");
        std::size_t count = be32(tag + 8);
        if (count > size - 12) throw std::invalid_argument("Invalid ICC ASCII description length");
        const auto* ascii = tag + 12;
        if (count && ascii[count - 1] == 0) --count;
        if (count > max_metadata_text || std::any_of(ascii, ascii + count, [](std::uint8_t c) { return c >= 128; }))
            throw std::invalid_argument("Invalid ICC ASCII description");
        return {reinterpret_cast<const char*>(ascii), count};
    }
    if (signature(tag) != "mluc" || size < 16) throw std::invalid_argument("Invalid ICC description tag type or size");

    const std::size_t count = be32(tag + 8);
    const std::size_t stride = be32(tag + 12);
    if (stride < 12 || count > (size - 16) / stride) throw std::invalid_argument("Invalid ICC mluc record table");
    const auto strings_begin = 16 + count * stride;
    std::string text;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* record = tag + 16 + i * stride;
        const std::size_t length = be32(record + 4), offset = be32(record + 8);
        if (length % 2 || offset < strings_begin || offset > size || length > size - offset)
            throw std::invalid_argument("ICC mluc string is outside the tag");
        // Without a user locale, the first record is the deterministic fallback.
        if (i == 0) text = utf16be_description(tag + offset, length);
    }
    return text;
}

std::string read_icc_tags(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() == 128) return {};
    if (bytes.size() < 132) throw std::invalid_argument("Truncated ICC tag count");
    const std::size_t count = be32(bytes.data() + 128);
    if (count > (bytes.size() - 132) / 12) throw std::invalid_argument("ICC tag table exceeds the profile size");
    const auto table_end = 132 + count * 12;
    const std::uint8_t* description = nullptr;
    std::size_t description_size = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* entry = bytes.data() + 132 + i * 12;
        const auto tag = signature(entry);
        const std::size_t offset = be32(entry + 4), size = be32(entry + 8);
        if (!is_signature(tag) || offset % 4 || offset < table_end || offset > bytes.size() ||
            size < 8 || size > bytes.size() - offset)
            throw std::invalid_argument("Invalid ICC tag signature or range");
        if (tag == "desc") {
            if (description) throw std::invalid_argument("Duplicate ICC description tag");
            description = bytes.data() + offset;
            description_size = size;
        }
    }
    return description ? icc_description(description, description_size) : std::string{};
}

void require_channel_bounds(const FluorescenceDisplayProfile& profile, std::size_t channels) {
    for (const auto& channel : profile.channels) {
        if (channel.channel_index >= channels)
            throw std::invalid_argument("Display channel index exceeds the sample domain");
    }
}

void require_document_channels(const Document& doc, const FluorescenceDisplayProfile& profile,
    const std::atomic<bool>* cancelled) {
    const auto server = doc.server();
    const auto raw = server ? server->raw_metadata(cancelled) : nullptr;
    if (profile.value_domain == original_domain) {
        if (raw) require_channel_bounds(profile, raw->channels);
        return;
    }
    try {
        if (profile.value_domain == corrected_domain) {
            const auto recipe = load_dark_flat_recipe(doc, profile.source_record);
            const auto count = recipe.options.scales.size();
            if (raw && count != raw->channels)
                throw std::invalid_argument("Retained dark/flat recipe channel count differs from the image");
            require_channel_bounds(profile, count);
        } else {
            const auto recipe = load_linear_unmix_recipe(doc, profile.source_record);
            if (raw) {
                for (const auto& input : recipe.matrix.inputs) {
                    if (input.channel >= raw->channels)
                        throw std::invalid_argument("Retained unmixing input channel exceeds the image channel count");
                }
            }
            require_channel_bounds(profile, recipe.matrix.output_names().size());
        }
    } catch (const std::out_of_range&) {
        throw std::invalid_argument("Display profile references a missing retained recipe");
    }
}

template<class T> std::array<double, 2> integer_range() {
    return {static_cast<double>(std::numeric_limits<T>::lowest()),
        static_cast<double>(std::numeric_limits<T>::max())};
}

std::array<double, 2> default_range(SampleType type) {
    switch (type) {
        case SampleType::UInt8: return integer_range<std::uint8_t>();
        case SampleType::UInt16: return integer_range<std::uint16_t>();
        case SampleType::UInt32: return integer_range<std::uint32_t>();
        case SampleType::UInt64: return integer_range<std::uint64_t>();
        case SampleType::Int8: return integer_range<std::int8_t>();
        case SampleType::Int16: return integer_range<std::int16_t>();
        case SampleType::Int32: return integer_range<std::int32_t>();
        case SampleType::Int64: return integer_range<std::int64_t>();
        case SampleType::Float32:
        case SampleType::Float64: return {0.0, 1.0};
    }
    throw std::invalid_argument("Invalid display sample type");
}

ChannelDisplayLut default_channel(std::uint32_t index, std::string name, const std::array<double, 2>& range) {
    constexpr std::array<std::uint32_t, 8> palette{
        0xff0000, 0x00ff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffff00, 0xff8000, 0x8080ff};
    ChannelDisplayLut result;
    result.channel_index = index;
    result.channel_name = std::move(name);
    result.display_min = range[0];
    result.display_max = range[1];
    result.color_rgb = palette[index % palette.size()];
    return result;
}

struct RenderChannel {
    const ChannelDisplayLut& lut;
    double scale, range, exponent;
    bool logarithmic;
    std::array<double, 3> color;

    double intensity(double sample) const {
        if (sample <= lut.display_min) return 0;
        if (sample >= lut.display_max) return lut.opacity;
        auto value = std::clamp((sample * scale - lut.display_min * scale) / range, 0.0, 1.0);
        if (logarithmic) value = std::log1p(value) / std::log(2.0);
        if (exponent != 1.0) value = std::pow(value, exponent);
        return value * lut.opacity;
    }
};
}

void IccProfileDescriptor::validate() const {
    if (!is_digest(profile_sha256) || byte_size < 128 || byte_size > max_icc_bytes || !is_version(version) ||
        !is_signature(profile_class) || !is_signature(color_space) || (pcs != "XYZ " && pcs != "Lab ") ||
        rendering_intent > 3 || source_layout.empty())
        throw std::invalid_argument("Invalid ICC profile descriptor");
    detail::bounded_utf8(description, max_metadata_text);
    detail::bounded_utf8(source_layout, 256);
}

std::string IccProfileDescriptor::sha256() const {
    validate();
    Sha256 hash;
    hash_text(hash, "qpx.icc-profile-descriptor/1");
    hash_text(hash, profile_sha256);
    hash.integer(byte_size);
    hash_text(hash, version);
    hash_text(hash, profile_class);
    hash_text(hash, color_space);
    hash_text(hash, pcs);
    hash.integer(rendering_intent);
    hash_text(hash, description);
    hash_text(hash, source_layout);
    return hash.finish();
}

ImageDataValue IccProfileDescriptor::to_value() const {
    validate();
    return Value{Value::Map{
        {"profile_sha256", Value{profile_sha256}}, {"byte_size", Value{static_cast<std::int64_t>(byte_size)}},
        {"version", Value{version}}, {"profile_class", Value{profile_class}}, {"color_space", Value{color_space}},
        {"pcs", Value{pcs}}, {"rendering_intent", Value{std::int64_t(rendering_intent)}},
        {"description", Value{description}}, {"source_layout", Value{source_layout}}}};
}

IccProfileDescriptor IccProfileDescriptor::from_value(const ImageDataValue& value) {
    const auto& map = object(value, 9);
    IccProfileDescriptor result;
    result.profile_sha256 = field<std::string>(map, "profile_sha256");
    result.byte_size = uint32_field(map, "byte_size");
    result.version = field<std::string>(map, "version");
    result.profile_class = field<std::string>(map, "profile_class");
    result.color_space = field<std::string>(map, "color_space");
    result.pcs = field<std::string>(map, "pcs");
    result.rendering_intent = uint32_field(map, "rendering_intent");
    result.description = field<std::string>(map, "description");
    result.source_layout = field<std::string>(map, "source_layout");
    result.validate();
    return result;
}

bool IccProfileDescriptor::operator==(const IccProfileDescriptor& other) const {
    return std::tie(profile_sha256, byte_size, version, profile_class, color_space, pcs, rendering_intent,
        description, source_layout) == std::tie(other.profile_sha256, other.byte_size, other.version,
        other.profile_class, other.color_space, other.pcs, other.rendering_intent, other.description, other.source_layout);
}

IccProfileDescriptor inspect_icc_profile(const std::vector<std::uint8_t>& bytes, std::string source_layout) {
    if (bytes.size() < 128 || bytes.size() > max_icc_bytes || be32(bytes.data()) != bytes.size() ||
        signature(bytes.data() + 36) != "acsp")
        throw std::invalid_argument("Invalid ICC profile size or header signature");
    IccProfileDescriptor profile;
    profile.byte_size = bytes.size();
    profile.version = std::to_string(bytes[8]) + '.' + std::to_string(bytes[9] >> 4) + '.' + std::to_string(bytes[9] & 0xf);
    profile.profile_class = signature(bytes.data() + 12);
    profile.color_space = signature(bytes.data() + 16);
    profile.pcs = signature(bytes.data() + 20);
    profile.rendering_intent = be32(bytes.data() + 64);
    profile.description = read_icc_tags(bytes);
    profile.source_layout = std::move(source_layout);
    Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    profile.profile_sha256 = hash.finish();
    profile.validate();
    return profile;
}

void ChannelDisplayLut::validate() const {
    detail::bounded_utf8(channel_name, max_metadata_text);
    if (!std::isfinite(display_min) || !std::isfinite(display_max) || display_min >= display_max)
        throw std::invalid_argument("Invalid display window");
    if (!std::isfinite(gamma) || gamma < 0.05 || gamma > 20.0 || color_rgb > 0xffffffu ||
        !std::isfinite(opacity) || opacity < 0 || opacity > 1)
        throw std::invalid_argument("Invalid display gamma, RGB color or opacity");
    if (lut_name != "linear" && lut_name != "log1p" && lut_name != "gamma" &&
        lut_name != "grayscale" && lut_name != "pseudocolor")
        throw std::invalid_argument("Unknown channel display LUT");
    for (const auto& wavelength : {excitation_nm, emission_nm}) {
        if (wavelength && (!std::isfinite(*wavelength) || *wavelength <= 0))
            throw std::invalid_argument("Display wavelength must be positive and finite");
    }
}

ImageDataValue ChannelDisplayLut::to_value() const {
    validate();
    return Value{Value::Map{
        {"channel_index", Value{std::int64_t(channel_index)}}, {"channel_name", Value{channel_name}},
        {"visible", Value{visible}}, {"display_min", Value{display_min}}, {"display_max", Value{display_max}},
        {"gamma", Value{gamma}}, {"color_rgb", Value{std::int64_t(color_rgb)}}, {"lut_name", Value{lut_name}},
        {"opacity", Value{opacity}}, {"excitation_nm", optional_real_value(excitation_nm)},
        {"emission_nm", optional_real_value(emission_nm)}}};
}

ChannelDisplayLut ChannelDisplayLut::from_value(const ImageDataValue& value) {
    const auto& map = object(value, 11);
    ChannelDisplayLut result;
    result.channel_index = uint32_field(map, "channel_index");
    result.channel_name = field<std::string>(map, "channel_name");
    result.visible = field<bool>(map, "visible");
    result.display_min = field<double>(map, "display_min");
    result.display_max = field<double>(map, "display_max");
    result.gamma = field<double>(map, "gamma");
    result.color_rgb = uint32_field(map, "color_rgb");
    result.lut_name = field<std::string>(map, "lut_name");
    result.opacity = field<double>(map, "opacity");
    result.excitation_nm = optional_real(field(map, "excitation_nm"));
    result.emission_nm = optional_real(field(map, "emission_nm"));
    result.validate();
    return result;
}

bool ChannelDisplayLut::operator==(const ChannelDisplayLut& other) const {
    return channel_index == other.channel_index && channel_name == other.channel_name && visible == other.visible &&
        double_bits(display_min) == double_bits(other.display_min) && double_bits(display_max) == double_bits(other.display_max) &&
        double_bits(gamma) == double_bits(other.gamma) && color_rgb == other.color_rgb && lut_name == other.lut_name &&
        double_bits(opacity) == double_bits(other.opacity) && same_optional_real(excitation_nm, other.excitation_nm) &&
        same_optional_real(emission_nm, other.emission_nm);
}

void FluorescenceDisplayProfile::validate() const {
    detail::bounded_utf8(name, max_metadata_text);
    if (value_domain == original_domain) {
        if (!source_record.empty()) throw std::invalid_argument("Original display domain cannot reference a derived recipe");
    } else if ((value_domain != corrected_domain && value_domain != unmixed_domain) || !is_digest(source_record)) {
        throw std::invalid_argument("Invalid derived display domain or recipe identity");
    }
    if (icc_profile) icc_profile->validate();
    if (working_color_space != "sRGB" && working_color_space != "linear-sRGB" && working_color_space != "display-p3" &&
        working_color_space != "icc-source" && working_color_space != "unmanaged")
        throw std::invalid_argument("Unknown display working color space");
    if (channels.empty() || channels.size() > max_channels)
        throw std::invalid_argument("Display profile requires 1 to 256 channels");
    std::set<std::uint32_t> indices;
    for (const auto& channel : channels) {
        channel.validate();
        if (!indices.insert(channel.channel_index).second) throw std::invalid_argument("Duplicate display channel index");
    }
}

std::string FluorescenceDisplayProfile::sha256() const {
    validate();
    Sha256 hash;
    hash_text(hash, schema);
    hash_text(hash, name);
    hash_text(hash, value_domain);
    hash_text(hash, source_record);
    hash.integer(icc_profile.has_value());
    if (icc_profile) hash_text(hash, icc_profile->sha256());
    hash_text(hash, working_color_space);
    hash.integer(composite_mode);
    hash.integer(channels.size());
    for (const auto& channel : channels) {
        hash.integer(channel.channel_index);
        hash_text(hash, channel.channel_name);
        hash.integer(channel.visible);
        hash.integer(double_bits(channel.display_min));
        hash.integer(double_bits(channel.display_max));
        hash.integer(double_bits(channel.gamma));
        hash.integer(channel.color_rgb);
        hash_text(hash, channel.lut_name);
        hash.integer(double_bits(channel.opacity));
        hash_optional_real(hash, channel.excitation_nm);
        hash_optional_real(hash, channel.emission_nm);
    }
    return hash.finish();
}

ImageDataValue FluorescenceDisplayProfile::to_value() const {
    const auto digest = sha256();
    Value::List channel_values;
    channel_values.reserve(channels.size());
    for (const auto& channel : channels) channel_values.push_back(channel.to_value());
    return Value{Value::Map{
        {"schema", Value{std::string(schema)}}, {"profile_sha256", Value{digest}}, {"name", Value{name}},
        {"value_domain", Value{value_domain}}, {"source_record", Value{source_record}},
        {"icc_profile", icc_profile ? icc_profile->to_value() : Value{}},
        {"working_color_space", Value{working_color_space}}, {"composite_mode", Value{composite_mode}},
        {"channels", Value{std::move(channel_values)}}}};
}

FluorescenceDisplayProfile FluorescenceDisplayProfile::from_value(const ImageDataValue& value) {
    const auto& map = object(value, 9);
    if (field<std::string>(map, "schema") != schema) throw std::invalid_argument("Unknown display profile schema");
    FluorescenceDisplayProfile result;
    result.name = field<std::string>(map, "name");
    result.value_domain = field<std::string>(map, "value_domain");
    result.source_record = field<std::string>(map, "source_record");
    const auto& icc = field(map, "icc_profile");
    if (!std::holds_alternative<std::monostate>(icc.value)) result.icc_profile = IccProfileDescriptor::from_value(icc);
    result.working_color_space = field<std::string>(map, "working_color_space");
    result.composite_mode = field<bool>(map, "composite_mode");
    const auto& channel_values = field<Value::List>(map, "channels");
    if (channel_values.empty() || channel_values.size() > max_channels) throw std::invalid_argument("Invalid stored display channel count");
    result.channels.reserve(channel_values.size());
    for (const auto& channel : channel_values) result.channels.push_back(ChannelDisplayLut::from_value(channel));
    if (field<std::string>(map, "profile_sha256") != result.sha256())
        throw std::invalid_argument("Stored display profile digest differs");
    return result;
}

bool FluorescenceDisplayProfile::operator==(const FluorescenceDisplayProfile& other) const {
    return name == other.name && value_domain == other.value_domain && source_record == other.source_record &&
        icc_profile == other.icc_profile && working_color_space == other.working_color_space &&
        composite_mode == other.composite_mode && channels == other.channels;
}

std::string set_fluorescence_display_profile(Document& doc, const FluorescenceDisplayProfile& profile,
    const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    auto value = profile.to_value();
    const auto digest = field<std::string>(typed<Value::Map>(value), "profile_sha256");
    require_document_channels(doc, profile, cancelled);
    const auto properties = doc.image_data_properties();
    auto values = properties ? properties->values() : Value::Map{};
    values[display_property] = std::move(value);
    auto prepared = std::make_shared<const ImageDataProperties>(std::move(values));
    workflow_checkpoint(cancelled);
    doc.set_image_data_properties(std::move(prepared));
    return digest;
}

std::optional<FluorescenceDisplayProfile> fluorescence_display_profile(const Document& doc) {
    const auto properties = doc.image_data_properties();
    if (!properties) return std::nullopt;
    const auto it = properties->values().find(display_property);
    if (it == properties->values().end()) return std::nullopt;
    return FluorescenceDisplayProfile::from_value(it->second);
}

void clear_fluorescence_display_profile(Document& doc) {
    const auto properties = doc.image_data_properties();
    if (!properties || !properties->values().count(display_property)) return;
    auto values = properties->values();
    values.erase(display_property);
    doc.set_image_data_properties(std::make_shared<const ImageDataProperties>(std::move(values)));
}

FluorescenceDisplayProfile capture_fluorescence_display_profile(const Document& doc, const RawRegionRequest& probe,
    const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto server = doc.server();
    const auto raw = server ? server->raw_metadata(cancelled) : nullptr;
    if (!raw || !raw->channels || raw->channels > max_channels)
        throw std::invalid_argument("Display profile capture requires 1 to 256 raw source channels");

    FluorescenceDisplayProfile profile;
    profile.name = "Source display";
    const auto range = default_range(raw->sample_type);
    profile.channels.reserve(raw->channels);
    for (std::uint32_t i = 0; i < raw->channels; ++i) {
        const auto name = i < raw->channel_names.size() && !raw->channel_names[i].empty() ?
            raw->channel_names[i] : "C" + std::to_string(i);
        profile.channels.push_back(default_channel(i, name, range));
    }
    if (raw->channels == 1) profile.channels.front().color_rgb = 0xffffffu;

    auto probe_region = probe;
    // TIFF exposes ICC for a complete RGB or straight RGBA channel group.
    probe_region.first_channel = 0;
    probe_region.channels = raw->channels;
    detail::RawIccProfile icc;
#ifdef QUPATHXX_HAS_READER_PLUGINS
    icc = detail::capture_native_reader_plugin_icc_profile(*server, cancelled);
#endif
    if (icc.bytes.empty()) icc = detail::tiff_icc_profile(*server, probe_region, cancelled);
    if (!icc.bytes.empty()) {
        const auto* layout = icc.layout == QPX_READER_ICC_RGB ? "rgb" :
            icc.layout == QPX_READER_ICC_STRAIGHT_RGBA ? "straight-rgba" : "custom";
        profile.icc_profile = inspect_icc_profile(icc.bytes, layout);
        profile.working_color_space = "icc-source";
    }
    profile.validate();
    workflow_checkpoint(cancelled);
    return profile;
}

std::optional<std::string> propagate_fluorescence_display_profile(const Document& source, Document& target,
    const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    if (const auto profile = fluorescence_display_profile(source))
        return set_fluorescence_display_profile(target, *profile, cancelled);
    return std::nullopt;
}

FluorescenceDisplayProfile propagate_to_derived_display_profile(const FluorescenceDisplayProfile& base,
    const DarkFlatRecipe& recipe) {
    base.validate();
    require_channel_bounds(base, recipe.options.scales.size());
    auto derived = base;
    derived.value_domain = corrected_domain;
    derived.source_record = recipe.sha256();
    return derived;
}

FluorescenceDisplayProfile propagate_to_derived_display_profile(const FluorescenceDisplayProfile& base,
    const LinearUnmixRecipe& recipe) {
    base.validate();
    auto derived = base;
    derived.value_domain = unmixed_domain;
    derived.source_record = recipe.sha256();
    const auto names = recipe.matrix.output_names();
    const auto components = recipe.matrix.components.size();
    derived.channels.clear();
    derived.channels.reserve(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto index = static_cast<std::uint32_t>(i);
        // Components take styles in input-row order. Residuals retain their measured channel's style.
        const auto measured_index = recipe.matrix.inputs[i < components ? i : i - components].channel;
        const auto match = std::find_if(base.channels.begin(), base.channels.end(), [measured_index](const auto& channel) {
            return channel.channel_index == measured_index;
        });
        auto channel = match == base.channels.end() ? default_channel(index, names[i], {0.0, 1.0}) : *match;
        channel.channel_index = index;
        channel.channel_name = names[i];
        if (i < components) {
            channel.excitation_nm.reset();
            channel.emission_nm.reset();
        }
        derived.channels.push_back(std::move(channel));
    }
    derived.validate();
    return derived;
}

TiffView project_to_tiff_view(const FluorescenceDisplayProfile& profile, TiffView view) {
    profile.validate();
    view.channels.fill(-1);
    view.lower.fill(std::numeric_limits<double>::quiet_NaN());
    view.upper.fill(std::numeric_limits<double>::quiet_NaN());
    std::size_t slot = 0;
    for (const auto& channel : profile.channels) {
        if (!channel.visible) continue;
        if (channel.channel_index >= 65536u)
            throw std::invalid_argument("Display channel index exceeds the TIFF view range");
        view.channels[slot] = static_cast<std::int32_t>(channel.channel_index);
        view.lower[slot] = channel.display_min;
        view.upper[slot] = channel.display_max;
        if (++slot == view.channels.size()) break;
    }
    return view;
}

FluorescenceDisplayView render_fluorescence_display_view(const RawPixelBuffer& raw,
    const FluorescenceDisplayProfile& profile, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto digest = profile.sha256();
    require_channel_bounds(profile, raw.channels());
    const auto pixels = static_cast<std::size_t>(raw.width()) * static_cast<std::size_t>(raw.height());
    const auto& valid = raw.valid();
    if (valid.size() != pixels) throw std::invalid_argument("Raw display buffer has an incorrect validity size");
    const auto stride = raw.channels();
    const auto samples = std::visit([](const auto& values) { return values.size(); }, raw.storage());
    if (samples != pixels * stride) throw std::invalid_argument("Raw display buffer has an incorrect sample count");

    std::vector<RenderChannel> active;
    active.reserve(profile.channels.size());
    for (const auto& channel : profile.channels) {
        if (!channel.visible) continue;
        const auto tint = channel.lut_name != "grayscale" && (profile.composite_mode || channel.lut_name == "pseudocolor");
        const auto rgb = tint ? channel.color_rgb : 0xffffffu;
        const auto wide = channel.display_min < 0 && channel.display_max > std::numeric_limits<double>::max() + channel.display_min;
        const auto scale = wide ? 0.5 : 1.0;
        active.push_back({channel, scale, channel.display_max * scale - channel.display_min * scale,
            1.0 / channel.gamma, channel.lut_name == "log1p",
            {double((rgb >> 16) & 0xffu), double((rgb >> 8) & 0xffu), double(rgb & 0xffu)}});
        if (!profile.composite_mode) break;
    }

    FluorescenceDisplayView view{raw.width(), raw.height(), digest, profile.value_domain, profile.working_color_space,
        profile.icc_profile, std::vector<std::uint8_t>(pixels * 4)};
    std::visit([&](const auto& values) {
        for (std::size_t i = 0; i < pixels; ++i) {
            if (i % 4096 == 0) workflow_checkpoint(cancelled);
            if (!valid[i]) continue;
            std::array<double, 3> rgb{};
            for (const auto& channel : active) {
                const auto sample = static_cast<double>(values[i * stride + channel.lut.channel_index]);
                if (!std::isfinite(sample)) {
                    rgb = {255, 0, 255};
                    break;
                }
                const auto intensity = channel.intensity(sample);
                for (std::size_t c = 0; c < rgb.size(); ++c) rgb[c] += intensity * channel.color[c];
            }
            for (std::size_t c = 0; c < rgb.size(); ++c)
                view.rgba[i * 4 + c] = static_cast<std::uint8_t>(std::lround(std::min(rgb[c], 255.0)));
            view.rgba[i * 4 + 3] = 255;
        }
    }, raw.storage());
    workflow_checkpoint(cancelled);
    return view;
}
}
