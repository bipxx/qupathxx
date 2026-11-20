// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/image_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#include <array>
#include <charconv>

namespace {
using namespace qpx_binary;
using Request = qpx_image_writer_request_v1;
constexpr std::uint32_t maximum_bytes = 512u * 1024 * 1024;
constexpr std::size_t page_samples = 8192;

struct PixelType {
    const char* name;
    std::uint16_t bytes, format;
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

std::string ome_xml(const Request& request, PixelType type) {
    require(request.provenance_json.data && request.provenance_json.size >= 2 &&
            request.provenance_json.size <= 128u*1024, "OME-TIFF requires bounded provenance JSON");
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<OME xmlns=\"http://www.openmicroscopy.org/Schemas/OME/2016-06\" Creator=\"QuPathxx\">"
        "<Image ID=\"Image:0\"><Pixels ID=\"Pixels:0\" DimensionOrder=\"XYCZT\" "
        "Interleaved=\"false\" BigEndian=\"false\" SizeZ=\"1\" SizeT=\"1\" Type=\"";
    xml += type.name;
    xml += '"';
    attribute(xml,"SizeX",request.width);
    attribute(xml,"SizeY",request.height);
    attribute(xml,"SizeC",request.channels);
    for (const auto axis : {std::pair{request.pitch_x,"PhysicalSizeX"}, std::pair{request.pitch_y,"PhysicalSizeY"}}) {
        require(std::isfinite(axis.first) && axis.first >= 0, "Invalid OME-TIFF pixel pitch");
        if (axis.first) attribute(xml,axis.second,axis.first); // OME's default unit is micrometres.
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
    attribute(xml,"PlaneCount",request.channels);
    xml += "/></Pixels><AnnotationRef ID=\"Annotation:0\"/></Image>"
           "<StructuredAnnotations><CommentAnnotation ID=\"Annotation:0\" Namespace=\"qpx.raw-region\"><Value>";
    xml_text(xml,request.provenance_json,128u*1024,request.cancel);
    xml += "</Value></CommentAnnotation></StructuredAnnotations></OME>";
    return xml;
}

void little(std::vector<char>& bytes, std::uint32_t value, unsigned count) {
    for (unsigned i=0; i<count; ++i)
        bytes.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8*i))));
}

std::vector<char> header(const Request& request, PixelType type, std::uint32_t plane_bytes) {
    const auto xml = ome_xml(request,type);
    constexpr std::uint32_t common_tags=11, ifd_bytes=2+common_tags*12+4;
    const auto xml_offset = 8 + request.channels*ifd_bytes + 12;
    const auto xml_bytes = std::uint32_t(xml.size()+1);
    const auto prefix_bytes = (xml_offset + xml_bytes + 7u)&~7u;
    const auto total = std::uint64_t(prefix_bytes) + std::uint64_t(plane_bytes)*request.channels;
    require(total <= request.max_output_bytes, "OME-TIFF exceeds its output byte limit");
    std::vector<char> bytes{'I','I'};
    bytes.reserve(prefix_bytes);
    little(bytes,42,2); little(bytes,8,4);
    const auto tag = [&](std::uint16_t id, std::uint16_t kind, std::uint32_t count, std::uint32_t value) {
        little(bytes,id,2); little(bytes,kind,2); little(bytes,count,4); little(bytes,value,4);
    };
    for (std::uint32_t c = 0; c<request.channels; ++c) {
        little(bytes, common_tags + (c==0 ? 1u : 0u), 2);
        tag(256,4,1,std::uint32_t(request.width));
        tag(257,4,1,std::uint32_t(request.height));
        tag(258,3,1,8u*type.bytes);
        tag(259,3,1,1); // Uncompressed.
        tag(262,3,1,1); // Min-is-black single-channel plane.
        if (c==0) tag(270,2,xml_bytes,xml_offset);
        tag(273,4,1,prefix_bytes+c*plane_bytes);
        tag(274,3,1,1); // Top-left.
        tag(277,3,1,1);
        tag(278,4,1,std::uint32_t(request.height));
        tag(279,4,1,plane_bytes);
        tag(339,3,1,type.format);
        const auto next = std::uint32_t(bytes.size()+4);
        little(bytes,c+1 < request.channels ? next : 0,4);
    }
    bytes.insert(bytes.end(),xml.begin(),xml.end());
    bytes.resize(prefix_bytes,0);
    return bytes;
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved &&
                request->samples && request->sink && request->channel_names &&
                request->channels && request->channels<=64 && request->width &&
                request->width<=UINT32_MAX && request->height && request->height<=UINT32_MAX &&
                request->max_output_bytes && request->max_output_bytes<=maximum_bytes,
                "Invalid OME-TIFF request");
        poll(request->cancel);
        const auto type = pixel_type(request->sample_type);
        const auto sample_count = request->width*request->height;
        require(sample_count <= request->max_output_bytes/type.bytes/request->channels,
                "OME-TIFF sample data exceeds the output limit");
        const auto prefix = header(*request,type,std::uint32_t(sample_count*type.bytes));
        const auto emit = [&](const char* data,std::size_t count) {
            poll(request->cancel);
            const auto status=request->sink(request->context,data,count);
            if (status!=QPX_READER_OK) fail("OME-TIFF output sink refused",status);
        };
        emit(prefix.data(),prefix.size());
        std::array<char,page_samples*8> page{};
        for (std::uint32_t channel=0; channel<request->channels; ++channel)
            for (std::uint64_t first=0; first<sample_count;) {
                poll(request->cancel);
                const auto n=std::min<std::uint64_t>(page_samples,sample_count-first);
                const auto status=request->samples(request->context,channel,first,n,page.data());
                if (status!=QPX_READER_OK) fail("OME-TIFF sample source refused",status);
                emit(page.data(),std::size_t(n)*type.bytes);
                first+=n;
            }
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid OME-TIFF writer descriptor");
        out->abi_version=QPX_IMAGE_WRITER_ABI_V1;
        out->domain=QPX_FORMAT_IMAGE_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,"org.qupathxx.ome-tiff-writer");
        fit=text(out->format_id,"ome-tiff") && fit;
        fit=text(out->display_name,"OME-TIFF raw region writer") && fit;
        fit=text(out->version,"1.0.0") && fit;
        fit=text(out->contract,"ome-tiff-2016-06-planar-raw/1") && fit;
        fit=text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_writer_entry_v1(std::uint32_t abi,qpx_image_writer_api_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid image writer table");
        if (abi!=QPX_IMAGE_WRITER_ABI_V1) return QPX_READER_UNSUPPORTED;
        *out={sizeof(*out),QPX_IMAGE_WRITER_ABI_V1,describe,encode};
        return QPX_READER_OK;
    });
}
