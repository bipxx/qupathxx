// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../format-common/json_tree.hpp"
#include <array>

namespace qpx_spatialdata {
namespace json=qpx_native_json;
using qpx_binary::require;
using qpx_binary::valid;

inline unsigned x_axis(const json::Tree& tree,const json::Node& system) {
    const auto& axes=tree.array(tree.get(system,"axes"));
    valid(axes.size()==2,"SpatialData shape transforms require two space axes");
    std::array<std::string_view,2> names;
    for(std::size_t i=0;i<axes.size();++i) {
        const auto& axis=tree.nodes[axes[i]];
        valid(json::string(tree.get(axis,"type"))=="space" && json::string(tree.get(axis,"unit"))=="unit",
              "SpatialData shape axes require the unit-valued space profile");
        names[i]=json::string(tree.get(axis,"name"));
    }
    valid((names[0]=="x" && names[1]=="y") || (names[0]=="y" && names[1]=="x"),
          "SpatialData shape axes must name x and y exactly once");
    return names[0]=="x"?0u:1u;
}

inline std::array<double,6> pixel_transform(const json::Tree& tree,const json::Node& metadata,
                                           std::string_view target) {
    valid(json::real(tree.get(metadata,"zarr_format"))==3 && json::string(tree.get(metadata,"node_type"))=="group",
          "SpatialData requires a Zarr 3 shapes group");
    const auto& attrs=tree.get(metadata,"attributes");
    valid(json::string(tree.get(attrs,"encoding-type"))=="ngff:shapes" &&
          json::string(tree.get(tree.get(attrs,"spatialdata_attrs"),"version"))=="0.3",
          "SpatialData requires Shapes 0.3 metadata");
    const auto& axes=tree.array(tree.get(attrs,"axes"));
    valid(axes.size()==2 && json::string(tree.nodes[axes[0]])=="x" && json::string(tree.nodes[axes[1]])=="y",
          "SpatialData shapes require x and y axes");
    const auto& transforms=tree.array(tree.get(attrs,"coordinateTransformations"));
    const json::Node* selected=nullptr;
    for(const auto index:transforms) {
        const auto& transform=tree.nodes[index];
        if(json::string(tree.get(tree.get(transform,"output"),"name"))!=target)continue;
        valid(!selected,"SpatialData output coordinate system is ambiguous");
        selected=&transform;
    }
    require(selected!=nullptr,"Selected SpatialData output coordinate system is absent");
    const auto& input=tree.get(*selected,"input");
    const auto& output=tree.get(*selected,"output");
    valid(!json::string(tree.get(input,"name")).empty(),"SpatialData shape transform input must be named");
    const auto input_x=x_axis(tree,input), output_x=x_axis(tree,output);
    const auto type=json::string(tree.get(*selected,"type"));
    if(type=="identity") {
        tree.keys(*selected,{"type","input","output"});
        valid(input_x==output_x,"SpatialData identity requires matching axis order");
        return {1,0,0,0,1,0};
    }
    if(type=="scale" || type=="translation") {
        tree.keys(*selected,{"type","input","output",type});
        valid(input_x==output_x,"SpatialData scale or translation requires matching axis order");
        const auto& vector=tree.array(tree.get(*selected,type));
        valid(vector.size()==2,"SpatialData scale or translation requires two coefficients");
        const auto x=json::real(tree.nodes[vector[input_x]]), y=json::real(tree.nodes[vector[1-input_x]]);
        if(type=="scale")return {x,0,0,0,y,0};
        return {1,0,x,0,1,y};
    }
    valid(type=="affine","SpatialData requires a direct identity, scale, translation or affine");
    tree.keys(*selected,{"type","input","output","affine"});
    const auto& rows=tree.array(tree.get(*selected,"affine"));
    valid(rows.size()==2,"SpatialData affine must contain two rows");
    std::array<double,6> matrix{};
    for(unsigned row=0;row<2;++row) {
        const auto& values=tree.array(tree.nodes[rows[row?1-output_x:output_x]]);
        valid(values.size()==3,"SpatialData affine rows require two coefficients and a translation");
        matrix[3*row]=json::real(tree.nodes[values[input_x]]);
        matrix[3*row+1]=json::real(tree.nodes[values[1-input_x]]);
        matrix[3*row+2]=json::real(tree.nodes[values[2]]);
    }
    return matrix;
}
}
