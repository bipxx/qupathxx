// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../format-common/json_tree.hpp"
#include <array>

namespace qpx_spatialdata {
namespace json=qpx_native_json;
using qpx_binary::require;
using qpx_binary::valid;

struct Axes {
    unsigned x=3,y=3,c=3;
    bool operator==(const Axes&) const = default;
};

enum class AxesProfile { Shape,Image,Label };

inline Axes named_axes(const json::Tree& tree,const json::Node& system,bool raster) {
    const auto& axes=tree.array(tree.get(system,"axes"));
    valid(axes.size()==(raster?3u:2u),"SpatialData transforms require XY or CYX axes for the selected element");
    Axes result;
    for(unsigned i=0;i<axes.size();++i) {
        const auto& axis=tree.nodes[axes[i]];
        const auto name=json::string(tree.get(axis,"name"));
        if(raster && name=="c") {
            valid(result.c==3 && json::string(tree.get(axis,"type"))=="channel","Invalid SpatialData channel axis");
            result.c=i;
        } else {
            valid(name=="x" || name=="y","SpatialData shape axes must name x and y exactly once");
            auto& index=name=="x"?result.x:result.y;
            valid(index==3,"SpatialData shape axes must name x and y exactly once");
            valid(json::string(tree.get(axis,"type"))=="space" && json::string(tree.get(axis,"unit"))=="unit",
                  "SpatialData shape axes require the unit-valued space profile");
            index=i;
        }
    }
    return result;
}

inline std::array<double,6> named_transform(const json::Tree& tree,const json::Node& attrs,
                                            std::string_view target,AxesProfile profile) {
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
    const bool channels=profile==AxesProfile::Image;
    const auto in=named_axes(tree,input,channels), out=named_axes(tree,output,channels);
    if(channels)valid(in==Axes{2,1,0},"SpatialData raster transform input axes must match the CYX array");
    if(profile==AxesProfile::Label)valid(in==Axes{1,0,3},"SpatialData label transform input axes must match the YX array");
    const auto dimensions=channels?3u:2u;
    const auto type=json::string(tree.get(*selected,"type"));
    if(type=="identity") {
        tree.keys(*selected,{"type","input","output"});
        valid(in==out,"SpatialData identity requires matching axis order");
        return {1,0,0,0,1,0};
    }
    if(type=="scale" || type=="translation") {
        tree.keys(*selected,{"type","input","output",type});
        valid(in==out,"SpatialData scale or translation requires matching axis order");
        const auto& vector=tree.array(tree.get(*selected,type));
        valid(vector.size()==dimensions,"SpatialData scale or translation coefficient count differs from the axes");
        if(channels)valid(json::real(tree.nodes[vector[in.c]])==(type=="scale"?1:0),"SpatialData raster transform must preserve channels");
        const auto x=json::real(tree.nodes[vector[in.x]]), y=json::real(tree.nodes[vector[in.y]]);
        if(type=="scale")return {x,0,0,0,y,0};
        return {1,0,x,0,1,y};
    }
    valid(type=="affine","SpatialData requires a direct identity, scale, translation or affine");
    tree.keys(*selected,{"type","input","output","affine"});
    const auto& rows=tree.array(tree.get(*selected,"affine"));
    valid(rows.size()==dimensions,"SpatialData affine row count differs from the axes");
    std::array<std::array<double,4>,3> matrix{};
    for(unsigned row=0;row<dimensions;++row) {
        const auto& values=tree.array(tree.nodes[rows[row]]);
        valid(values.size()==dimensions+1,"SpatialData affine requires a coefficient per axis and translation");
        for(unsigned i=0;i<values.size();++i)matrix[row][i]=json::real(tree.nodes[values[i]]);
    }
    if(channels)valid(matrix[out.x][in.c]==0 && matrix[out.y][in.c]==0 && matrix[out.c][in.x]==0 &&
        matrix[out.c][in.y]==0 && matrix[out.c][in.c]==1 && matrix[out.c][dimensions]==0,
        "SpatialData raster transform must preserve channels");
    return {matrix[out.x][in.x],matrix[out.x][in.y],matrix[out.x][dimensions],
            matrix[out.y][in.x],matrix[out.y][in.y],matrix[out.y][dimensions]};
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
    return named_transform(tree,attrs,target,AxesProfile::Shape);
}

inline std::array<double,6> raster_transform(const json::Tree& tree,const json::Node& raster,
                                            std::string_view target) {
    const auto& group=tree.get(raster,"group");
    const auto& array=tree.get(raster,"level_zero");
    valid(json::integer(tree.get(group,"zarr_format"))==3 && json::string(tree.get(group,"node_type"))=="group" &&
          json::integer(tree.get(array,"zarr_format"))==3 && json::string(tree.get(array,"node_type"))=="array",
          "SpatialData raster requires a Zarr 3 group and level-zero array");
    const auto& attrs=tree.get(group,"attributes");
    const auto& ome=tree.get(attrs,"ome");
    valid(json::string(tree.get(ome,"version"))=="0.5-dev-spatialdata" &&
          json::string(tree.get(tree.get(attrs,"spatialdata_attrs"),"version"))=="0.3",
          "SpatialData requires Raster 0.3 metadata");
    const auto* label=tree.find(ome,"image-label");
    if(label)valid(json::string(tree.get(*label,"version"))=="0.5","SpatialData labels require image-label 0.5 metadata");
    const std::size_t first_spatial=label?0:1;
    const auto dimensions=first_spatial+2;
    const auto& scenes=tree.array(tree.get(ome,"multiscales"));
    valid(scenes.size()==1,"SpatialData raster requires a single multiscales entry");
    const auto& scene=tree.nodes[scenes.front()];
    const auto& axes=tree.array(tree.get(scene,"axes"));
    const auto& names=tree.array(tree.get(array,"dimension_names"));
    const auto& shape=tree.array(tree.get(array,"shape"));
    valid(axes.size()==dimensions && names.size()==dimensions && shape.size()==dimensions,
          label?"SpatialData label requires a YX array":"SpatialData raster requires a CYX array");
    constexpr std::array<std::string_view,3> expected{"c","y","x"};
    for(std::size_t i=0;i<dimensions;++i) {
        const auto& axis=tree.nodes[axes[i]];
        const auto name=expected[i+(label?1:0)];
        valid(json::string(tree.get(axis,"name"))==name &&
              json::string(tree.get(axis,"type"))==(i<first_spatial?"channel":"space") && json::string(tree.nodes[names[i]])==name,
              label?"SpatialData label requires matching YX axis declarations":"SpatialData raster requires matching CYX axis declarations");
    }
    valid((label || json::integer(tree.nodes[shape[0]])>0) &&
          json::integer(tree.nodes[shape[first_spatial]])==json::integer(tree.get(raster,"target_height")) &&
          json::integer(tree.nodes[shape[first_spatial+1]])==json::integer(tree.get(raster,"target_width")),
          "SpatialData raster dimensions differ from the saved image");
    const auto& datasets=tree.array(tree.get(scene,"datasets"));
    valid(!datasets.empty(),"SpatialData raster is missing its level-zero dataset");
    const auto& base=tree.nodes[datasets.front()];
    valid(json::string(tree.get(base,"path"))=="s0","SpatialData raster requires the s0 level-zero dataset");
    const auto& transforms=tree.array(tree.get(base,"coordinateTransformations"));
    valid(transforms.size()==1 || transforms.size()==2,"SpatialData level-zero dataset requires identity scale and translation");
    for(std::size_t i=0;i<transforms.size();++i) {
        const auto key=i?"translation":"scale";
        const auto& transform=tree.nodes[transforms[i]];
        tree.keys(transform,{"type",key});
        valid(json::string(tree.get(transform,"type"))==key,"SpatialData level-zero dataset transform order differs");
        const auto& vector=tree.array(tree.get(transform,key));
        valid(vector.size()==dimensions,"SpatialData level-zero dataset transform dimensions differ from its axes");
        for(auto n:vector)valid(json::real(tree.nodes[n])==(i?0:1),"SpatialData level-zero dataset must be in raster pixel coordinates");
    }
    return named_transform(tree,scene,target,label?AxesProfile::Label:AxesProfile::Image);
}
}
