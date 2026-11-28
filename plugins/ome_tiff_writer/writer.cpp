// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/image_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#if defined(QPX_TIFF_INDEXED) || defined(QPX_TIFF_RGBA)
#include "../format-common/json_tree.hpp"
#endif
#include "../../cpp/tiff_pyramid_geometry.hpp"
#include <array>
#include <charconv>
#include <cstring>
#include <limits>
#include <numeric>

namespace {
using namespace qpx_binary;
using Request = qpx_image_writer_request_v1;
#ifdef QPX_TIFF_BIGTIFF
constexpr bool bigtiff=true;
#else
constexpr bool bigtiff=false;
#endif
#ifdef QPX_TIFF_PLAIN
constexpr bool plain_tiff=true;
#else
constexpr bool plain_tiff=false;
#endif
#ifdef QPX_TIFF_RGB
constexpr bool rgb_tiff=true;
#else
constexpr bool rgb_tiff=false;
#endif
#ifdef QPX_TIFF_RGBA
constexpr bool rgba_tiff=true;
#else
constexpr bool rgba_tiff=false;
#endif
#ifdef QPX_TIFF_WHITE_IS_ZERO
constexpr bool white_is_zero_tiff=true;
#else
constexpr bool white_is_zero_tiff=false;
#endif
constexpr std::uint64_t maximum_bytes = (bigtiff?8192ull:512ull) * 1024 * 1024;
constexpr std::size_t page_samples = 8192;
constexpr unsigned offset_bytes=bigtiff?8:4;
constexpr unsigned entry_count_bytes=bigtiff?8:2;

#ifdef QPX_TIFF_INDEXED
std::vector<std::uint16_t> read_color_map(const Request& request) {
    const auto& provenance=request.provenance_json;
    require(provenance.data && provenance.size<=128u*1024,"Invalid indexed TIFF source provenance");
    Arena arena(1024u*1024);
    const qpx_native_json::Tree tree({provenance.data,std::size_t(provenance.size)},&arena.memory,
                                    request.cancel,64,2048,16);
    const auto& root=tree.root();
    require(qpx_native_json::string(tree.get(root,"schema"))=="qpx.raw-image-export/1" &&
            qpx_native_json::string(tree.get(root,"reader"))=="tiff","Indexed TIFF requires native TIFF provenance");
    const auto* map=tree.find(root,"tiff_color_map");
    require(map,"Indexed TIFF requires the source ColorMap");
    const auto& entries=tree.array(*map);
    require(entries.size()==768,"Indexed TIFF requires three 256-entry ColorMap components");
    std::vector<std::uint16_t> values;
    values.reserve(entries.size());
    for(const auto entry:entries) {
        const auto value=qpx_native_json::integer(tree.nodes[entry]);
        require(value<=UINT16_MAX,"TIFF ColorMap value exceeds UInt16");
        values.push_back(std::uint16_t(value));
    }
    return values;
}
#endif

#ifdef QPX_TIFF_RGBA
void validate_rgba_provenance(const Request& request) {
    const auto& provenance=request.provenance_json;
    require(provenance.data && provenance.size>=2 && provenance.size<=128u*1024,
            "Straight-RGBA TIFF requires bounded provenance JSON");
    Arena arena(1024u*1024);
    const qpx_native_json::Tree tree({provenance.data,std::size_t(provenance.size)},&arena.memory,
                                    request.cancel,64,2048,16);
    const auto& root=tree.root();
    require(qpx_native_json::string(tree.get(root,"schema"))=="qpx.raw-image-export/1",
            "Straight-RGBA TIFF requires raw image export provenance");
    const auto reader=qpx_native_json::string(tree.get(root,"reader"));
    require(reader=="tiff" || reader=="org.qupathxx.png",
            "Straight-RGBA TIFF requires native TIFF or PNG provenance");
    require(!tree.find(root,"icc_profile_sha256"),"Straight-RGBA TIFF cannot preserve the source ICC profile");
    if(reader=="org.qupathxx.png") {
        constexpr std::array<std::string_view,4> names{"Red","Green","Blue","Alpha"};
        for(std::size_t c=0;c<names.size();++c) {
            const auto& name=request.channel_names[c];
            require(name.data && name.size==names[c].size() && std::string_view(name.data,names[c].size())==names[c],
                    "Straight-RGBA TIFF requires Red, Green, Blue and Alpha PNG channels in order");
        }
    }
}
#endif

constexpr std::uint64_t align_value(std::uint64_t value) {
    return (value+7)&~std::uint64_t(7);
}

struct PixelType {
    const char* name;
    std::uint16_t bytes, format;
};
struct PlaneGrid {
    std::uint32_t z=1,time=1;
    double pitch_z=0,time_interval=0;
    const double* timepoints_seconds=nullptr;
    const double* plane_times_seconds=nullptr;
};

PixelType pixel_type(std::uint32_t sample) {
    switch (sample) {
    case QPX_READER_UINT8: return {"uint8",1,1};
    case QPX_READER_INT8: return {"int8",1,2};
    case QPX_READER_UINT16: return {"uint16",2,1};
    case QPX_READER_INT16: return {"int16",2,2};
    case QPX_READER_UINT32: return {"uint32",4,1};
    case QPX_READER_INT32: return {"int32",4,2};
    case QPX_READER_UINT64: if (plain_tiff) return {nullptr,8,1}; break;
    case QPX_READER_INT64: if (plain_tiff) return {nullptr,8,2}; break;
    case QPX_READER_FLOAT32: return {"float",4,3};
    case QPX_READER_FLOAT64: return {"double",8,3};
    default: break;
    }
    fail("TIFF writer has no selected encoding for this sample type",QPX_READER_UNSUPPORTED);
}

void xml_text(std::string& output, qpx_reader_string_v1 input, std::size_t limit,
              qpx_reader_cancel_v1 cancel) {
    require(input.size <= limit && (!input.size || input.data), "Invalid OME-TIFF text descriptor");
    if (!input.size) return;
    const std::string_view text(input.data, std::size_t(input.size));
    utf8(text,cancel,true);
    require(text.find("\xef\xbf\xbe") == text.npos && text.find("\xef\xbf\xbf") == text.npos,
            "OME-TIFF text contains a forbidden XML code point");
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((i & 4095) == 0) poll(cancel);
        const auto byte = static_cast<unsigned char>(text[i]);
        switch (byte) {
        case '&': output += "&amp;"; break;
        case '<': output += "&lt;"; break;
        case '>': output += "&gt;"; break;
        case '"': output += "&quot;"; break;
        case '\t': output += "&#9;"; break;
        case '\n': output += "&#10;"; break;
        case '\r': output += "&#13;"; break;
        default:
            require(byte >= 32, "OME-TIFF text contains a forbidden XML control");
            output += text[i];
        }
    }
}

template<class Number>
void attribute(std::string& xml, const char* key, Number value) {
    std::array<char,48> spelling{};
    const auto converted = std::to_chars(spelling.data(),spelling.data()+spelling.size(),value);
    require(converted.ec == std::errc{}, "Cannot write OME-TIFF numeric attribute");
    xml += ' ';
    xml += key;
    xml += "=\"";
    xml.append(spelling.data(),converted.ptr);
    xml += '"';
}

std::string ome_xml(const Request& request,PixelType type,const PlaneGrid& grid,std::uint32_t ifds) {
    require(request.provenance_json.data && request.provenance_json.size >= 2 &&
            request.provenance_json.size <= 128u*1024, "OME-TIFF requires bounded provenance JSON");
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<OME xmlns=\"http://www.openmicroscopy.org/Schemas/OME/2016-06\" Creator=\"QuPathxx\">"
        "<Image ID=\"Image:0\"><Pixels ID=\"Pixels:0\" DimensionOrder=\"XYCZT\" "
        "Interleaved=\"false\" BigEndian=\"false\"";
    attribute(xml,"SizeZ",grid.z);
    attribute(xml,"SizeT",grid.time);
    xml += " Type=\"";
    xml += type.name;
    xml += '"';
    attribute(xml,"SizeX",request.width);
    attribute(xml,"SizeY",request.height);
    attribute(xml,"SizeC",request.channels);
    for (const auto axis : {std::pair{request.pitch_x,"PhysicalSizeX"}, std::pair{request.pitch_y,"PhysicalSizeY"}}) {
        require(std::isfinite(axis.first) && axis.first >= 0, "Invalid OME-TIFF pixel pitch");
        if (axis.first) attribute(xml,axis.second,axis.first); // OME's default unit is micrometres.
    }
    if(grid.pitch_z)attribute(xml,"PhysicalSizeZ",grid.pitch_z);
    if(grid.time_interval) {
        attribute(xml,"TimeIncrement",grid.time_interval);
        xml += " TimeIncrementUnit=\"s\"";
    }
    xml += '>';
    for (std::uint32_t channel = 0; channel < request.channels; ++channel) {
        const auto& name = request.channel_names[channel];
        xml += "<Channel ID=\"Channel:0:" + std::to_string(channel) + "\" SamplesPerPixel=\"1\"";
        if (name.size) {
            xml += " Name=\"";
            xml_text(xml,name,1024,request.cancel);
            xml += '"';
        }
        xml += "/>";
    }
    xml += "<TiffData IFD=\"0\"";
    attribute(xml,"PlaneCount",ifds);
    xml += "/>";
    if(grid.timepoints_seconds || grid.plane_times_seconds) {
        for(std::uint32_t t=0;t<grid.time;++t) {
            poll(request.cancel);
            for(std::uint32_t z=0;z<grid.z;++z)
                for(std::uint32_t c=0;c<request.channels;++c) {
                    if((c&31)==0)poll(request.cancel);
                    const auto index=(std::size_t(t)*grid.z+z)*request.channels+c;
                    const auto time=grid.plane_times_seconds?grid.plane_times_seconds[index]:grid.timepoints_seconds[t];
                    require(std::isfinite(time) && std::abs(time)<=std::numeric_limits<float>::max() &&
                            (time==0 || std::abs(time)>=std::numeric_limits<float>::denorm_min()),
                            "OME-TIFF DeltaT exceeds the finite OME-XML time range");
                    xml += "<Plane";
                    attribute(xml,"TheC",c);
                    attribute(xml,"TheZ",z);
                    attribute(xml,"TheT",t);
                    attribute(xml,"DeltaT",time);
                    xml += " DeltaTUnit=\"s\"/>";
                }
        }
    }
    xml += "</Pixels><AnnotationRef ID=\"Annotation:0\"/></Image>"
           "<StructuredAnnotations><CommentAnnotation ID=\"Annotation:0\" Namespace=\"qpx.raw-region\"><Value>";
    xml_text(xml,request.provenance_json,128u*1024,request.cancel);
    xml += "</Value></CommentAnnotation></StructuredAnnotations></OME>";
    require(xml.size()<=1024u*1024,"OME-TIFF output XML exceeds the 1 MiB native reader limit");
    return xml;
}

void little(std::vector<char>& bytes, std::uint64_t value, unsigned count) {
    for (unsigned i=0; i<count; ++i)
        bytes.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8*i))));
}

struct StoredLevel {
    std::uint64_t width,height,strip_bytes,stride,raster_offset;
};

struct Resolution {
    std::uint32_t numerator=1,denominator=1;
};

Resolution resolution(double pitch_um) {
    constexpr double limit=UINT32_MAX;
    constexpr double relative_tolerance=1e-8;
    const bool invert=pitch_um>10000;
    const double ratio=invert?pitch_um/10000:10000/pitch_um;
    require(ratio<=limit,
            "Plain TIFF pixel pitch exceeds the resolution field range");
    const auto denominator=static_cast<std::uint32_t>(std::floor(limit/ratio));
    const auto numerator=static_cast<std::uint32_t>(std::round(ratio*denominator));
    const double relative_pitch=invert?numerator/(ratio*denominator):ratio*denominator/numerator;
    require(std::abs(relative_pitch-1)<=relative_tolerance,
            "Plain TIFF cannot represent pixel pitch to the required precision");
    const auto factor=std::gcd(numerator,denominator);
    if (invert) return {denominator/factor,numerator/factor};
    return {numerator/factor,denominator/factor};
}

std::vector<char> header(const Request& request,PixelType type,const std::vector<StoredLevel>& levels,
                         std::uint64_t raster_bytes,const PlaneGrid& grid,std::uint32_t ifds,
                         std::string_view profile,const std::vector<std::uint16_t>& color_map) {
    const auto packed_channels=rgb_tiff?request.channels:1u;
    const bool straight_alpha=packed_channels==4;
    const auto xml = plain_tiff ? std::string{} : ome_xml(request,type,grid,ifds);
    std::array<Resolution,2> xy{};
    std::uint16_t resolution_unit=1;
    if (plain_tiff) {
        require(std::isfinite(request.pitch_x) && std::isfinite(request.pitch_y) &&
                request.pitch_x>=0 && request.pitch_y>=0,"Invalid plain TIFF pixel pitch");
        require((request.pitch_x==0)==(request.pitch_y==0),
                "Plain TIFF requires both pixel pitches or neither");
        if (request.pitch_x) {
            xy={resolution(request.pitch_x),resolution(request.pitch_y)};
            resolution_unit=3; // Centimetres.
        }
    }
    constexpr unsigned common_tags=11, tag_bytes=4+2*offset_bytes;
    constexpr unsigned header_bytes=bigtiff?16:8;
    const auto ifd_size = [](unsigned tags) {
        const auto length=entry_count_bytes+tags*tag_bytes+offset_bytes;
        return bigtiff?align_value(length):length;
    };
    const auto reduced_count=levels.size()-1;
    const auto primary_tags=common_tags+(reduced_count?1u:0u)+(plain_tiff?3u:0u)+
        rgb_tiff+straight_alpha+!profile.empty()+!color_map.empty();
    const auto primary_end=header_bytes+ifd_size(primary_tags+!plain_tiff)+(ifds-1)*ifd_size(primary_tags);
    const auto reduced_ifd_bytes=ifd_size(common_tags+1);
    const auto sub_offset=[&](std::size_t level,std::uint32_t plane) {
        return primary_end+((level-1)*ifds+plane)*reduced_ifd_bytes;
    };
    const auto table_offset=sub_offset(levels.size(),0);
    const auto aux_offset=table_offset+(reduced_count>1?ifds*reduced_count*offset_bytes:0);
    const auto xml_bytes = plain_tiff?0:xml.size()+1;
    constexpr unsigned rational_bytes=8;
    const auto short_array_bytes=packed_channels*2;
    const auto bits_offset=aux_offset+xy.size()*rational_bytes;
    const auto format_offset=bits_offset+short_array_bytes;
    const auto rgb_row_bytes=request.width*type.bytes*packed_channels;
    const auto rows_per_strip=rgb_tiff?std::min(request.height,std::max<std::uint64_t>(1,65536/rgb_row_bytes)):
        request.height;
    const auto strip_count=(request.height+rows_per_strip-1)/rows_per_strip;
    const auto strip_table=format_offset+short_array_bytes;
    const auto strip_counts=strip_table+strip_count*4;
    const auto strip_table_bytes=rgb_tiff && strip_count>1?strip_count*8:0;
    const auto profile_offset=aux_offset+xml_bytes+(plain_tiff?xy.size()*rational_bytes:0)+
                              (rgb_tiff?2*short_array_bytes+strip_table_bytes:0);
    const auto color_map_offset=profile_offset+profile.size();
    const auto prefix_bytes = align_value(color_map_offset+2*color_map.size());
    const auto total = prefix_bytes + raster_bytes;
    require(total <= request.max_output_bytes, "TIFF exceeds its output byte limit");
    std::vector<char> bytes{'I','I'};
    bytes.reserve(prefix_bytes);
    little(bytes,bigtiff?43:42,2);
    if(bigtiff) {little(bytes,offset_bytes,2);little(bytes,0,2);}
    little(bytes,header_bytes,offset_bytes);
    const auto tag = [&](std::uint16_t id, std::uint16_t kind, std::uint64_t count, std::uint64_t value) {
        little(bytes,id,2); little(bytes,kind,2); little(bytes,count,offset_bytes); little(bytes,value,offset_bytes);
    };
    for(std::size_t level=0;level<levels.size();++level) {
        const auto& raster=levels[level];
        for(std::uint32_t c=0;c<ifds;++c) {
            if((c&255)==0)poll(request.cancel);
            const bool description=!plain_tiff && level==0 && c==0;
            little(bytes,level?common_tags+1:primary_tags+description,entry_count_bytes);
            if(level)tag(254,4,1,1); // Reduced image.
            tag(256,4,1,raster.width);
            tag(257,4,1,raster.height);
            tag(258,3,packed_channels,rgb_tiff?bits_offset:8u*type.bytes);
            tag(259,3,1,1); // Uncompressed.
            tag(262,3,1,!color_map.empty()?3:(rgb_tiff?2:(white_is_zero_tiff?0:1)));
            if(description)tag(270,2,xml_bytes,aux_offset);
            tag(273,bigtiff?16:4,strip_count,rgb_tiff && strip_count>1?strip_table:
                prefix_bytes+raster.raster_offset+c*raster.stride);
            tag(274,3,1,1); // Top-left.
            tag(277,3,1,packed_channels);
            tag(278,4,1,rgb_tiff?rows_per_strip:raster.height);
            tag(279,bigtiff?16:4,strip_count,rgb_tiff && strip_count>1?strip_counts:raster.strip_bytes);
            if (plain_tiff) {
                tag(282,5,1,aux_offset);
                tag(283,5,1,aux_offset+rational_bytes);
                if(rgb_tiff)tag(284,3,1,1); // Contiguous samples per pixel.
                tag(296,3,1,resolution_unit);
            }
            if(!color_map.empty())tag(320,3,color_map.size(),color_map_offset);
            if(!level && reduced_count)tag(330,bigtiff?18:13,reduced_count,
                reduced_count==1?sub_offset(1,c):table_offset+c*reduced_count*offset_bytes);
            if(straight_alpha)tag(338,3,1,2); // ExtraSamples: unassociated alpha.
            tag(339,3,packed_channels,rgb_tiff?format_offset:type.format);
            if(!profile.empty())tag(34675,7,profile.size(),profile_offset);
            const auto end=bytes.size()+offset_bytes;
            const auto next=bigtiff?align_value(end):end;
            little(bytes,!level && c+1<ifds?next:0,offset_bytes);
            bytes.resize(next,0);
        }
    }
    if(reduced_count>1) {
        for(std::uint32_t c=0;c<ifds;++c) {
            if((c&255)==0)poll(request.cancel);
            for(std::size_t level=1;level<levels.size();++level)little(bytes,sub_offset(level,c),offset_bytes);
        }
    }
    if (plain_tiff) {
        for (const auto axis : xy) {
            little(bytes,axis.numerator,4);
            little(bytes,axis.denominator,4);
        }
    }
    if(rgb_tiff) {
        for(unsigned c=0;c<packed_channels;++c)little(bytes,8u*type.bytes,2);
        for(unsigned c=0;c<packed_channels;++c)little(bytes,type.format,2);
        if(strip_count>1) {
            for(std::uint64_t i=0;i<strip_count;++i) {
                if((i&255)==0)poll(request.cancel);
                little(bytes,prefix_bytes+i*rows_per_strip*rgb_row_bytes,4);
            }
            for(std::uint64_t i=0;i<strip_count;++i) {
                if((i&255)==0)poll(request.cancel);
                little(bytes,std::min(rows_per_strip,request.height-i*rows_per_strip)*rgb_row_bytes,4);
            }
        }
    }
    bytes.insert(bytes.end(),xml.begin(),xml.end());
    if(!profile.empty())bytes.insert(bytes.end(),profile.begin(),profile.end());
    for(const auto component:color_map)little(bytes,component,2);
    bytes.resize(prefix_bytes,0);
    return bytes;
}

template<class Read>
void encode_image(const Request* request,const PlaneGrid& grid,Read read,
                  const qpx_image_pyramid_level_v7* levels=nullptr,std::uint32_t level_count=1,
                  std::string_view profile={},const std::vector<std::uint16_t>& color_map={}) {
    require(request && request->struct_size==sizeof(*request) && !request->reserved &&
            request->sink && request->channel_names &&
            request->channels && request->channels<=64 && request->width &&
            request->width<=UINT32_MAX && request->height && request->height<=UINT32_MAX &&
            request->max_output_bytes && request->max_output_bytes<=maximum_bytes,
            "Invalid TIFF request");
    if constexpr(rgb_tiff) {
        if constexpr(rgba_tiff) {
            require(request->channels==4,"Straight-RGBA TIFF requires exactly four channels in RGBA order");
#ifdef QPX_TIFF_RGBA
            validate_rgba_provenance(*request);
#endif
        } else if(profile.empty()) {
            require(request->channels==3,"RGB TIFF requires exactly three channels in RGB order");
        } else {
            require(request->channels==3 || request->channels==4,"TIFF ICC requires complete RGB or straight RGBA");
        }
        require(request->sample_type==QPX_READER_UINT8 || request->sample_type==QPX_READER_UINT16,
                "RGB TIFF requires UInt8 or UInt16 samples");
        require(grid.z==1 && grid.time==1 && level_count==1,"RGB TIFF requires one Z/T plane and one level");
    } else if(plain_tiff) {
        require(request->channels==1,"Plain TIFF requires exactly one scalar channel");
        if(white_is_zero_tiff)
            require(request->sample_type==QPX_READER_UINT8 || request->sample_type==QPX_READER_UINT16,
                    "White-is-zero TIFF requires UInt8 or UInt16 samples");
    }
    poll(request->cancel);
    require(grid.z && grid.time && std::uint64_t(grid.z)*grid.time<=65534/request->channels &&
            std::isfinite(grid.pitch_z) && grid.pitch_z>=0 && std::isfinite(grid.time_interval) && grid.time_interval>=0,
            "OME-TIFF stack axes or IFD count exceed the selected profile");
    const auto packed_channels=rgb_tiff?request->channels:1u;
    const auto ifds=grid.z*grid.time*request->channels/packed_channels;
    const auto type = pixel_type(request->sample_type);
    const auto pixel_bytes=type.bytes*packed_channels;
    const qpx_image_pyramid_level_v7 single{request->width,request->height,1,0};
    if(!levels)levels=&single;
    require(level_count && level_count<=32 && std::uint64_t(ifds)*level_count<=131072,
            "OME-TIFF directory count exceeds the native reader limit");
    require(levels[0].downsample==1 && levels[0].width==request->width && levels[0].height==request->height,
            "OME-TIFF pyramid base differs from crop");
    std::vector<StoredLevel> layouts;
    std::uint64_t raster_bytes=0;
    for(std::uint32_t i=0;i<level_count;++i) {
        const auto& level=levels[i];
        require(!level.reserved && level.width && level.width<=UINT32_MAX && level.height && level.height<=UINT32_MAX,
                "Invalid OME-TIFF pyramid level");
        if(i)require(qpx::detail::tiff_pyramid_scale(request->width,request->height,level.width,level.height,
            levels[i-1].downsample)==level.downsample,"OME-TIFF pyramid crop would change the source scale");
        const auto available=(request->max_output_bytes-raster_bytes)/ifds;
        require(level.width*level.height<=available/pixel_bytes,"TIFF sample data exceeds the output limit");
        const auto strip_bytes=level.width*level.height*pixel_bytes;
        const auto stride=bigtiff?align_value(strip_bytes):strip_bytes;
        require(stride<=available,"OME-TIFF sample data exceeds the output limit");
        layouts.push_back({level.width,level.height,strip_bytes,stride,raster_bytes});
        raster_bytes+=stride*ifds;
    }
    const auto prefix = header(*request,type,layouts,raster_bytes,grid,ifds,profile,color_map);
    const auto emit = [&](const char* data,std::size_t count) {
        poll(request->cancel);
        const auto status=request->sink(request->context,data,count);
        if (status!=QPX_READER_OK) fail("OME-TIFF output sink refused",status);
    };
    for(std::size_t at=0;at<prefix.size();) {
        const auto count=std::min<std::size_t>(65536,prefix.size()-at);
        emit(prefix.data()+at,count);
        at+=count;
    }
    std::array<char,page_samples*8> page{};
    if constexpr(rgb_tiff) {
        // The callback delivers whole planes in order. Retain all but the last
        // plane, then interleave as its pages arrive.
        std::array<char,page_samples*4*2> interleaved{};
        const auto samples=request->width*request->height;
        const auto plane_bytes=samples*type.bytes;
        const auto buffered_channels=packed_channels-1;
        constexpr std::size_t color_buffer_limit=128u*1024*1024;
        require(plane_bytes<=color_buffer_limit/buffered_channels,"TIFF color plane buffers exceed 128 MiB");
        std::vector<char> earlier(static_cast<std::size_t>(buffered_channels*plane_bytes));
        for(unsigned channel=0;channel<buffered_channels;++channel) {
            for(std::uint64_t first=0;first<samples;) {
                poll(request->cancel);
                const auto count=std::min<std::uint64_t>(page_samples,samples-first);
                const auto status=read(0,0,0,channel,first,count,
                                       earlier.data()+channel*plane_bytes+first*type.bytes);
                if(status!=QPX_READER_OK)fail("TIFF RGB sample source refused",status);
                first+=count;
            }
        }
        for(std::uint64_t first=0;first<samples;) {
            poll(request->cancel);
            const auto count=std::min<std::uint64_t>(page_samples,samples-first);
            const auto status=read(0,0,0,buffered_channels,first,count,page.data());
            if(status!=QPX_READER_OK)fail("TIFF RGB sample source refused",status);
            std::array<const char*,4> planes{};
            for(unsigned channel=0;channel<buffered_channels;++channel)
                planes[channel]=earlier.data()+channel*plane_bytes+first*type.bytes;
            planes[buffered_channels]=page.data();
            for(std::size_t i=0;i<count;++i) {
                for(unsigned channel=0;channel<packed_channels;++channel)
                    std::memcpy(interleaved.data()+i*pixel_bytes+channel*type.bytes,
                                planes[channel]+i*type.bytes,type.bytes);
            }
            emit(interleaved.data(),std::size_t(count)*pixel_bytes);
            first+=count;
        }
    } else {
        constexpr std::array<char,7> padding{};
        for(std::uint32_t level=0;level<layouts.size();++level) {
            const auto& raster=layouts[level];
            const auto sample_count=raster.width*raster.height;
            for(std::uint32_t time=0;time<grid.time;++time)
                for(std::uint32_t z=0;z<grid.z;++z)
                    for(std::uint32_t channel=0;channel<request->channels;++channel) {
                        for(std::uint64_t first=0;first<sample_count;) {
                            poll(request->cancel);
                            const auto n=std::min<std::uint64_t>(page_samples,sample_count-first);
                            const auto status=read(level,time,z,channel,first,n,page.data());
                            if(status!=QPX_READER_OK)fail("OME-TIFF sample source refused",status);
                            emit(page.data(),std::size_t(n)*type.bytes);
                            first+=n;
                        }
                        if(raster.stride!=raster.strip_bytes)
                            emit(padding.data(),std::size_t(raster.stride-raster.strip_bytes));
                    }
        }
    }
}

#if QPX_TIFF_WRITER_ABI == 8
using WriterApi=qpx_image_file_pyramid_api_v8;
#define QPX_TIFF_ENTRY qpx_image_file_pyramid_entry_v8
void encode_pyramid(const qpx_image_file_pyramid_request_v8* pyramid,const double* plane_times,std::uint64_t count) {
    require(pyramid && pyramid->struct_size==sizeof(*pyramid) && pyramid->levels && pyramid->samples,
            "Invalid OME-TIFF pyramid request");
    const auto* request=&pyramid->file;
    require(request->struct_size==sizeof(*request) && !request->reserved,
            "Invalid OME-TIFF timed stack request");
    const auto& stack=request->stack;
    require(stack.struct_size==sizeof(stack) && !stack.reserved && !stack.samples && !stack.image.samples &&
            (!request->timepoints_seconds || stack.time_interval==0),"Invalid OME-TIFF file stack request");
    if(plane_times)require(!request->timepoints_seconds && !stack.time_interval && stack.image.channels &&
        std::uint64_t(stack.z_count)*stack.time_count<=65534/stack.image.channels &&
        count==std::uint64_t(stack.z_count)*stack.time_count*stack.image.channels,
        "Invalid OME-TIFF per-plane timestamp table");
    const PlaneGrid grid{stack.z_count,stack.time_count,stack.pitch_z,stack.time_interval,request->timepoints_seconds,plane_times};
    encode_image(&stack.image,grid,[&](auto level,auto t,auto z,auto c,auto first,auto count,char* bytes){
        return pyramid->samples(stack.image.context,level,t,z,c,first,count,bytes);
    },pyramid->levels,pyramid->level_count);
}
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_file_pyramid_request_v8* pyramid,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        encode_pyramid(pyramid,nullptr,0);
        return QPX_READER_OK;
    });
}

#elif QPX_TIFF_WRITER_ABI == 9
using WriterApi=qpx_image_color_api_v9;
#define QPX_TIFF_ENTRY qpx_image_color_entry_v9
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_color_request_v9* color,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(color && color->struct_size==sizeof(*color) &&
                (color->icc_layout==QPX_READER_ICC_RGB || color->icc_layout==QPX_READER_ICC_STRAIGHT_RGBA) &&
                color->image.channels==color->icc_layout &&
                color->image.samples && color->icc_profile && color->icc_profile_bytes>=132 &&
                color->icc_profile_bytes<=QPX_READER_ICC_MAX_BYTES,
                "TIFF ICC writer requires complete RGB or straight RGBA and a bounded ICC profile");
        const auto* bytes=color->icc_profile;
        const auto declared=(std::uint32_t(bytes[0])<<24)|(std::uint32_t(bytes[1])<<16)|
                            (std::uint32_t(bytes[2])<<8)|bytes[3];
        const std::string_view profile(reinterpret_cast<const char*>(bytes),std::size_t(color->icc_profile_bytes));
        require(declared==profile.size() && profile.substr(16,4)=="RGB " && profile.substr(36,4)=="acsp",
                "TIFF ICC writer requires an RGB ICC profile header");
        const auto& image=color->image;
        encode_image(&image,PlaneGrid{},[&](auto,auto,auto,auto c,auto first,auto count,char* out){
            return image.samples(image.context,c,first,count,out);
        },nullptr,1,profile);
        return QPX_READER_OK;
    });
}
#else
using WriterApi=qpx_image_writer_api_v1;
#define QPX_TIFF_ENTRY qpx_image_writer_entry_v1
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->samples,"Invalid OME-TIFF sample source");
        std::vector<std::uint16_t> color_map;
#ifdef QPX_TIFF_INDEXED
        require(request->sample_type==QPX_READER_UINT8,"Indexed TIFF requires UInt8 indices");
        color_map=read_color_map(*request);
#endif
        encode_image(request,PlaneGrid{},[&](auto,auto,auto,auto c,auto first,auto count,char* bytes){
            return request->samples(request->context,c,first,count,bytes);
        },nullptr,1,{},color_map);
        return QPX_READER_OK;
    });
}
#endif

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid OME-TIFF writer descriptor");
        out->abi_version=QPX_TIFF_WRITER_ABI;
        out->domain=QPX_FORMAT_IMAGE_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,QPX_TIFF_PROVIDER);
        fit=text(out->format_id,QPX_TIFF_FORMAT) && fit;
        fit=text(out->display_name,QPX_TIFF_DISPLAY) && fit;
        fit=text(out->version,QPX_TIFF_VERSION) && fit;
        fit=text(out->contract,QPX_TIFF_CONTRACT) && fit;
        fit=text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
QPX_TIFF_ENTRY(std::uint32_t abi,WriterApi* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid image writer table");
        if (abi!=QPX_TIFF_WRITER_ABI) return QPX_READER_UNSUPPORTED;
        *out={sizeof(*out),QPX_TIFF_WRITER_ABI,describe,encode};
        return QPX_READER_OK;
    });
}


#if QPX_TIFF_WRITER_ABI == 8
extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_file_plane_times_encode_v1(const qpx_image_file_plane_times_request_v1* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved && request->plane_times_seconds,
                "Invalid OME-TIFF per-plane time request");
        encode_pyramid(&request->pyramid,request->plane_times_seconds,request->plane_count);
        return QPX_READER_OK;
    });
}
#endif
