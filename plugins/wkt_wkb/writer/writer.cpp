// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/annotation_writer_plugin.h>
#include "../../format-common/reader_input.hpp"
#include <array>
#include <charconv>

namespace {
using namespace qpx_binary;
using Request=qpx_annotation_geometry_writer_request_v3;
constexpr std::uint32_t max_nodes=100000, max_points=1000000;
constexpr std::size_t xy_bytes=16, max_value=1024u*1024;
#ifdef QPX_WKB_OUTPUT
constexpr bool binary=true;
#else
constexpr bool binary=false;
#endif

class Output {
    const Request& request_;
    std::array<char,4096> buffer_{};
    std::size_t used_=0;
    std::uint64_t bytes_=0, limit_;
public:
    std::uint32_t nodes=0,points=0;
    explicit Output(const Request& request)
        :request_(request),limit_(std::min<std::uint64_t>(request.max_output_bytes,64u*1024*1024)) {}
    void flush() {
        if(!used_)return;
        poll(request_.cancel);
        const auto status=request_.sink(request_.sink_context,buffer_.data(),used_);
        if(status!=QPX_READER_OK)fail("WKT/WKB output sink refused",status);
        used_=0;
    }
    void append(std::string_view text) {
        require(text.size()<=limit_-bytes_,"WKT/WKB output exceeds its byte limit");
        bytes_+=text.size();
        while(!text.empty()) {
            const auto count=std::min(text.size(),buffer_.size()-used_);
            std::memcpy(buffer_.data()+used_,text.data(),count);
            used_+=count;
            text.remove_prefix(count);
            if(used_==buffer_.size())flush();
        }
    }
    void u32(std::uint32_t value) {
        std::array<char,4> data{};
        for(unsigned i=0;i<data.size();++i)data[i]=static_cast<char>((value>>(8*i))&255);
        append({data.data(),data.size()});
    }
    void real(double value) {
        std::array<char,48> data{};
        const auto result=std::to_chars(data.data(),data.data()+data.size(),value);
        require(result.ec==std::errc{},"Cannot encode WKT coordinate");
        append({data.data(),std::size_t(result.ptr-data.data())});
    }
    void type(std::uint32_t code,std::string_view name) {
        poll(request_.cancel);
        require(++nodes<=max_nodes,"WKT/WKB geometry node limit exceeded");
        if constexpr(binary) {append("\x01");u32(code);}
        else append(name);
    }
    void start(std::uint32_t count) {if constexpr(binary)u32(count);else append("(");}
    void end() {if constexpr(!binary)append(")");}
    void comma(std::uint32_t index) {if constexpr(!binary)if(index)append(",");}
};

struct Value {
    Bytes bytes;
    std::size_t at=0;
    Bytes take(std::size_t size) {
        const auto result=bytes.sub(at,size);
        at+=size;
        return result;
    }
    std::uint32_t u32() {return take(4).le32(0);}
    Bytes ring() {
        const auto count=u32();
        require(count>=3 && count<=max_points,"WKT/WKB requires at least three vertices per ring");
        return take(std::size_t(count)*xy_bytes);
    }
};

double coordinate(Bytes point,std::size_t at) {
    const auto bits=point.le64(at);
    double value;
    std::memcpy(&value,&bits,sizeof(value));
    return value;
}

void ring(Output& out,Bytes points,const Request& request) {
    const auto count=std::uint32_t(points.size/xy_bytes);
    const auto first=points.sub(0,xy_bytes), last=points.sub(points.size-xy_bytes,xy_bytes);
    const bool closed=coordinate(first,0)==coordinate(last,0) && coordinate(first,8)==coordinate(last,8);
    const auto total=count+!closed;
    require(total>=4 && total<=max_points-out.points,"WKT/WKB coordinate count exceeds profile");
    out.points+=total;
    out.start(total);
    for(std::uint32_t i=0;i<total;++i) {
        if((i&1023)==0)poll(request.cancel);
        const auto point=i==count?first:points.sub(std::size_t(i)*xy_bytes,xy_bytes);
        const auto x=coordinate(point,0), y=coordinate(point,8);
        require(std::isfinite(x) && std::isfinite(y) && x>=0 && y>=0 &&
            x<=double(request.canvas_width) && y<=double(request.canvas_height),"WKT/WKB coordinate lies outside the image canvas");
        if constexpr(binary)out.append(point.view());
        else {out.comma(i);out.real(x);out.append(" ");out.real(y);}
    }
    out.end();
}

void polygon(Output& out,Value& value,const Request& request) {
    const auto shell=value.ring();
    const auto holes=value.u32();
    require(holes<65535,"WKT/WKB polygon ring count exceeds profile");
    out.start(holes+1);
    ring(out,shell,request);
    for(std::uint32_t i=0;i<holes;++i) {
        out.comma(1);
        ring(out,value.ring(),request);
    }
    out.end();
}

void geometry(Output& out,qpx_reader_string_v1 input,const Request& request) {
    require(input.data && input.size>=9 && input.size<=max_value,"Invalid WKT/WKB polygon value size");
    Value value{{reinterpret_cast<const std::uint8_t*>(input.data),std::size_t(input.size)}};
    require(value.take(4).view()==std::string_view("QRO\x01",4),"WKT/WKB requires QRO1 polygon values");
    const auto kind=value.take(1).data[0];
    const auto parts=value.u32();
    if(kind==2 && parts==1) {
        out.type(3,"POLYGON");
        polygon(out,value,request);
    } else {
        require(kind==3 && parts>=2 && parts<max_nodes,"Invalid WKT/WKB MultiPolygon value");
        out.type(6,"MULTIPOLYGON");
        out.start(parts);
        for(std::uint32_t i=0;i<parts;++i) {
            if constexpr(binary)out.type(3,"POLYGON");
            else {
                require(++out.nodes<=max_nodes,"WKT/WKB geometry node limit exceeded");
                out.comma(i);
            }
            polygon(out,value,request);
        }
        out.end();
    }
    require(value.at==value.bytes.size,"WKT/WKB polygon value has trailing bytes");
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved &&
            request->geometries && request->count && request->count<=max_nodes && request->sink && request->max_output_bytes &&
            request->canvas_width && request->canvas_height && request->canvas_width<=(UINT64_C(1)<<53) &&
            request->canvas_height<=(UINT64_C(1)<<53),"Invalid WKT/WKB writer request");
        Output out(*request);
        if(request->count>1) {out.type(7,"GEOMETRYCOLLECTION");out.start(std::uint32_t(request->count));}
        for(std::uint32_t i=0;i<request->count;++i) {
            out.comma(i);
            geometry(out,request->geometries[i],*request);
        }
        if(request->count>1)out.end();
        if constexpr(!binary)out.append("\n");
        out.flush();
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid WKT/WKB writer descriptor");
        out->abi_version=QPX_ANNOTATION_WRITER_ABI_V3;
        out->domain=QPX_FORMAT_ANNOTATION_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,QPX_PROVIDER);
        fit=text(out->format_id,QPX_FORMAT) && fit;
        fit=text(out->display_name,QPX_DISPLAY) && fit;
        fit=text(out->version,"1.0.0") && fit;
        fit=text(out->contract,QPX_CONTRACT) && fit;
        fit=text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit?QPX_READER_OK:QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v3(std::uint32_t abi,qpx_annotation_geometry_writer_api_v3* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid WKT/WKB writer API table");
        if(abi!=QPX_ANNOTATION_WRITER_ABI_V3)return QPX_READER_UNSUPPORTED;
        *out={sizeof(*out),QPX_ANNOTATION_WRITER_ABI_V3,describe,encode};
        return QPX_READER_OK;
    });
}
