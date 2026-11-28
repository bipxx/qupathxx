#pragma once
#include "qupathxx/raw_image.hpp"
#include <nlohmann/json.hpp>

namespace qpx::detail {
inline nlohmann::json tiff_crop_json(const TiffCanvasCrop& crop) {
    return {{"x",crop.x},{"y",crop.y},{"width",crop.width},{"height",crop.height},
            {"source_width",crop.source_width},{"source_height",crop.source_height}};
}
inline nlohmann::json project_raw_view_json(const TiffView& view) {
    nlohmann::json result={{"series",view.series},{"z",view.z},{"t",view.t},
                          {"channels",view.channels},{"lower",view.lower},{"upper",view.upper}};
    if(view.quarter_turns_clockwise)result["quarter_turns_clockwise"]=view.quarter_turns_clockwise;
    if(view.reflect_x)result["reflect_x"]=true;
    if(view.crop)result["crop"]=tiff_crop_json(*view.crop);
    return result;
}
}
