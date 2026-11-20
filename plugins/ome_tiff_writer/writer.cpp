// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/image_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#include <array>
#include <charconv>
#include <limits>

namespace {
using namespace qpx_binary;
using Request = qpx_image_writer_request_v1;
#ifdef QPX_TIFF_BIGTIFF
constexpr bool bigtiff=true;
#else
constexpr bool bigtiff=false;
#endif
constexpr std::uint64_t maximum_bytes = (bigtiff?8192ull:512ull) * 1024 * 1024;
constexpr std::size_t page_samples = 8192;
constexpr unsigned offset_bytes=bigtiff?8:4;
constexpr unsigned entry_count_bytes=bigtiff?8:2;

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
};

PixelType pixel_type(std::uint32_t sample) {
    switch (sample) {
    case QPX_READER_UINT8: return {"uint8",1,1};
    case QPX_READER_INT8: return {"int8",1,2};
    case QPX_READER_UINT16: return {"uint16",2,1};
    case QPX_READER_INT16: return {"int16",2,2};
    case QPX_READER_UINT32: return {"uint32",4,1};
    case QPX_READER_INT32: return {"int32",4,2};
    case QPX_READER_FLOAT32: return {"float",4,3};
    case QPX_READER_FLOAT64: return {"double",8,3};
    default: fail("OME-TIFF has no selected encoding for this sample type",QPX_READER_UNSUPPORTED);
    }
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
    if(grid.timepoints_seconds) {
        for(std::uint32_t t=0;t<grid.time;++t) {
            poll(request.cancel);
            const auto time=grid.timepoints_seconds[t];
            require(std::isfinite(time) && std::abs(time)<=std::numeric_limits<float>::max() &&
                    (time==0 || std::abs(time)>=std::numeric_limits<float>::denorm_min()),
                    "OME-TIFF DeltaT exceeds the finite OME-XML time range");
            for(std::uint32_t z=0;z<grid.z;++z)
                for(std::uint32_t c=0;c<request.channels;++c) {
                    if((c&31)==0)poll(request.cancel);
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

std::vector<char> header(const Request& request,PixelType type,std::uint64_t plane_bytes,std::uint64_t stride,
                         const PlaneGrid& grid,std::uint32_t ifds) {
    const auto xml = ome_xml(request,type,grid,ifds);
    constexpr unsigned common_tags=11, tag_bytes=4+2*offset_bytes;
    constexpr unsigned header_bytes=bigtiff?16:8;
    const auto ifd_size = [](unsigned tags) {
        const auto length=entry_count_bytes+tags*tag_bytes+offset_bytes;
        return bigtiff?align_value(length):length;
    };
    const auto xml_offset = header_bytes + ifd_size(common_tags+1) + (ifds-1)*ifd_size(common_tags);
    const auto xml_bytes = xml.size()+1;
    const auto prefix_bytes = align_value(xml_offset+xml_bytes);
    const auto total = prefix_bytes + stride*ifds;
    require(total <= request.max_output_bytes, "OME-TIFF exceeds its output byte limit");
    std::vector<char> bytes{'I','I'};
    bytes.reserve(prefix_bytes);
    little(bytes,bigtiff?43:42,2);
    if(bigtiff) {little(bytes,offset_bytes,2);little(bytes,0,2);}
    little(bytes,header_bytes,offset_bytes);
    const auto tag = [&](std::uint16_t id, std::uint16_t kind, std::uint64_t count, std::uint64_t value) {
        little(bytes,id,2); little(bytes,kind,2); little(bytes,count,offset_bytes); little(bytes,value,offset_bytes);
    };
    for (std::uint32_t c = 0; c<ifds; ++c) {
        if((c&255)==0)poll(request.cancel);
        little(bytes, common_tags + (c==0 ? 1u : 0u), entry_count_bytes);
        tag(256,4,1,std::uint32_t(request.width));
        tag(257,4,1,std::uint32_t(request.height));
        tag(258,3,1,8u*type.bytes);
        tag(259,3,1,1); // Uncompressed.
        tag(262,3,1,1); // Min-is-black single-channel plane.
        if (c==0) tag(270,2,xml_bytes,xml_offset);
        tag(273,bigtiff?16:4,1,prefix_bytes+c*stride);
        tag(274,3,1,1); // Top-left.
        tag(277,3,1,1);
        tag(278,4,1,std::uint32_t(request.height));
        tag(279,bigtiff?16:4,1,plane_bytes);
        tag(339,3,1,type.format);
        const auto end = bytes.size()+offset_bytes;
        const auto next = bigtiff?align_value(end):end;
        little(bytes,c+1 < ifds ? next : 0,offset_bytes);
        bytes.resize(next,0);
    }
    bytes.insert(bytes.end(),xml.begin(),xml.end());
    bytes.resize(prefix_bytes,0);
    return bytes;
}

template<class Read>
void encode_image(const Request* request,const PlaneGrid& grid,Read read) {
    require(request && request->struct_size==sizeof(*request) && !request->reserved &&
            request->sink && request->channel_names &&
            request->channels && request->channels<=64 && request->width &&
            request->width<=UINT32_MAX && request->height && request->height<=UINT32_MAX &&
            request->max_output_bytes && request->max_output_bytes<=maximum_bytes,
            "Invalid OME-TIFF request");
    poll(request->cancel);
    require(grid.z && grid.time && std::uint64_t(grid.z)*grid.time<=65534/request->channels &&
            std::isfinite(grid.pitch_z) && grid.pitch_z>=0 && std::isfinite(grid.time_interval) && grid.time_interval>=0,
            "OME-TIFF stack axes or IFD count exceed the selected profile");
    const auto ifds=grid.z*grid.time*request->channels;
    const auto type = pixel_type(request->sample_type);
    const auto sample_count = request->width*request->height;
    require(sample_count <= request->max_output_bytes/type.bytes/ifds,
            "OME-TIFF sample data exceeds the output limit");
    const auto plane_bytes=sample_count*type.bytes;
    const auto stride=bigtiff?align_value(plane_bytes):plane_bytes;
    const auto prefix = header(*request,type,plane_bytes,stride,grid,ifds);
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
    constexpr std::array<char,7> padding{};
    for(std::uint32_t time=0;time<grid.time;++time)
        for(std::uint32_t z=0;z<grid.z;++z)
            for(std::uint32_t channel=0;channel<request->channels;++channel) {
                for(std::uint64_t first=0;first<sample_count;) {
                    poll(request->cancel);
                    const auto n=std::min<std::uint64_t>(page_samples,sample_count-first);
                    const auto status=read(time,z,channel,first,n,page.data());
                    if(status!=QPX_READER_OK)fail("OME-TIFF sample source refused",status);
                    emit(page.data(),std::size_t(n)*type.bytes);
                    first+=n;
                }
                if(stride!=plane_bytes)emit(padding.data(),std::size_t(stride-plane_bytes));
            }
}

#if QPX_TIFF_WRITER_ABI == 5
using WriterApi=qpx_image_timed_stack_api_v5;
#define QPX_TIFF_ENTRY qpx_image_timed_stack_entry_v5
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_timed_stack_request_v5* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved,
                "Invalid OME-TIFF timed stack request");
        const auto& stack=request->stack;
        require(stack.struct_size==sizeof(stack) && !stack.reserved && stack.samples && !stack.image.samples &&
                (!request->timepoints_seconds || stack.time_interval==0),"Invalid OME-TIFF file stack request");
        const PlaneGrid grid{stack.z_count,stack.time_count,stack.pitch_z,stack.time_interval,request->timepoints_seconds};
        encode_image(&stack.image,grid,[&](auto t,auto z,auto c,auto first,auto count,char* bytes){
            return stack.samples(stack.image.context,t,z,c,first,count,bytes);
        });
        return QPX_READER_OK;
    });
}
#else
using WriterApi=qpx_image_writer_api_v1;
#define QPX_TIFF_ENTRY qpx_image_writer_entry_v1
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->samples,"Invalid OME-TIFF sample source");
        encode_image(request,PlaneGrid{},[&](auto,auto,auto c,auto first,auto count,char* bytes){
            return request->samples(request->context,c,first,count,bytes);
        });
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
