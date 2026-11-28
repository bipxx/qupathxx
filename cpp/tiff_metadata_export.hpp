// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace qpx {
class ImageServer;
struct RawRegionRequest;
namespace detail {
struct RawIccProfile;
struct OmeTiffXmlExport {
    std::string path;
    std::string metadata_source;
    std::size_t bytes;
    std::string sha256;
};

OmeTiffXmlExport export_ome_tiff_xml(const std::string& input, const std::string& output, bool resolve_companion,
                                   const std::atomic<bool>* cancelled=nullptr);

struct OmeTiffRoiFrame {
    std::string image_id;
    std::uint32_t width=0,height=0;
    std::uint16_t orientation=1;
    bool transpose=false,reverse_x=false,reverse_y=false;
};
std::optional<OmeTiffRoiFrame> ome_tiff_roi_frame(const ImageServer&,const std::string& xml_sha256);
struct OmeTiffSelectedTimes {
    std::vector<double> uniform,planes;
    std::vector<std::optional<double>> crop_channels;
};
OmeTiffSelectedTimes ome_tiff_selected_times(const ImageServer&,const RawRegionRequest&,
    std::uint32_t z_count,std::uint32_t time_count,const std::atomic<bool>* cancelled);
std::vector<std::optional<double>> ome_tiff_raw_crop_times(const ImageServer&,const RawRegionRequest&,
    const std::atomic<bool>* cancelled);
struct TiffRasterSemantics {
    bool icc_or_associated_alpha=false;
    bool selected_straight_alpha=false;
    bool transparency_mask=false;
    bool palette_indices=false;
    bool white_is_zero=false;
    bool scalar_white_is_zero_8_or_16=false;
};
TiffRasterSemantics tiff_raster_semantics(const ImageServer&,const RawRegionRequest&,
    std::uint32_t z_count,std::uint32_t time_count,std::uint32_t level_count,const std::atomic<bool>*);
// Exact component-major Red, Green and Blue tables for the selected UInt8 IFD.
std::vector<std::uint16_t> tiff_indexed_color_map(const ImageServer&,const RawRegionRequest&,
    const std::atomic<bool>*);
RawIccProfile tiff_icc_profile(const ImageServer&,const RawRegionRequest&,const std::atomic<bool>*);
}
}
