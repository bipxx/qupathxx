// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "qupathxx/image_data_properties.hpp"
#include "qupathxx/raw_image.hpp"
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace qpx {
class Document;
struct DarkFlatRecipe;
struct LinearUnmixRecipe;

struct IccProfileDescriptor {
    std::string profile_sha256; // Exact source ICC bytes.
    std::uint64_t byte_size = 0;
    std::string version, profile_class, color_space, pcs;
    std::uint32_t rendering_intent = 0;
    std::string description;
    std::string source_layout = "custom";

    void validate() const;
    std::string sha256() const; // Canonical descriptor identity, including layout.
    ImageDataValue to_value() const;
    static IccProfileDescriptor from_value(const ImageDataValue&);
    bool operator==(const IccProfileDescriptor&) const;
};

IccProfileDescriptor inspect_icc_profile(const std::vector<std::uint8_t>& icc_bytes,
    std::string source_layout = "custom");

struct ChannelDisplayLut {
    std::uint32_t channel_index = 0;
    std::string channel_name;
    bool visible = true;
    double display_min = 0.0, display_max = 65535.0;
    double gamma = 1.0;
    std::uint32_t color_rgb = 0xFFFFFFu;
    std::string lut_name = "linear";
    double opacity = 1.0;
    std::optional<double> excitation_nm, emission_nm;

    void validate() const;
    ImageDataValue to_value() const;
    static ChannelDisplayLut from_value(const ImageDataValue&);
    bool operator==(const ChannelDisplayLut&) const;
};

struct FluorescenceDisplayProfile {
    static constexpr const char* schema = "qpx.fluorescence-display-profile/1";

    std::string name;
    std::string value_domain = "original-channel-samples";
    std::string source_record;
    std::optional<IccProfileDescriptor> icc_profile;
    std::string working_color_space = "sRGB";
    bool composite_mode = true;
    std::vector<ChannelDisplayLut> channels;

    void validate() const;
    std::string sha256() const;
    ImageDataValue to_value() const;
    static FluorescenceDisplayProfile from_value(const ImageDataValue&);
    bool operator==(const FluorescenceDisplayProfile&) const;
};

std::string set_fluorescence_display_profile(Document&, const FluorescenceDisplayProfile&,
    const std::atomic<bool>* cancelled = nullptr);
std::optional<FluorescenceDisplayProfile> fluorescence_display_profile(const Document&);
void clear_fluorescence_display_profile(Document&);
FluorescenceDisplayProfile capture_fluorescence_display_profile(const Document&,
    const RawRegionRequest& probe = {}, const std::atomic<bool>* cancelled = nullptr);
std::optional<std::string> propagate_fluorescence_display_profile(const Document& source, Document& target,
    const std::atomic<bool>* cancelled = nullptr);
FluorescenceDisplayProfile propagate_to_derived_display_profile(const FluorescenceDisplayProfile&,
    const DarkFlatRecipe&);
FluorescenceDisplayProfile propagate_to_derived_display_profile(const FluorescenceDisplayProfile&,
    const LinearUnmixRecipe&);

TiffView project_to_tiff_view(const FluorescenceDisplayProfile&, TiffView base_view = {});

struct FluorescenceDisplayView {
    std::int64_t width = 0, height = 0;
    std::string profile_sha256, value_domain, working_color_space;
    std::optional<IccProfileDescriptor> icc_profile;
    std::vector<std::uint8_t> rgba; // Row-major RGBA8.
};

// Indices refer to channels in the supplied HWC block, in its declared domain.
// The output carries ICC metadata alongside the composited preview.
FluorescenceDisplayView render_fluorescence_display_view(const RawPixelBuffer&,
    const FluorescenceDisplayProfile&, const std::atomic<bool>* cancelled = nullptr);
}
