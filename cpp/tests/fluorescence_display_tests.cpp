// SPDX-License-Identifier: AGPL-3.0-only
#include "qupathxx/fluorescence_cell_workflow.hpp"
#include "qupathxx/fluorescence_display.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/raw_analysis.hpp"
#include "qupathxx/workflow.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
namespace fs = std::filesystem;
using namespace qpx;
using Value = ImageDataValue;
using Bytes = std::vector<std::uint8_t>;
constexpr auto property = "qupathxx.fluorescence-display-profile/1";
constexpr auto v2_sha = "8168bc1d891cbb70efa8c92e69f4d4a7b651d556200dca1df3fff9c162fe098f";
constexpr auto v4_sha = "bb7f81fa9e4dbb88cec9bde1b058e7cd77866fcb05fefa197a5a055f3ce20c6a";

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class E = std::invalid_argument, class F> void rejects(F&& call) {
    try { call(); }
    catch (const E&) { return; }
    throw std::runtime_error("Expected display metadata refusal");
}

void put_be(Bytes& bytes, std::size_t at, std::uint32_t value, unsigned size = 4) {
    for (unsigned i = 0; i < size; ++i)
        bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * (size - 1 - i)));
}

void put_text(Bytes& bytes, std::size_t at, std::string_view text) {
    std::memcpy(bytes.data() + at, text.data(), text.size());
}

Bytes icc_fixture(bool unicode) {
    // Header, one description tag and its alignment padding.
    const std::uint32_t tag_size = unicode ? 58u : 105u;
    const std::uint32_t profile_size = (144u + tag_size + 3u) & ~3u;
    Bytes bytes(profile_size);
    put_be(bytes, 0, profile_size);
    bytes[8] = unicode ? std::uint8_t{4} : std::uint8_t{2};
    bytes[9] = unicode ? std::uint8_t{0x30} : std::uint8_t{0x10};
    put_text(bytes, 12, "mntr");
    put_text(bytes, 16, "RGB ");
    put_text(bytes, 20, unicode ? "Lab " : "XYZ ");
    put_be(bytes, 24, 2026, 2);
    put_be(bytes, 26, 11, 2);
    put_be(bytes, 28, 27, 2);
    put_text(bytes, 36, "acsp");
    put_be(bytes, 64, unicode ? 3u : 1u);
    put_be(bytes, 68, 0xf6d6);
    put_be(bytes, 72, 0x10000);
    put_be(bytes, 76, 0xd32d);
    put_be(bytes, 128, 1);
    put_text(bytes, 132, "desc");
    put_be(bytes, 136, 144);
    put_be(bytes, 140, tag_size);
    if (unicode) {
        put_text(bytes, 144, "mluc");
        put_be(bytes, 152, 2);
        put_be(bytes, 156, 12);
        put_text(bytes, 160, "enGB");
        put_be(bytes, 164, 14);
        put_be(bytes, 168, 40);
        put_text(bytes, 172, "enUS");
        put_be(bytes, 176, 4);
        put_be(bytes, 180, 54);
        const std::array<std::uint16_t, 9> units{'I', 'C', 'C', ' ', 0x03bc, 0xd83d, 0xdd2c, 'F', 'R'};
        for (std::size_t i = 0; i < units.size(); ++i) put_be(bytes, 184 + 2 * i, units[i], 2);
    } else {
        put_text(bytes, 144, "desc");
        put_be(bytes, 152, 15);
        put_text(bytes, 156, "QuPathXX scope");
    }
    return bytes;
}

void test_icc() {
    const auto v2 = icc_fixture(false), v4 = icc_fixture(true);
    const auto ascii = inspect_icc_profile(v2, "rgb");
    const auto unicode = inspect_icc_profile(v4, "straight-rgba");
    check(ascii.profile_sha256 == v2_sha && ascii.byte_size == v2.size() && ascii.version == "2.1.0" &&
        ascii.profile_class == "mntr" && ascii.color_space == "RGB " && ascii.pcs == "XYZ " &&
        ascii.rendering_intent == 1 && ascii.description == "QuPathXX scope" && ascii.source_layout == "rgb",
        "ICC v2 exact bytes and ASCII description");
    check(unicode.profile_sha256 == v4_sha && unicode.byte_size == v4.size() && unicode.version == "4.3.0" &&
        unicode.pcs == "Lab " && unicode.rendering_intent == 3 &&
        unicode.description == "ICC \xce\xbc\xf0\x9f\x94\xac", "ICC v4 first UTF-16BE description with surrogate pair");
    const auto restored = IccProfileDescriptor::from_value(unicode.to_value());
    check(restored == unicode && restored.sha256() == unicode.sha256() &&
        inspect_icc_profile(v4).sha256() != unicode.sha256(), "Typed ICC descriptor identity includes source layout");

    auto header_only = v2;
    header_only.resize(128);
    put_be(header_only, 0, 128);
    check(inspect_icc_profile(header_only).description.empty(), "ICC header without description");
    header_only.resize(132);
    put_be(header_only, 0, 132);
    check(inspect_icc_profile(header_only).description.empty(), "ICC zero-tag table");
    rejects([&] { inspect_icc_profile(Bytes(127)); });
    rejects([&] { inspect_icc_profile(Bytes(16u * 1024 * 1024 + 1)); });
    for (const auto& [at, value] : std::array<std::pair<std::size_t, std::uint32_t>, 8>{{
        {0, 132}, {36, 0}, {64, 4}, {16, 0}, {128, 0xffffffffu}, {136, 0xfffffffcu}, {136, 132}, {152, 0xffffffffu}}}) {
        auto malformed = v2;
        put_be(malformed, at, value);
        rejects([&] { inspect_icc_profile(malformed); });
    }
    auto malformed = v4;
    put_be(malformed, 164, 13);
    rejects([&] { inspect_icc_profile(malformed); });
    malformed = v4;
    put_be(malformed, 180, 58);
    rejects([&] { inspect_icc_profile(malformed); });
    malformed = v4;
    put_be(malformed, 194, 0xdc00, 2);
    rejects([&] { inspect_icc_profile(malformed); });
}

FluorescenceDisplayProfile test_profile() {
    FluorescenceDisplayProfile profile;
    profile.name = "Measurement-independent display";
    profile.icc_profile = inspect_icc_profile(icc_fixture(false), "rgb");
    profile.working_color_space = "icc-source";
    profile.channels.resize(3);
    profile.channels[0].channel_name = "Ch 0";
    profile.channels[0].display_min = -0.0;
    profile.channels[0].display_max = 100;
    profile.channels[0].gamma = 2;
    profile.channels[0].opacity = 0.5;
    profile.channels[0].color_rgb = 0xff0000u;
    profile.channels[0].excitation_nm = 488;
    profile.channels[1].channel_index = 1;
    profile.channels[1].channel_name = "Ch 1";
    profile.channels[1].display_max = 100;
    profile.channels[1].lut_name = "log1p";
    profile.channels[1].color_rgb = 0xffff00u;
    profile.channels[2].channel_index = 2;
    profile.channels[2].channel_name = "Ch 2";
    profile.channels[2].visible = false;
    return profile;
}

void test_validation() {
    const auto profile = test_profile();
    check(FluorescenceDisplayProfile::from_value(profile.to_value()) == profile &&
        ChannelDisplayLut::from_value(profile.channels[0].to_value()) == profile.channels[0], "Exact typed display round trip");
    auto changed = profile;
    changed.channels[0].display_min = 0.0;
    check(!(changed == profile) && changed.sha256() != profile.sha256(), "Display identity distinguishes signed zero");
    changed = profile;
    std::swap(changed.channels[0], changed.channels[1]);
    check(changed.sha256() != profile.sha256(), "Display identity binds compositing order");
    auto bad_lut = profile.channels.front();
    bad_lut.display_min = bad_lut.display_max;
    rejects([&] { bad_lut.validate(); });
    bad_lut = profile.channels.front();
    bad_lut.gamma = 20.01;
    rejects([&] { bad_lut.validate(); });
    bad_lut.gamma = 0.049;
    rejects([&] { bad_lut.validate(); });
    bad_lut.gamma = 1.0;
    bad_lut.color_rgb = 0x1000000u;
    rejects([&] { bad_lut.validate(); });
    bad_lut.color_rgb = 0xffffffu;
    bad_lut.opacity = -0.01;
    rejects([&] { bad_lut.validate(); });
    bad_lut.opacity = 1.01;
    rejects([&] { bad_lut.validate(); });
    bad_lut.opacity = 1.0;
    bad_lut.excitation_nm = std::numeric_limits<double>::infinity();
    rejects([&] { bad_lut.validate(); });
    bad_lut.excitation_nm.reset();
    bad_lut.lut_name = "unknown";
    rejects([&] { bad_lut.validate(); });
    bad_lut.lut_name = "linear";
    bad_lut.channel_name = "\xc0";
    rejects([&] { bad_lut.validate(); });

    auto bad = profile;
    bad.channels[1].channel_index = 0;
    rejects([&] { bad.validate(); });
    bad = profile;
    bad.source_record = std::string(64, 'a');
    rejects([&] { bad.validate(); });
    bad.value_domain = "qpx.dark-flat-corrected-samples/1";
    bad.source_record.clear();
    rejects([&] { bad.validate(); });
    bad.value_domain = "qpx.linear-unmixed-samples/1";
    bad.source_record = "invalid";
    rejects([&] { bad.validate(); });
    auto encoded = profile.to_value();
    std::get<Value::Map>(encoded.value).emplace("extra", Value{true});
    rejects([&] { FluorescenceDisplayProfile::from_value(encoded); });
    encoded = profile.to_value();
    auto& fields = std::get<Value::Map>(encoded.value);
    fields.at("schema") = Value{std::string("qpx.fluorescence-display-profile/2")};
    rejects([&] { FluorescenceDisplayProfile::from_value(encoded); });
    encoded = profile.to_value();
    auto& icc = std::get<Value::Map>(std::get<Value::Map>(encoded.value).at("icc_profile").value);
    icc.at("description") = Value{std::string("Edited metadata")};
    rejects([&] { FluorescenceDisplayProfile::from_value(encoded); });
}

template<class T> bool same_bytes(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

void same_raw(const RawPixelBuffer& before, const RawPixelBuffer& after) {
    check(before.width() == after.width() && before.height() == after.height() && before.channels() == after.channels() &&
        before.sample_type() == after.sample_type() && same_bytes(before.valid(), after.valid()), "Raw lattice and validity are identical");
    const auto exact = std::visit([&](const auto& values) {
        return same_bytes(values, std::get<std::decay_t<decltype(values)>>(after.storage()));
    }, before.storage());
    check(exact, "Raw sample bytes are identical");
}

void test_render() {
    const auto profile = test_profile();
    RawPixelBuffer raw(4, 1, 3, SampleType::UInt16);
    std::get<std::vector<std::uint16_t>>(raw.writable_storage()) = {
        25, 50, 65535, 100, 100, 65535, 0, 0, 65535, 100, 100, 65535};
    raw.writable_valid() = {1, 1, 1, 0};
    const auto before = raw;
    const auto view = render_fluorescence_display_view(raw, profile);
    check(view.width == 4 && view.height == 1 && view.profile_sha256 == profile.sha256() &&
        view.value_domain == profile.value_domain && view.working_color_space == "icc-source" &&
        view.icc_profile == profile.icc_profile, "Preview carries exact ICC and profile metadata");
    check(view.rgba == Bytes{213, 149, 0, 255, 255, 255, 0, 255, 0, 0, 0, 255, 0, 0, 0, 0},
        "Composite applies window, log1p, gamma, opacity, visibility and additive clipping");
    same_raw(before, raw);

    const auto nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    RawPixelBuffer floating(5, 1, 2, SampleType::Float32);
    std::get<std::vector<float>>(floating.writable_storage()) = {nan, 0, inf, 0, -.25f, nan, .5f, inf, nan, inf};
    floating.writable_valid() = {1, 1, 1, 1, 0};
    const auto floating_before = floating;
    auto single = profile;
    single.channels.resize(2);
    single.composite_mode = false;
    std::swap(single.channels[0], single.channels[1]);
    single.channels[0].visible = false;
    auto& lut = single.channels[1];
    lut.display_min = -.5;
    lut.display_max = .5;
    lut.opacity = 1.0;
    lut.lut_name = "grayscale";
    lut.color_rgb = 0x0000ffu;
    check(render_fluorescence_display_view(floating, single).rgba == Bytes{
        255, 0, 255, 255, 255, 0, 255, 255, 128, 128, 128, 255, 255, 255, 255, 255, 0, 0, 0, 0},
        "Float nonfinite samples are flagged and invalid pixels are transparent");
    lut.lut_name = "pseudocolor";
    lut.opacity = .5;
    check(render_fluorescence_display_view(floating, single).rgba == Bytes{
        255, 0, 255, 255, 255, 0, 255, 255, 0, 0, 64, 255, 0, 0, 128, 255, 0, 0, 0, 0},
        "Single visible pseudocolor LUT preserves gamma and opacity");
    same_raw(floating_before, floating);

    RawPixelBuffer wide(1, 1, 1, SampleType::Float64);
    wide.writable_valid()[0] = 1;
    FluorescenceDisplayProfile grayscale;
    grayscale.channels.resize(1);
    grayscale.channels[0].display_min = -std::numeric_limits<double>::max();
    grayscale.channels[0].display_max = std::numeric_limits<double>::max();
    check(render_fluorescence_display_view(wide, grayscale).rgba == Bytes{128, 128, 128, 255},
        "Finite wide window normalizes without overflow");
    rejects([&] { render_fluorescence_display_view(wide, profile); });
    const std::atomic<bool> cancelled{true};
    rejects<WorkflowCancelled>([&] { render_fluorescence_display_view(raw, profile, &cancelled); });
}

void test_tiff_projection() {
    auto profile = test_profile();
    profile.channels.resize(5);
    profile.channels[3].channel_index = 3;
    profile.channels[4].channel_index = 4;
    std::swap(profile.channels[3], profile.channels[0]);
    TiffView base;
    base.series = 1;
    base.z = 2;
    base.t = 3;
    base.quarter_turns_clockwise = 2;
    base.reflect_x = true;
    const auto oriented = project_to_tiff_view(profile, base);
    check(oriented.channels == std::array<std::int32_t, 3>{3, 1, 0} && oriented.lower[2] == -0.0 &&
        std::signbit(oriented.lower[2]) && oriented.upper[2] == 100 && oriented.series == base.series &&
        oriented.z == base.z && oriented.t == base.t && oriented.quarter_turns_clockwise == base.quarter_turns_clockwise &&
        oriented.reflect_x, "TIFF view uses first three visible slots and preserves axes and orientation");
    base.quarter_turns_clockwise = 0;
    base.reflect_x = false;
    base.crop = TiffCanvasCrop{1, 2, 3, 4, 8, 8};
    profile.channels[3].visible = false;
    profile.channels[4].visible = false;
    const auto cropped = project_to_tiff_view(profile, base);
    check(cropped.channels == std::array<std::int32_t, 3>{3, 1, -1} && std::isnan(cropped.lower[2]) &&
        std::isnan(cropped.upper[2]) && cropped.crop == base.crop, "TIFF view preserves crop and clears unused slots");
}

void write_rgb_tiff(const fs::path& path, const Bytes& icc) {
    // Classic little-endian TIFF, 16-bit interleaved RGB in one strip.
    constexpr std::uint32_t width = 8, height = 6, tags = 12;
    constexpr std::uint32_t bits = 8 + 2 + 12 * tags + 4, format = bits + 6, profile = format + 6;
    const auto profile_size = static_cast<std::uint32_t>(icc.size());
    const auto pixels = profile + profile_size;
    Bytes bytes(pixels + width * height * 6);
    const auto put_le = [&](std::size_t at, std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
    };
    put_text(bytes, 0, "II");
    put_le(2, 42, 2);
    put_le(4, 8, 4);
    put_le(8, tags, 2);
    const std::uint32_t entries[tags][4] = {{256, 4, 1, width}, {257, 4, 1, height}, {258, 3, 3, bits},
        {259, 3, 1, 1}, {262, 3, 1, 2}, {273, 4, 1, pixels}, {277, 3, 1, 3}, {278, 4, 1, height},
        {279, 4, 1, width * height * 6}, {284, 3, 1, 1}, {339, 3, 3, format}, {34675, 7, profile_size, profile}};
    for (std::size_t i = 0; i < tags; ++i) {
        const auto at = 10 + 12 * i;
        put_le(at, entries[i][0], 2);
        put_le(at + 2, entries[i][1], 2);
        put_le(at + 4, entries[i][2], 4);
        put_le(at + 8, entries[i][3], 4);
    }
    for (std::uint32_t c = 0; c < 3; ++c) {
        put_le(bits + 2 * c, 16, 2);
        put_le(format + 2 * c, 1, 2);
    }
    std::copy(icc.begin(), icc.end(), bytes.data() + profile);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto i = y * width + x;
            const auto on = x >= 2 && x <= 4 && y >= 2 && y <= 4;
            put_le(pixels + 6 * i, on ? 300u + i : 5u, 2);
            put_le(pixels + 6 * i + 2, 1000u + i, 2);
            put_le(pixels + 6 * i + 4, 40000u + 3 * i, 2);
        }
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    check(bool(out), "Write TIFF with tag 34675");
}

bool same_real(const std::optional<double>& a, const std::optional<double>& b) {
    return a.has_value() == b.has_value() && (!a || std::memcmp(&*a, &*b, sizeof(double)) == 0);
}

void same_stats(const RawAnalysisResult& before, const RawAnalysisResult& after) {
    const auto& a = before.statistics();
    const auto& b = after.statistics();
    check(before.input_sha256() == after.input_sha256() && a.pixels == b.pixels && a.valid_pixels == b.valid_pixels &&
        a.finite_samples == b.finite_samples && a.nonfinite_samples == b.nonfinite_samples &&
        std::equal(a.means.begin(), a.means.end(), b.means.begin(), b.means.end(), same_real) &&
        std::equal(a.minima.begin(), a.minima.end(), b.minima.begin(), b.minima.end(), same_real) &&
        std::equal(a.maxima.begin(), a.maxima.end(), b.maxima.begin(), b.maxima.end(), same_real),
        "Raw statistics and input digest are bit-exact across display changes");
}

void same_compartment(const RawCellCompartment& a, const RawCellCompartment& b) {
    check(a.pixels == b.pixels && a.valid_pixels == b.valid_pixels && a.channels.size() == b.channels.size(),
        "Fluorescence compartment counts are identical");
    for (std::size_t i = 0; i < a.channels.size(); ++i) {
        const auto& x = a.channels[i];
        const auto& y = b.channels[i];
        check(x.finite_samples == y.finite_samples && x.nonfinite_samples == y.nonfinite_samples &&
            same_real(x.sum, y.sum) && same_real(x.mean, y.mean) && same_real(x.minimum, y.minimum) &&
            same_real(x.maximum, y.maximum) && same_real(x.sample_standard_deviation, y.sample_standard_deviation),
            "Fluorescence channel measurements are bit-exact");
    }
}

void same_run(const FluorescenceCellRun& before, const FluorescenceCellRun& after) {
    const auto& a = before.raster();
    const auto& b = after.raster();
    check(before.sha256() == after.sha256() && before.input_sha256() == after.input_sha256() &&
        same_bytes(a.nuclei, b.nuclei) && same_bytes(a.bodies, b.bodies) &&
        a.measurements.size() == b.measurements.size(), "Cell masks and run digest remain bit-exact");
    for (std::size_t i = 0; i < a.measurements.size(); ++i) {
        const auto& x = a.measurements[i];
        const auto& y = b.measurements[i];
        check(x.label == y.label && x.cytoplasm.has_value() == y.cytoplasm.has_value(), "Cell measurements keep label and compartments");
        same_compartment(x.nucleus, y.nucleus);
        same_compartment(x.cell, y.cell);
        if (x.cytoplasm) same_compartment(*x.cytoplasm, *y.cytoplasm);
    }
}

void test_document(const fs::path& root) {
    const auto source = root / "embedded-icc.tif";
    write_rgb_tiff(source, icc_fixture(false));
    const auto doc = std::make_shared<Document>(open_tiff(source.u8string()));
    const auto unrelated = std::make_shared<const ImageDataProperties>(Value::Map{{"user-note", Value{std::string("keep")}}});
    doc->set_image_data_properties(unrelated);
    const RawRegionRequest region{{0, 0, 0, 8, 6}, 0, 3};
    const auto raw_before = doc->server()->read_raw(region);
    const RawAnalysisRequest analysis_request(*doc, region);
    const auto stats_before = analyze_raw(analysis_request);
    FluorescenceCellOptions options;
    options.threshold = 100;
    options.cell_expansion = 1.5;
    const FluorescenceCellRequest cells_request(*doc, region, 0, options, {0, 0});
    const auto run_before = detect_fluorescence_cells(cells_request);
    check(run_before->raster().measurements.size() == 1, "TIFF fixture yields one measured fluorescence cell");
    const auto check_measurements = [&] {
        check(analysis_request.matches(*doc) && cells_request.matches(*doc), "Existing requests remain current");
        same_raw(raw_before, doc->server()->read_raw(region));
        same_stats(*stats_before, *analyze_raw(RawAnalysisRequest(*doc, region)));
        same_run(*run_before, *detect_fluorescence_cells(FluorescenceCellRequest(*doc, region, 0, options, {0, 0})));
    };

    const auto captured = capture_fluorescence_display_profile(*doc);
    check(captured.icc_profile && captured.icc_profile->profile_sha256 == v2_sha &&
        captured.icc_profile->color_space == "RGB " && captured.icc_profile->version == "2.1.0" &&
        captured.icc_profile->description == "QuPathXX scope" && captured.icc_profile->source_layout == "rgb" &&
        captured.working_color_space == "icc-source" && captured.channels.size() == 3 &&
        captured.channels[0].display_min == 0 && captured.channels[0].display_max == 65535,
        "Default TIFF capture reads exact embedded ICC bytes and original UInt16 range");
    auto invalid = captured;
    invalid.channels[2].channel_index = 3;
    rejects([&] { set_fluorescence_display_profile(*doc, invalid); });
    const std::atomic<bool> cancelled{true};
    rejects<WorkflowCancelled>([&] { set_fluorescence_display_profile(*doc, captured, &cancelled); });
    check(!fluorescence_display_profile(*doc), "Refused metadata writes leave the document alone");
    check(set_fluorescence_display_profile(*doc, captured) == captured.sha256(), "Set returns exact profile identity");
    doc->undo();
    check(!fluorescence_display_profile(*doc) && unrelated->equals(*doc->image_data_properties()), "Set is one undoable edit");
    doc->redo();
    check(fluorescence_display_profile(*doc) == captured, "Redo restores the profile");
    check_measurements();

    auto edited = test_profile();
    edited.icc_profile = inspect_icc_profile(icc_fixture(true), "rgb");
    std::swap(edited.channels[0], edited.channels[1]);
    set_fluorescence_display_profile(*doc, edited);
    const auto projection = project_to_tiff_view(edited, *doc->server()->tiff_view());
    doc->set_tiff_view(projection);
    check_measurements();
    check(render_fluorescence_display_view(raw_before, edited).rgba !=
        render_fluorescence_display_view(raw_before, captured).rgba, "Changed metadata changes presentation");

    auto corrupt = doc->image_data_properties()->values();
    std::get<Value::Map>(corrupt.at(property).value).at("profile_sha256") = Value{std::string(64, '0')};
    doc->set_image_data_properties(std::make_shared<const ImageDataProperties>(std::move(corrupt)));
    rejects([&] { fluorescence_display_profile(*doc); });
    doc->undo();
    check(fluorescence_display_profile(*doc) == edited, "Undo restores the intact display profile");
    clear_fluorescence_display_profile(*doc);
    check(!fluorescence_display_profile(*doc) && unrelated->equals(*doc->image_data_properties()), "Clear preserves unrelated properties");
    check_measurements();
    doc->undo();
    check(fluorescence_display_profile(*doc) == edited, "Clear is one undoable edit");
    doc->redo();
    check(!fluorescence_display_profile(*doc), "Redo clears the profile");
    doc->undo();

    Document target(open_tiff(source.u8string()));
    target.set_image_data_properties(unrelated);
    check(propagate_fluorescence_display_profile(*doc, target) == edited.sha256() &&
        fluorescence_display_profile(target) == edited && target.image_data_properties()->values().count("user-note") == 1,
        "Propagation copies the exact display profile and preserves target properties");
    target.undo();
    check(!fluorescence_display_profile(target) && !propagate_fluorescence_display_profile(target, *doc) &&
        fluorescence_display_profile(*doc) == edited, "Absent source profile leaves the target unchanged");

    if (has_project()) {
        const auto saved = root / "embedded-icc.qpx";
        Project project;
        const auto id = project.add_document(doc);
        project.save_new(saved.u8string());
        const auto reopened = Project::open(saved.u8string())->document(id);
        const auto restored = fluorescence_display_profile(*reopened);
        check(restored == edited && restored->sha256() == edited.sha256() && std::signbit(restored->channels[1].display_min),
            "Project round trip preserves ICC, LUTs, digest and signed zero");
        same_raw(raw_before, reopened->server()->read_raw(region));
        same_stats(*stats_before, *analyze_raw(RawAnalysisRequest(*reopened, region)));
        same_run(*run_before, *detect_fluorescence_cells(FluorescenceCellRequest(*reopened, region, 0, options, {0, 0})));
    }
}
}

int main() {
    try {
        test_icc();
        test_validation();
        test_render();
        test_tiff_projection();
        if (has_tiff()) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto root = fs::current_path() / ("fluorescence-display-" + std::to_string(stamp));
            check(fs::create_directory(root), "Create display test fixture directory");
            test_document(root);
        }
        std::cout << "Fluorescence ICC, display profile, compositing and measurement independence checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
