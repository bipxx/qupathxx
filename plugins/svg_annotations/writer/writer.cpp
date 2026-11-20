// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/annotation_writer_plugin.h>
#include "../../format-common/reader_input.hpp"
#include <array>
#include <charconv>
#include <set>

namespace {
using namespace qpx_binary;
using Request=qpx_annotation_writer_request_v2;
using Shape=qpx_annotation_writer_shape_v1;
constexpr std::uint64_t max_nodes=100000, max_vertices=65000, max_points=1000000;
constexpr std::uint64_t max_bytes=16u*1024*1024;

struct Geometry {
    const char* element;
    std::uint64_t min_points,max_points;
};

Geometry geometry(std::uint32_t shape) {
    switch(shape) {
    case QPX_WRITER_RECTANGLE:return {"rect",2,2};
    case QPX_WRITER_ELLIPSE:return {"ellipse",2,2};
    case QPX_WRITER_LINE:return {"line",2,2};
    case QPX_WRITER_POLYLINE:return {"polyline",2,max_vertices};
    case QPX_WRITER_POLYGON:return {"polygon",3,max_vertices};
    default:fail("SVG writer cannot represent this annotation geometry",QPX_READER_UNSUPPORTED);
    }
}

class Xml {
    const qpx_annotation_writer_request_v1& request_;
    const std::uint64_t limit_;
    std::string buffer_;
    std::uint64_t written_=0;
public:
    explicit Xml(const qpx_annotation_writer_request_v1& request)
        :request_(request),limit_(std::min(request.max_output_bytes,max_bytes)){buffer_.reserve(4096);}
    std::uint64_t bytes()const{return written_;}
    void flush() {
        if(buffer_.empty())return;
        poll(request_.cancel);
        const auto status=request_.sink(request_.sink_context,buffer_.data(),buffer_.size());
        if(status!=QPX_READER_OK)fail("SVG output sink refused",status);
        buffer_.clear();
    }
    void append(std::string_view value) {
        require(value.size()<=limit_-written_,"SVG output exceeds the byte limit");
        written_+=value.size();
        while(!value.empty()) {
            const auto take=std::min(value.size(),4096-buffer_.size());
            buffer_.append(value.data(),take);
            value.remove_prefix(take);
            if(buffer_.size()==4096)flush();
        }
    }
    template<class T> void number(T value) {
        std::array<char,48> bytes{};
        const auto result=std::to_chars(bytes.data(),bytes.data()+bytes.size(),value);
        require(result.ec==std::errc{},"Cannot encode SVG coordinate");
        append({bytes.data(),std::size_t(result.ptr-bytes.data())});
    }
    template<class T> void attribute(std::string_view key,T value) {
        append(" ");append(key);append("=\"");number(value);append("\"");
    }
};

void title(Xml& xml,qpx_reader_string_v1 name,qpx_reader_cancel_v1 cancel) {
    if(!name.size)return;
    const std::string_view value(name.data,std::size_t(name.size));
    utf8(value,cancel,true);
    constexpr std::string_view whitespace=" \t\r\n";
    require(whitespace.find(value.front())==whitespace.npos && whitespace.find(value.back())==whitespace.npos &&
            value.find("\xef\xbf\xbe")==value.npos && value.find("\xef\xbf\xbf")==value.npos,
            "SVG cannot preserve this annotation title exactly");
    xml.append("<title>");
    for(const char& byte:value) {
        switch(byte) {
        case '&':xml.append("&amp;");break;
        case '<':xml.append("&lt;");break;
        case '>':xml.append("&gt;");break;
        case '\t':xml.append("&#9;");break;
        case '\n':xml.append("&#10;");break;
        case '\r':xml.append("&#13;");break;
        default:
            require(static_cast<unsigned char>(byte)>=32,"Forbidden SVG title control character");
            xml.append({&byte,1});
        }
    }
    xml.append("</title>");
}

void emit_shape(Xml& xml,const Request& request,const Shape& shape,Geometry wire) {
    const auto* xy=shape.xy;
    const auto width=double(request.canvas_width),height=double(request.canvas_height);
    const auto point=[&](double x,double y) {
        require(std::isfinite(x) && std::isfinite(y) && !std::signbit(x) && !std::signbit(y) &&
                x<=width && y<=height,"SVG geometry lies outside the canvas or cannot round-trip");
    };
    xml.append("<");xml.append(wire.element);xml.append(" id=\"qpx-");xml.number(shape.id);
    xml.append("\" fill=\"none\" stroke=\"#");
    constexpr char hex[]="0123456789abcdef";
    for(int shift=20;shift>=0;shift-=4)xml.append({hex+((shape.rgb>>shift)&15),1});
    xml.append("\"");
    if(shape.kind==QPX_WRITER_RECTANGLE || shape.kind==QPX_WRITER_ELLIPSE) {
        const bool ellipse=shape.kind==QPX_WRITER_ELLIPSE;
        const auto x0=ellipse?xy[0]-xy[2]:xy[0],y0=ellipse?xy[1]-xy[3]:xy[1];
        const auto x1=xy[0]+xy[2],y1=xy[1]+xy[3];
        point(x0,y0);point(x1,y1);
        require(x1>x0 && y1>y0 && x1-x0==(ellipse?2*xy[2]:xy[2]) &&
                y1-y0==(ellipse?2*xy[3]:xy[3]),"SVG bounds cannot round-trip exactly");
        xml.attribute(ellipse?"cx":"x",xy[0]);xml.attribute(ellipse?"cy":"y",xy[1]);
        xml.attribute(ellipse?"rx":"width",xy[2]);xml.attribute(ellipse?"ry":"height",xy[3]);
    } else if(shape.kind==QPX_WRITER_LINE) {
        point(xy[0],xy[1]);point(xy[2],xy[3]);
        xml.attribute("x1",xy[0]);xml.attribute("y1",xy[1]);
        xml.attribute("x2",xy[2]);xml.attribute("y2",xy[3]);
    } else {
        if(shape.kind==QPX_WRITER_POLYGON) {
            const auto last=2*(shape.points-1);
            require(xy[0]!=xy[last] || xy[1]!=xy[last+1],"SVG polygon expects an unclosed shell");
        }
        xml.append(" points=\"");
        const auto start=xml.bytes();
        for(std::uint64_t i=0;i<shape.points;++i) {
            if(!(i%1024))poll(request.vectors.cancel);
            if(i)xml.append(" ");
            point(xy[2*i],xy[2*i+1]);
            xml.number(xy[2*i]);xml.append(",");xml.number(xy[2*i+1]);
            require(xml.bytes()-start<=1024*1024,"SVG points attribute exceeds one MiB");
        }
        xml.append("\"");
    }
    if(shape.name.size) {
        xml.append(">");title(xml,shape.name,request.vectors.cancel);xml.append("</");
        xml.append(wire.element);xml.append(">\n");
    } else {
        xml.append("/>\n");
    }
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved &&
                request->canvas_width && request->canvas_width<=1000000000 &&
                request->canvas_height && request->canvas_height<=1000000000,
                "SVG requires a positive whole-pixel canvas");
        const auto& rows=request->vectors;
        require(rows.struct_size==sizeof(rows) && !rows.reserved && rows.shapes && rows.count &&
                rows.count<max_nodes && rows.sink && rows.max_output_bytes,"Invalid SVG writer request");
        Xml xml(rows);
        xml.append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        xml.append("<svg xmlns=\"http://www.w3.org/2000/svg\"");
        xml.attribute("width",request->canvas_width);xml.attribute("height",request->canvas_height);
        xml.append(">\n");
        std::set<std::uint64_t> ids;
        std::uint64_t points=0,nodes=1+rows.count;
        for(std::uint64_t i=0;i<rows.count;++i) {
            poll(rows.cancel);
            const auto& shape=rows.shapes[i];
            require(shape.struct_size==sizeof(shape) && !shape.reserved && shape.id &&
                    ids.insert(shape.id).second && shape.rgb<=0xffffff &&
                    ((shape.flags & QPX_ANNOTATION_OBJECT_COLOR_RGB) || !shape.rgb) &&
                    shape.name.size<=256 && (!shape.name.size || shape.name.data),"Invalid SVG shape descriptor or title");
            require((shape.flags & ~QPX_ANNOTATION_OBJECT_COLOR_RGB)==0,"SVG cannot preserve annotation lock state");
            require(shape.c==-1 && shape.z==0 && shape.t==0,"SVG requires the default image plane without channel binding");
            nodes+=shape.name.size!=0;
            require(nodes<=max_nodes,"SVG annotation and title node count exceeds the XML limit");
            const auto wire=geometry(shape.kind);
            require(shape.xy && shape.points>=wire.min_points && shape.points<=wire.max_points &&
                    shape.points<=max_points-points,"SVG annotation vertex limit exceeded");
            points+=shape.points;
            emit_shape(xml,*request,shape,wire);
        }
        xml.append("</svg>\n");xml.flush();
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid SVG writer descriptor");
        out->abi_version=QPX_ANNOTATION_WRITER_ABI_V2;
        out->domain=QPX_FORMAT_ANNOTATION_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,"org.qupathxx.svg-annotation-writer");
        fit=text(out->format_id,"svg-pixel-overlay") && fit;
        fit=text(out->display_name,"SVG pixel annotation writer") && fit;
        fit=text(out->version,"1.0.0") && fit;
        fit=text(out->contract,"svg-pixel-overlay-writer/1") && fit;
        fit=text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit?QPX_READER_OK:QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v2(std::uint32_t abi,qpx_annotation_writer_api_v2* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid SVG writer table");
        if(abi!=QPX_ANNOTATION_WRITER_ABI_V2)return QPX_READER_UNSUPPORTED;
        *out={sizeof(*out),QPX_ANNOTATION_WRITER_ABI_V2,describe,encode};
        return QPX_READER_OK;
    });
}
