// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/image_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#include "../../cpp/stored_zip_write.hpp"
#include <charconv>

namespace {
using namespace qpx_binary;
using Request = qpx_image_writer_request_v1;
constexpr std::uint64_t maximum_bytes = 512ull * 1024 * 1024;
constexpr std::uint32_t maximum_dimension = 0x7fffffffu;
constexpr std::size_t block_bytes = 32768;

void big(char* dest, std::uint32_t number) {
    for (unsigned i=0; i<4; ++i)
        dest[i]=static_cast<char>(static_cast<unsigned char>(number>>(24-8*i)));
}

struct PngOutput {
    const Request& request;
    std::uint64_t bytes=0;

    void write(std::string_view data) {
        if (data.empty()) return;
        poll(request.cancel);
        require(data.size()<=request.max_output_bytes-bytes,"PNG exceeds the output byte limit");
        const auto status=request.sink(request.context,data.data(),data.size());
        if (status!=QPX_READER_OK) fail("PNG output sink refused",status);
        bytes+=data.size();
    }

    void chunk(std::string_view kind, std::string_view data) {
        std::uint32_t crc=0xffffffffu;
        for (const auto part : {kind,data})
            for (const unsigned char byte : part)
                crc=(crc>>8)^qpx::detail::stored_zip::crc_values[(crc^byte)&255];
        std::array<char,4> field{};
        big(field.data(),std::uint32_t(data.size()));
        write({field.data(),field.size()});
        write(kind);
        write(data);
        big(field.data(),~crc);
        write({field.data(),field.size()});
    }

    void international_text(std::string_view key, qpx_reader_string_v1 value, std::size_t limit) {
        require(value.size<=limit && (!value.size || value.data),"Invalid PNG text descriptor");
        if (!value.size) return;
        const std::string_view text(value.data,std::size_t(value.size));
        utf8(text,request.cancel,true);
        std::string payload(key);
        payload.append(5,'\0'); // Separator, flag, method, empty language and translated keyword.
        payload.append(text);
        chunk("iTXt",payload);
    }
};

std::uint32_t pixels_per_metre(double pitch) {
    if (!pitch) return 0;
    const auto rounded=std::round(1000000.0/pitch);
    if (rounded<1 || rounded>UINT32_MAX) return 0;
    return std::uint32_t(rounded);
}

void calibration(PngOutput& png) {
    const auto& request=png.request;
    require(std::isfinite(request.pitch_x) && request.pitch_x>=0 &&
            std::isfinite(request.pitch_y) && request.pitch_y>=0,"Invalid PNG pixel pitch");
    const auto x=pixels_per_metre(request.pitch_x), y=pixels_per_metre(request.pitch_y);
    if (x && y) {
        std::array<char,9> phys{};
        big(phys.data(),x);
        big(phys.data()+4,y);
        phys[8]=1;
        png.chunk("pHYs",{phys.data(),phys.size()});
    }
    for (const auto axis : {std::pair{"QuPathxx pitch X um",request.pitch_x},
                            std::pair{"QuPathxx pitch Y um",request.pitch_y}}) {
        if (!axis.second) continue;
        std::array<char,48> spelling{};
        const auto converted=std::to_chars(spelling.data(),spelling.data()+spelling.size(),axis.second);
        require(converted.ec==std::errc{},"Cannot write PNG pixel pitch");
        png.international_text(axis.first,{spelling.data(),std::uint64_t(converted.ptr-spelling.data())},spelling.size());
    }
}

// Stored DEFLATE blocks keep the encoder bounded to one block and avoid
// changing any sample values. The IDAT sequence is one zlib stream.
void raster(PngOutput& png, std::size_t sample_bytes) {
    const auto& request=png.request;
    const std::array<char,2> zlib_header{0x78,0x01};
    png.chunk("IDAT",{zlib_header.data(),zlib_header.size()});
    std::array<char,5+block_bytes> block{};
    auto* payload=block.data()+5;
    std::size_t used=0;
    std::uint32_t a=1,b=0;
    const auto flush=[&](bool last) {
        block[0]=last ? 1 : 0;
        qpx::detail::stored_zip::little(block.data()+1,std::uint32_t(used),2);
        qpx::detail::stored_zip::little(block.data()+3,~std::uint32_t(used),2);
        for (std::size_t i=0;i<used;++i) {
            a=(a+static_cast<unsigned char>(payload[i]))%65521;
            b=(b+a)%65521;
        }
        png.chunk("IDAT",{block.data(),used+5});
        used=0;
    };
    for (std::uint64_t y=0;y<request.height;++y) {
        if (used==block_bytes) flush(false);
        payload[used++]=0; // PNG filter None.
        for (std::uint64_t x=0;x<request.width;) {
            if (block_bytes-used<sample_bytes) flush(false);
            poll(request.cancel);
            const auto count=std::min({request.width-x,std::uint64_t((block_bytes-used)/sample_bytes),8192ull});
            const auto status=request.samples(request.context,0,y*request.width+x,count,payload+used);
            if (status!=QPX_READER_OK) fail("PNG sample source refused",status);
            if (sample_bytes==2)
                for (std::size_t i=0;i<count;++i)
                    std::swap(payload[used+2*i],payload[used+2*i+1]);
            used+=std::size_t(count)*sample_bytes;
            x+=count;
        }
    }
    flush(true);
    std::array<char,4> adler{};
    big(adler.data(),(b<<16)|a);
    png.chunk("IDAT",{adler.data(),adler.size()});
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size==sizeof(*request) && !request->reserved &&
                request->samples && request->sink && request->channel_names &&
                request->width && request->width<=maximum_dimension &&
                request->height && request->height<=maximum_dimension && request->max_output_bytes &&
                request->max_output_bytes<=maximum_bytes,"Invalid PNG writer request");
        require(request->channels==1,"PNG grayscale writer requires exactly one channel");
        if (request->sample_type!=QPX_READER_UINT8 && request->sample_type!=QPX_READER_UINT16)
            fail("PNG grayscale writer requires UInt8 or UInt16 samples",QPX_READER_UNSUPPORTED);
        const auto sample_bytes=request->sample_type==QPX_READER_UINT16 ? 2u : 1u;
        require((request->width*sample_bytes+1)*request->height<=request->max_output_bytes,
                "PNG raster exceeds the output byte limit");
        require(request->provenance_json.size>=2,"PNG requires raw crop provenance");
        PngOutput png{*request};
        png.write("\x89PNG\r\n\x1a\n");
        std::array<char,13> ihdr{};
        big(ihdr.data(),std::uint32_t(request->width));
        big(ihdr.data()+4,std::uint32_t(request->height));
        ihdr[8]=static_cast<char>(8*sample_bytes);
        png.chunk("IHDR",{ihdr.data(),ihdr.size()});
        calibration(png);
        png.international_text("QuPathxx channel",request->channel_names[0],1024);
        png.international_text("QuPathxx raw crop",request->provenance_json,128u*1024);
        raster(png,sample_bytes);
        png.chunk("IEND",{});
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid PNG writer descriptor");
        out->abi_version=QPX_IMAGE_WRITER_ABI_V1;
        out->domain=QPX_FORMAT_IMAGE_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,"org.qupathxx.png-gray-writer");
        fit=text(out->format_id,"png-gray") && fit;
        fit=text(out->display_name,"PNG grayscale raw crop writer") && fit;
        fit=text(out->version,"1.0.0") && fit;
        fit=text(out->contract,"png-grayscale-raw/1") && fit;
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
