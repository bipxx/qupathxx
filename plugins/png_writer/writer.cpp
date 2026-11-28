// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/image_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#include "../format-common/json_tree.hpp"
#include "../../cpp/stored_zip_write.hpp"
#include <charconv>

namespace {
using namespace qpx_binary;
using Request = qpx_image_writer_request_v1;
constexpr std::uint64_t maximum_bytes = 512ull * 1024 * 1024;
constexpr std::uint32_t maximum_dimension = 0x7fffffffu;
constexpr std::size_t block_bytes = 32768;
#ifdef QPX_PNG_WRITE_ICC
constexpr auto writer_abi=QPX_IMAGE_WRITER_ABI_V9;
#else
constexpr auto writer_abi=QPX_IMAGE_WRITER_ABI_V1;
#endif
constexpr std::uint64_t plane_buffer_limit = 128ull * 1024 * 1024;
constexpr std::uint64_t page_samples = 8192;

void request_samples(const Request& request,std::uint32_t channel,std::uint64_t first,
                     std::uint64_t count,char* data) {
    poll(request.cancel);
    const auto status=request.samples(request.context,channel,first,count,data);
    if (status!=QPX_READER_OK) fail("PNG sample source refused",status);
}

template<std::uint32_t channels>
void require_color_names(const Request& request) {
    constexpr auto names=channels==2 ? std::array<std::string_view,4>{"Gray","Alpha","",""} :
        std::array<std::string_view,4>{"Red","Green","Blue","Alpha"};
    for (std::size_t c=0;c<channels;++c) {
        const auto& label=request.channel_names[c];
        require(label.data && label.size==names[c].size() &&
                std::string_view(label.data,std::size_t(label.size))==names[c],
                channels==2 ? "PNG grayscale-alpha writer requires ordered Gray and Alpha channels" :
                channels==4 ? "PNG alpha writer requires ordered Red, Green, Blue and Alpha channels" :
                    "PNG truecolor writer requires ordered Red, Green and Blue channels");
    }
}

[[maybe_unused]] void require_straight_alpha(const Request& request) {
    // Channel names describe layout but do not establish alpha association.
    // The retained native PNG reader supplies unassociated PNG sample codes.
    const auto& input=request.provenance_json;
    require(input.data && input.size>=2 && input.size<=128u*1024,"Invalid PNG source provenance");
    Arena arena(1024u*1024);
    const qpx_native_json::Tree tree({input.data,std::size_t(input.size)},&arena.memory,request.cancel,64,2048,16);
    const auto& root=tree.root();
    require(qpx_native_json::string(tree.get(root,"schema"))=="qpx.raw-image-export/1" &&
            qpx_native_json::string(tree.get(root,"reader"))=="org.qupathxx.png",
            "PNG alpha writer requires straight-alpha samples from the native PNG reader");
}

template<std::uint32_t channels>
class RasterSamples {
    static constexpr bool color=channels>1;
    static constexpr auto buffered_channels=channels-1;
    const Request& request_;
    std::size_t sample_bytes_;
    std::vector<char> earlier_;
    std::array<char,color ? page_samples*2 : 0> tail_;
    const std::uint64_t pixels_;

public:
    RasterSamples(const Request& request,std::size_t sample_bytes)
        :request_(request),sample_bytes_(sample_bytes),pixels_(request.width*request.height) {
        if constexpr (color) {
            const auto bytes_per_plane=pixels_*sample_bytes_;
            require(bytes_per_plane<=plane_buffer_limit/std::max(1u,buffered_channels),"PNG color plane buffers exceed 128 MiB");
            earlier_.resize(std::size_t(buffered_channels*bytes_per_plane));
            for (std::uint32_t c=0;c<buffered_channels;++c)
                for (std::uint64_t first=0;first<pixels_;) {
                    const auto count=std::min(page_samples,pixels_-first);
                    request_samples(request_,c,first,count,earlier_.data()+(c*pixels_+first)*sample_bytes_);
                    first+=count;
                }
        }
    }

    void write(std::uint64_t first,std::uint64_t count,char* dest) {
        if constexpr (color) {
            request_samples(request_,buffered_channels,first,count,tail_.data());
            std::array<const char*,channels> planes{};
            for (std::size_t c=0;c<buffered_channels;++c)
                planes[c]=earlier_.data()+(c*pixels_+first)*sample_bytes_;
            planes.back()=tail_.data();
            for (std::size_t i=0;i<count;++i)
                for (const auto* plane : planes)
                    for (std::size_t b=sample_bytes_;b>0;--b)
                        *dest++=plane[i*sample_bytes_+b-1];
        } else {
            request_samples(request_,0,first,count,dest);
            if (sample_bytes_==2)
                for (std::size_t i=0;i<count;++i)
                    std::swap(dest[2*i],dest[2*i+1]);
        }
    }
};

void big(char* dest, std::uint32_t number) {
    for (unsigned i=0; i<4; ++i)
        dest[i]=static_cast<char>(static_cast<unsigned char>(number>>(24-8*i)));
}

constexpr std::string_view zlib_header{"\x78\x01",2};

struct Adler {
    std::uint32_t a=1,b=0;

    void block(char* header,std::string_view payload,bool last) {
        const auto size=std::uint32_t(payload.size());
        header[0]=last?1:0;
        qpx::detail::stored_zip::little(header+1,size,2);
        qpx::detail::stored_zip::little(header+3,~size,2);
        for (const unsigned char value : payload) {
            a=(a+value)%65521;
            b=(b+a)%65521;
        }
    }

    std::array<char,4> trailer() const {
        std::array<char,4> bytes{};
        big(bytes.data(),(b<<16)|a);
        return bytes;
    }
};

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

#ifdef QPX_PNG_WRITE_ICC
void embedded_profile(PngOutput& png,std::string_view profile) {
    std::string payload("Source ICC\0\0",12); // Profile name, separator, deflate method.
    payload.reserve(payload.size()+zlib_header.size()+profile.size()+5*((profile.size()+block_bytes-1)/block_bytes)+4);
    payload.append(zlib_header);
    Adler checksum;
    for(std::size_t first=0;first<profile.size();) {
        poll(png.request.cancel);
        const auto block=profile.substr(first,block_bytes);
        first+=block.size();
        std::array<char,5> framing{};
        checksum.block(framing.data(),block,first==profile.size());
        payload.append(framing.data(),framing.size());
        payload.append(block);
    }
    const auto trailer=checksum.trailer();
    payload.append(trailer.data(),trailer.size());
    png.chunk("iCCP",payload);
}
#endif

struct IndexedPalette {
    unsigned bit_depth=0;
    std::string rgb,alpha;
};

#if QPX_PNG_COLOR_TYPE == 3
IndexedPalette read_indexed_palette(const Request& request) {
    const auto& input=request.provenance_json;
    require(input.data && input.size<=128u*1024,"Invalid indexed PNG source provenance");
    Arena arena(1024u*1024);
    const qpx_native_json::Tree tree({input.data,std::size_t(input.size)},&arena.memory,request.cancel,64,2048,16);
    const auto& root=tree.root();
    require(qpx_native_json::string(tree.get(root,"schema"))=="qpx.raw-image-export/1" &&
            qpx_native_json::string(tree.get(root,"reader"))=="org.qupathxx.png",
            "Indexed PNG requires native PNG provenance");
    const auto& map=tree.get(root,"png_palette");
    const auto depth=qpx_native_json::integer(tree.get(map,"bit_depth"));
    require(depth==1 || depth==2 || depth==4 || depth==8,"Indexed PNG palette bit depth is invalid");
    const auto copy=[&](std::string_view key,std::size_t limit) {
        const auto& entries=tree.array(tree.get(map,key));
        require(entries.size()<=limit,"Indexed PNG palette exceeds its bit depth");
        std::string data;
        data.reserve(entries.size());
        for(const auto entry:entries) {
            const auto value=qpx_native_json::integer(tree.nodes[entry]);
            require(value<=255,"Indexed PNG palette byte is out of range");
            data.push_back(static_cast<char>(value));
        }
        return data;
    };
    auto rgb=copy("rgb",3u<<depth);
    require(!rgb.empty() && rgb.size()%3==0,"Indexed PNG requires complete palette RGB entries");
    auto alpha=copy("alpha",rgb.size()/3);
    return {static_cast<unsigned>(depth),std::move(rgb),std::move(alpha)};
}
#endif

// Stored DEFLATE blocks keep the encoder bounded to one block and avoid
// changing any sample values. The IDAT sequence is one zlib stream.
template<std::uint32_t channels>
void raster(PngOutput& png, std::size_t sample_bytes,const IndexedPalette* palette) {
    const auto& request=png.request;
    const auto pixel_bytes=channels*sample_bytes;
    RasterSamples<channels> samples(request,sample_bytes);
    png.chunk("IDAT",zlib_header);
    std::array<char,5+block_bytes> block{};
    std::array<char,page_samples> indices{};
    auto* payload=block.data()+5;
    std::size_t used=0;
    Adler checksum;
    const auto flush=[&](bool last) {
        checksum.block(block.data(),{payload,used},last);
        png.chunk("IDAT",{block.data(),used+5});
        used=0;
    };
    for (std::uint64_t y=0;y<request.height;++y) {
        if (used==block_bytes) flush(false);
        payload[used++]=0; // PNG filter None.
        for (std::uint64_t x=0;x<request.width;) {
            if(palette) {
                if(used==block_bytes)flush(false);
                const auto per_byte=8u/palette->bit_depth;
                const auto count=std::min({request.width-x,std::uint64_t(block_bytes-used)*per_byte,page_samples});
                samples.write(y*request.width+x,count,indices.data());
                const auto bytes=std::size_t((count+per_byte-1)/per_byte);
                auto* packed=reinterpret_cast<unsigned char*>(payload+used);
                std::fill_n(packed,bytes,static_cast<unsigned char>(0));
                for(std::size_t i=0;i<count;++i) {
                    const auto index=static_cast<unsigned char>(indices[i]);
                    require(index<palette->rgb.size()/3,"PNG sample index exceeds the selected palette");
                    packed[i/per_byte]|=static_cast<unsigned char>(index<<((per_byte-1-i%per_byte)*palette->bit_depth));
                }
                used+=bytes;
                x+=count;
                continue;
            }
            if (block_bytes-used<pixel_bytes) flush(false);
            const auto count=std::min({request.width-x,std::uint64_t((block_bytes-used)/pixel_bytes),page_samples});
            samples.write(y*request.width+x,count,payload+used);
            used+=std::size_t(count)*pixel_bytes;
            x+=count;
        }
    }
    flush(true);
    const auto adler=checksum.trailer();
    png.chunk("IDAT",{adler.data(),adler.size()});
}

template<std::uint32_t channels>
void encode_image(const Request* request,[[maybe_unused]] std::string_view profile={},const IndexedPalette* palette=nullptr) {
    require(request && request->struct_size==sizeof(*request) && !request->reserved &&
            request->samples && request->sink && request->channel_names &&
            request->width && request->width<=maximum_dimension &&
            request->height && request->height<=maximum_dimension && request->max_output_bytes &&
            request->max_output_bytes<=maximum_bytes,"Invalid PNG writer request");
    if constexpr (channels==2) {
        require(request->channels==channels,"PNG grayscale-alpha writer requires exactly two channels");
        require_color_names<channels>(*request);
        require_straight_alpha(*request);
    } else if constexpr (channels==4) {
        require(request->channels==channels,"PNG alpha writer requires exactly four channels");
        require_color_names<channels>(*request);
        if constexpr (writer_abi==QPX_IMAGE_WRITER_ABI_V1)require_straight_alpha(*request);
    } else if constexpr (channels==3) {
        require(request->channels==channels,"PNG truecolor writer requires exactly three channels");
        require_color_names<channels>(*request);
    } else {
        require(request->channels==channels,"PNG grayscale writer requires exactly one channel");
    }
    if (request->sample_type!=QPX_READER_UINT8 && request->sample_type!=QPX_READER_UINT16)
        fail("PNG grayscale writer requires UInt8 or UInt16 samples",QPX_READER_UNSUPPORTED);
    const auto sample_bytes=request->sample_type==QPX_READER_UINT16 ? 2u : 1u;
    require(!palette || (channels==1 && sample_bytes==1),"Indexed PNG requires UInt8 indices");
    const auto row_bytes=palette?(request->width*palette->bit_depth+7)/8:request->width*sample_bytes*channels;
    require((row_bytes+1)<=request->max_output_bytes/request->height,
            "PNG raster exceeds the output byte limit");
    require(request->provenance_json.size>=2,"PNG requires raw crop provenance");
    PngOutput png{*request};
    png.write("\x89PNG\r\n\x1a\n");
    std::array<char,13> ihdr{};
    big(ihdr.data(),std::uint32_t(request->width));
    big(ihdr.data()+4,std::uint32_t(request->height));
    ihdr[8]=static_cast<char>(palette?palette->bit_depth:8*sample_bytes);
    ihdr[9]=palette?3:channels==4?6:channels==3?2:channels==2?4:0;
    png.chunk("IHDR",{ihdr.data(),ihdr.size()});
#ifdef QPX_PNG_WRITE_ICC
    embedded_profile(png,profile);
#endif
    calibration(png);
    if(palette) {
        png.chunk("PLTE",palette->rgb);
        if(!palette->alpha.empty())png.chunk("tRNS",palette->alpha);
    }
    if constexpr (channels==1) png.international_text("QuPathxx channel",request->channel_names[0],1024);
    png.international_text("QuPathxx raw crop",request->provenance_json,128u*1024);
    raster<channels>(png,sample_bytes,palette);
    png.chunk("IEND",{});
}

#ifdef QPX_PNG_WRITE_ICC
using WriterApi=qpx_image_color_api_v9;
#define QPX_PNG_ENTRY qpx_image_color_entry_v9
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_color_request_v9* color,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(color && color->struct_size==sizeof(*color) && color->icc_profile &&
                color->icc_profile_bytes>=132 && color->icc_profile_bytes<=QPX_READER_ICC_MAX_BYTES,
                "PNG ICC writer requires a bounded ICC profile");
        const auto* bytes=color->icc_profile;
        const auto declared=(std::uint32_t(bytes[0])<<24)|(std::uint32_t(bytes[1])<<16)|
                            (std::uint32_t(bytes[2])<<8)|bytes[3];
        const std::string_view profile(reinterpret_cast<const char*>(bytes),std::size_t(color->icc_profile_bytes));
        require(declared==profile.size() && profile.substr(16,4)=="RGB " && profile.substr(36,4)=="acsp",
                "PNG ICC writer requires an RGB ICC profile header");
        require(color->icc_layout==QPX_READER_ICC_RGB || color->icc_layout==QPX_READER_ICC_STRAIGHT_RGBA,
                "PNG ICC writer requires a complete RGB or straight RGBA layout");
        if(color->icc_layout==QPX_READER_ICC_RGB)encode_image<3>(&color->image,profile);
        else encode_image<4>(&color->image,profile);
        return QPX_READER_OK;
    });
}
#else
using WriterApi=qpx_image_writer_api_v1;
#define QPX_PNG_ENTRY qpx_image_writer_entry_v1
qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        constexpr std::uint32_t channels=QPX_PNG_COLOR_TYPE==6?4:QPX_PNG_COLOR_TYPE==2?3:
            QPX_PNG_COLOR_TYPE==4?2:1;
#if QPX_PNG_COLOR_TYPE == 3
        require(request && request->struct_size==sizeof(*request),"Invalid indexed PNG request");
        const auto palette=read_indexed_palette(*request);
        encode_image<channels>(request,{},&palette);
#else
        encode_image<channels>(request);
#endif
        return QPX_READER_OK;
    });
}
#endif

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid PNG writer descriptor");
        out->abi_version=writer_abi;
        out->domain=QPX_FORMAT_IMAGE_WRITER;
        out->reserved=0;
        bool fit=text(out->provider_id,QPX_PNG_PROVIDER);
        fit=text(out->format_id,QPX_PNG_FORMAT) && fit;
        fit=text(out->display_name,QPX_PNG_DISPLAY_NAME) && fit;
        fit=text(out->version,"1.0.0") && fit;
        fit=text(out->contract,QPX_PNG_CONTRACT) && fit;
        fit=text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
QPX_PNG_ENTRY(std::uint32_t abi,WriterApi* out,qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size==sizeof(*out),"Invalid image writer table");
        if (abi!=writer_abi) return QPX_READER_UNSUPPORTED;
        *out={sizeof(*out),writer_abi,describe,encode};
        return QPX_READER_OK;
    });
}
