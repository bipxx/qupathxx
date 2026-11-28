// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/image_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#include "../../cpp/stored_zip_write.hpp"
#include "../../cpp/ngff_pyramid_scale.hpp"
#include <charconv>
#include <utility>

namespace {
using namespace qpx_binary;
namespace zip = qpx::detail::stored_zip;
using Request = qpx_image_writer_request_v1;
constexpr std::uint64_t default_bytes = 512ull * 1024 * 1024;
constexpr std::uint64_t stack_maximum_bytes = 8ull * 1024 * 1024 * 1024;
constexpr std::uint64_t page_samples = 8192;
constexpr std::uint64_t maximum_members = 65534;

struct PixelType {
    const char* name;
    std::size_t bytes;
};

PixelType pixel_type(std::uint32_t sample) {
    switch (sample) {
    case QPX_READER_UINT8: return {"uint8",1};
    case QPX_READER_INT8: return {"int8",1};
    case QPX_READER_UINT16: return {"uint16",2};
    case QPX_READER_INT16: return {"int16",2};
    case QPX_READER_UINT32: return {"uint32",4};
    case QPX_READER_INT32: return {"int32",4};
    case QPX_READER_UINT64: return {"uint64",8};
    case QPX_READER_INT64: return {"int64",8};
    case QPX_READER_FLOAT32: return {"float32",4};
    case QPX_READER_FLOAT64: return {"float64",8};
    default: fail("Unsupported OME-Zarr sample type",QPX_READER_UNSUPPORTED);
    }
}

void quoted(std::string& json, qpx_reader_string_v1 value, std::size_t limit,
            qpx_reader_cancel_v1 cancel) {
    require(value.size <= limit && (!value.size || value.data), "Invalid OME-Zarr text descriptor");
    const std::string_view text(value.data ? value.data : "",std::size_t(value.size));
    utf8(text,cancel,true);
    constexpr char hex[] = "0123456789abcdef";
    json += '"';
    for (std::size_t i=0; i<text.size(); ++i) {
        if ((i & 4095)==0) poll(cancel);
        const auto byte=static_cast<unsigned char>(text[i]);
        if (byte == '"' || byte == '\\') {
            json += '\\';
            json += text[i];
        } else if (byte < 32) {
            json += "\\u00";
            json += hex[byte >> 4];
            json += hex[byte & 15];
        } else {
            json += text[i];
        }
    }
    json += '"';
}

std::string decimal(double value) {
    std::array<char,48> spelling{};
    const auto converted=std::to_chars(spelling.data(),spelling.data()+spelling.size(),value);
    require(converted.ec == std::errc{}, "Cannot encode OME-Zarr coordinate");
    return {spelling.data(),converted.ptr};
}
std::string pitch(double value) {return value==0?"1":decimal(value);}

std::string group_metadata(const Request& request,const qpx_image_stack_request_v3* stack,const double* times,
                           std::uint64_t plane_time_count,const qpx_image_pyramid_level_v7* levels,std::uint32_t level_count,
                           const double* scales) {
    require(request.provenance_json.size>=2 &&
            std::isfinite(request.pitch_x) && request.pitch_x>=0 &&
            std::isfinite(request.pitch_y) && request.pitch_y>=0, "Invalid OME-Zarr provenance or calibration");
    std::string json=R"({"zarr_format":3,"node_type":"group","attributes":{"ome":{"version":"0.5","multiscales":[{"name":"Raw crop","axes":[)";
    if(stack) {
        json += R"({"name":"t","type":"time")";
        if(stack->time_interval>0)json += R"(,"unit":"second")";
        json += "},";
    }
    json += R"({"name":"c","type":"channel"})";
    if(stack) {
        json += R"(,{"name":"z","type":"space")";
        if(stack->pitch_z>0)json += R"(,"unit":"micrometer")";
        json += '}';
    }
    for (const auto axis : {std::pair{'y',request.pitch_y},std::pair{'x',request.pitch_x}}) {
        json += R"(,{"name":")";
        json += axis.first;
        json += R"(","type":"space")";
        if (axis.second>0) json += R"(,"unit":"micrometer")";
        json += '}';
    }
    json += R"(],"datasets":[)";
    for(std::uint32_t i=0;i<level_count;++i) {
        if(i)json += ',';
        json += R"({"path":")"+std::to_string(i)+R"(","coordinateTransformations":[{"type":"scale","scale":[)";
        if(stack)json += pitch(stack->time_interval)+',';
        json += "1,";
        if(stack)json += pitch(stack->pitch_z)+',';
        const auto factor=scales?scales[i]:double(levels[i].downsample);
        const auto px=request.pitch_x>0?request.pitch_x:1;
        const auto py=request.pitch_y>0?request.pitch_y:1;
        require(std::isfinite(px*factor) && std::isfinite(py*factor) && px*factor/px==factor,
                "OME-Zarr pyramid scale is outside the native reader lattice");
        json += decimal(py*factor)+','+decimal(px*factor)+"]}";
        if(i)json += R"(,{"type":"translation","translation":[0,0,0,)"+
                   decimal((factor-1)*0.5*py)+','+decimal((factor-1)*0.5*px)+"]}";
        json += "]}";
    }
    json += R"(]}]},"qpx_channel_names":[)";
    for (std::uint32_t c=0; c<request.channels; ++c) {
        if (c) json += ',';
        const auto name=request.channel_names[c];
        if (name.size) quoted(json,name,1024,request.cancel);
        else json += "null";
    }
    json += R"(],"qpx_raw_region":)";
    // This metadata stores the host's exact provenance bytes as a UTF-8 JSON string.
    quoted(json,request.provenance_json,128u*1024,request.cancel);
    if(times) {
        json += plane_time_count?R"(,"qpx_time_coordinates":{"version":2,"seconds":[)":
                                 R"(,"qpx_time_coordinates":{"version":1,"seconds":[)";
        const auto count=plane_time_count?plane_time_count:stack->time_count;
        for(std::uint64_t t=0;t<count;++t) {
            poll(request.cancel);
            require(std::isfinite(times[t]),"OME-Zarr explicit time coordinate must be finite");
            if(t)json += ',';
            json += decimal(times[t]==0?0:times[t]);
        }
        json += "]}";
    }
    json += "}}";
    require(json.size()<=1024u*1024,"OME-Zarr group metadata exceeds the 1 MiB member limit");
    return json;
}

std::string array_metadata(const Request& request, PixelType type, std::uint64_t rows, std::uint64_t columns,
                           const qpx_image_stack_request_v3* stack) {
    std::string json=R"({"zarr_format":3,"node_type":"array","shape":[)";
    if(stack)json += std::to_string(stack->time_count)+',';
    json += std::to_string(request.channels)+',';
    if(stack)json += std::to_string(stack->z_count)+',';
    json += std::to_string(request.height)+','+std::to_string(request.width);
    json += R"(],"data_type":")";
    json += type.name;
    json += R"(","chunk_grid":{"name":"regular","configuration":{"chunk_shape":[1,)";
    if(stack)json += "1,1,";
    json += std::to_string(rows)+','+std::to_string(columns);
    json += R"(]}},"chunk_key_encoding":{"name":"default","configuration":{"separator":"/"}},"fill_value":0,"codecs":[{"name":"bytes")";
    if (type.bytes>1) json += R"(,"configuration":{"endian":"little"})";
    json += stack?R"(}],"dimension_names":["t","c","z","y","x"],"attributes":{}})":
        R"(}],"dimension_names":["c","y","x"],"attributes":{}})";
    return json;
}

struct Archive {
    const Request& request;
    std::vector<std::string> names;
    std::vector<zip::Member> members;
    std::uint32_t bytes=0;

    Archive(const Request& value, std::size_t count):request(value) {
        names.reserve(count); // Member string_views remain valid until finish.
        members.reserve(count);
    }

    void write(std::string_view data) {
        poll(request.cancel);
        require(data.size()<=request.max_output_bytes-bytes,"OME-Zarr ZIP exceeds the output byte limit");
        const auto status=request.sink(request.context,data.data(),data.size());
        if (status!=QPX_READER_OK) fail("OME-Zarr output sink refused",status);
        bytes+=std::uint32_t(data.size());
    }

    template<class Header>
    void write_header(const Header& header) {
        write({header.data(),header.size()});
    }

    void add(std::string name,std::string_view data) {
        std::uint32_t crc=0xffffffffu;
        for (const unsigned char byte : data)
            crc=(crc>>8)^zip::crc_values[(crc^byte)&255];
        names.push_back(std::move(name));
        const auto& member=members.emplace_back(zip::Member{names.back(),bytes,std::uint32_t(data.size()),~crc});
        write_header(zip::local_header(member));
        write(member.name);
        write(data);
    }

    void finish() {
        const auto offset=bytes;
        for (const auto& member : members) {
            write_header(zip::central_header(member));
            write(member.name);
        }
        write_header(zip::end_record(unsigned(members.size()),offset,bytes-offset));
    }
};

template<class MakeOutput>
void encode_members(const Request* request,MakeOutput make_output,const qpx_image_pyramid_request_v7* pyramid=nullptr,
                    const double* plane_times=nullptr,std::uint64_t plane_time_count=0,const double* scales=nullptr) {
    const auto* stack=pyramid?&pyramid->directory.stack:nullptr;
    require(request && request->struct_size==sizeof(*request) && !request->reserved &&
            (stack?request->samples==nullptr:request->samples!=nullptr) && request->channel_names &&
            request->channels && request->channels<=64 && request->width && request->width<=UINT32_MAX &&
            request->height && request->height<=UINT32_MAX && request->max_output_bytes &&
            request->max_output_bytes<=(stack?stack_maximum_bytes:default_bytes),"Invalid OME-Zarr writer request");
    poll(request->cancel);
    const auto type=pixel_type(request->sample_type);
    constexpr std::uint64_t member_bytes=1024u*1024;
    const auto chunk_samples=stack && request->max_output_bytes>default_bytes?member_bytes/type.bytes:page_samples;
    const auto times=stack?stack->time_count:1u, depth=stack?stack->z_count:1u;
    const auto planes=std::uint64_t(times)*depth;
    const qpx_image_pyramid_level_v7 single{request->width,request->height,1,0};
    const auto* levels=pyramid?pyramid->levels:&single;
    const auto level_count=pyramid?pyramid->level_count:1u;
    const auto* timestamps=plane_times?plane_times:pyramid?pyramid->directory.timepoints_seconds:nullptr;
    const auto group=group_metadata(*request,stack,timestamps,plane_time_count,levels,level_count,scales);
    struct Layout {std::uint64_t rows,columns,row_chunks,column_chunks;std::size_t chunk_bytes;std::string metadata;};
    std::vector<Layout> layouts;
    std::uint64_t members=1+level_count,bytes=group.size();
    for(std::uint32_t i=0;i<level_count;++i) {
        const auto& level=levels[i];
        const auto columns=std::min(level.width,chunk_samples);
        // Keep each chunk contiguous in the writer callback's row-major order.
        const auto rows=std::min(level.height,chunk_samples/columns);
        const auto column_chunks=(level.width+columns-1)/columns;
        const auto row_chunks=(level.height+rows-1)/rows;
        require(column_chunks*row_chunks<=(maximum_members-members)/request->channels/planes,
                "OME-Zarr output exceeds its member limit");
        const auto chunks=column_chunks*row_chunks*request->channels*planes;
        const auto chunk_bytes=std::size_t(rows*columns)*type.bytes;
        auto array_request=*request;
        array_request.width=level.width;array_request.height=level.height;
        auto metadata=array_metadata(array_request,type,rows,columns,stack);
        bytes+=metadata.size();
        require(bytes<=request->max_output_bytes && chunks<=(request->max_output_bytes-bytes)/chunk_bytes,
                "OME-Zarr chunks and metadata exceed the output byte limit");
        bytes+=chunks*chunk_bytes;
        members+=chunks;
        layouts.push_back({rows,columns,row_chunks,column_chunks,chunk_bytes,std::move(metadata)});
    }
    auto output=make_output(std::size_t(members));
    output.add("zarr.json",group);
    for(std::uint32_t i=0;i<level_count;++i) {
        const auto& level=levels[i];
        const auto& layout=layouts[i];
        const auto path=std::to_string(i);
        output.add(path+"/zarr.json",layout.metadata);
        std::vector<char> chunk(layout.chunk_bytes);
        for(std::uint32_t t=0;t<times;++t)
            for(std::uint32_t z=0;z<depth;++z)
                for(std::uint32_t c=0;c<request->channels;++c) {
                    const auto prefix=stack?path+"/c/"+std::to_string(t)+'/'+std::to_string(c)+'/'+std::to_string(z)+'/':
                        "0/c/"+std::to_string(c)+'/';
                    for(std::uint64_t y=0;y<layout.row_chunks;++y)
                        for(std::uint64_t x=0;x<layout.column_chunks;++x) {
                            poll(request->cancel);
                            const auto first_row=y*layout.rows, first_col=x*layout.columns;
                            const auto actual=std::min(layout.rows,level.height-first_row)*
                                              std::min(layout.columns,level.width-first_col);
                            const auto first=first_row*level.width+first_col;
                            for(std::uint64_t read=0;read<actual;) {
                                const auto count=std::min(page_samples,actual-read);
                                auto* samples=chunk.data()+read*type.bytes;
                                const auto status=pyramid?pyramid->samples(request->context,i,t,z,c,first+read,count,samples):
                                    request->samples(request->context,c,first+read,count,samples);
                                if(status!=QPX_READER_OK)fail("OME-Zarr sample source refused",status);
                                read+=count;
                            }
                            std::fill(chunk.data()+actual*type.bytes,chunk.data()+chunk.size(),char{0});
                            output.add(prefix+std::to_string(y)+'/'+std::to_string(x),{chunk.data(),chunk.size()});
                        }
                }
    }
    output.finish();
}

#if QPX_ZARR_WRITER_ABI >= 2
struct Directory {
    const qpx_image_directory_request_v2& request;
    void add(std::string_view key,std::string_view bytes) {
        poll(request.image.cancel);
        const auto status=request.member(request.image.context,{key.data(),key.size()},bytes.data(),bytes.size());
        if(status!=QPX_READER_OK)fail("OME-Zarr directory member sink refused",status);
    }
    void finish() {}
};
#if QPX_ZARR_WRITER_ABI == 7
void encode_pyramid(const qpx_image_pyramid_request_v7* pyramid,const double* plane_times,std::uint64_t count,
                    const double* scales=nullptr) {
    require(pyramid && pyramid->struct_size==sizeof(*pyramid) && pyramid->levels && pyramid->samples &&
            pyramid->level_count && pyramid->level_count<=32,"Invalid OME-Zarr pyramid request");
    const auto* timed=&pyramid->directory;
    require(timed->struct_size==sizeof(*timed) && !timed->reserved,"Invalid timed OME-Zarr stack request");
    const auto* request=&timed->stack;
    require(request->struct_size==sizeof(*request) && !request->reserved && !request->samples &&
            request->z_count && request->time_count && request->time_count<=65534 &&
            (!timed->timepoints_seconds || request->time_interval==0) &&
            std::isfinite(request->pitch_z) && request->pitch_z>=0 &&
            std::isfinite(request->time_interval) && request->time_interval>=0 &&
            request->directory.struct_size==sizeof(request->directory) && !request->directory.reserved &&
            request->directory.member && !request->directory.image.sink,"Invalid OME-Zarr stack request");
    const auto& base=pyramid->levels[0];
    require(base.downsample==1 && (!scales || scales[0]==1) && base.width==request->directory.image.width &&
            base.height==request->directory.image.height,"OME-Zarr pyramid base differs from crop");
    double previous=0;
    for(std::uint32_t i=0;i<pyramid->level_count;++i) {
        const auto& level=pyramid->levels[i];
        const auto scale=scales?scales[i]:double(level.downsample);
        const auto factor=qpx::detail::NgffPyramidScale::from_double(scale);
        require(!level.reserved && level.width && level.height && scale>previous && factor &&
                level.downsample==(factor->denominator==1?std::uint32_t(factor->numerator):0),
                "Invalid OME-Zarr pyramid level");
        require(base.width<=UINT32_MAX && base.height<=UINT32_MAX &&
                factor->matches_extent(base.width,level.width) && factor->matches_extent(base.height,level.height),
                "OME-Zarr pyramid dimensions differ from its lattice");
        previous=scale;
    }
    if(plane_times)require(!timed->timepoints_seconds && !request->time_interval && request->directory.image.channels &&
        std::uint64_t(request->z_count)*request->time_count<=65534/request->directory.image.channels &&
        count==std::uint64_t(request->z_count)*request->time_count*request->directory.image.channels,
        "Invalid OME-Zarr per-plane timestamp table");
    encode_members(&request->directory.image,[&](std::size_t){return Directory{request->directory};},pyramid,plane_times,count,scales);
}
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_pyramid_request_v7* pyramid,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        encode_pyramid(pyramid,nullptr,0);
        return QPX_READER_OK;
    });
}
#else
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_directory_request_v2* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved &&
                request->member && !request->image.sink,"Invalid OME-Zarr directory request");
        encode_members(&request->image,[&](std::size_t){return Directory{*request};});
        return QPX_READER_OK;
    });
}
#endif
#else
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->sink,"Invalid OME-Zarr archive sink");
        encode_members(request,[&](std::size_t count){return Archive(*request,count);});
        return QPX_READER_OK;
    });
}
#endif

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid OME-Zarr writer descriptor");
        out->abi_version=QPX_ZARR_WRITER_ABI;
        out->domain=QPX_FORMAT_IMAGE_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,QPX_ZARR_PROVIDER);
        fit=text(out->format_id,QPX_ZARR_FORMAT) && fit;
        fit=text(out->display_name,QPX_ZARR_DISPLAY_NAME) && fit;
        fit=text(out->version,QPX_ZARR_VERSION) && fit;
        fit=text(out->contract,QPX_ZARR_CONTRACT) && fit;
        fit=text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

#if QPX_ZARR_WRITER_ABI == 7
#define QPX_ZARR_ENTRY qpx_image_pyramid_entry_v7
using ZarrWriterApi=qpx_image_pyramid_api_v7;
#elif QPX_ZARR_WRITER_ABI == 2
#define QPX_ZARR_ENTRY qpx_image_directory_entry_v2
using ZarrWriterApi=qpx_image_directory_api_v2;
#else
#define QPX_ZARR_ENTRY qpx_image_writer_entry_v1
using ZarrWriterApi=qpx_image_writer_api_v1;
#endif
extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
QPX_ZARR_ENTRY(std::uint32_t abi,ZarrWriterApi* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid image writer table");
        if (abi!=QPX_ZARR_WRITER_ABI) return QPX_READER_UNSUPPORTED;
        *out={sizeof(*out),QPX_ZARR_WRITER_ABI,describe,encode};
        return QPX_READER_OK;
    });
}

#if QPX_ZARR_WRITER_ABI == 7
extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_directory_plane_times_encode_v1(const qpx_image_directory_plane_times_request_v1* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved && request->plane_times_seconds,
                "Invalid OME-Zarr per-plane time request");
        encode_pyramid(&request->pyramid,request->plane_times_seconds,request->plane_count);
        return QPX_READER_OK;
    });
}
extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_directory_scaled_pyramid_encode_v1(const qpx_image_directory_scaled_pyramid_request_v1* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved && request->scales &&
                (request->plane_times_seconds || !request->plane_count),"Invalid OME-Zarr scaled pyramid request");
        encode_pyramid(&request->pyramid,request->plane_times_seconds,request->plane_count,request->scales);
        return QPX_READER_OK;
    });
}
#endif
