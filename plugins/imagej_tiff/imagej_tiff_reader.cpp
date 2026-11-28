// SPDX-License-Identifier: AGPL-3.0-only
#include "../image-common/rgba8_reader.hpp"
#include <charconv>
#include <map>
#include <tuple>
#include <vector>

namespace {
using namespace qpx_image_plugin;

// This profile reads literal TIFF strips. Encodings needing a TIFF codec or
// additional per-page transformations are outside this reader's contract.
class ClassicTiff {
    const std::uint8_t* data_;
    std::size_t size_;
public:
    bool big_endian;
    struct Field {std::uint16_t type=0;std::uint32_t count=0;std::uint64_t value=0;};
    ClassicTiff(const std::uint8_t* data,std::size_t size)
        : data_(data),size_(size),big_endian(size>=2 && data[0]=='M' && data[1]=='M') {
        valid(size>=8 && (big_endian || (data[0]=='I' && data[1]=='I')) && word(2,2)==42,
              "ImageJ TIFF requires a classic TIFF header");
    }
    const std::uint8_t* span(std::uint64_t at,std::uint64_t size) const {
        valid(at<=size_ && size<=size_-at,"ImageJ TIFF field exceeds the input file");
        return data_+at;
    }
    std::uint32_t word(std::uint64_t at,unsigned bytes) const {
        const auto* input=span(at,bytes);
        std::uint32_t value=0;
        for(unsigned i=0;i<bytes;++i)
            value=(value<<8)|input[big_endian?i:bytes-1-i];
        return value;
    }
    class Directory {
        const ClassicTiff& file_;
        std::uint64_t first_;
        std::uint32_t count_;
    public:
        Directory(const ClassicTiff& file,std::uint32_t offset)
            :file_(file),first_(std::uint64_t(offset)+2),count_(file.word(offset,2)) {
            valid(offset>=8 && count_ && count_<=512,"Invalid ImageJ TIFF directory");
            file_.span(first_,12*count_+4);
        }
        std::uint32_t next() const {return file_.word(first_+12*count_,4);}
        Field field(unsigned tag,unsigned bytes=0) const {
            Field out;
            for(std::uint32_t i=0;i<count_;++i) {
                const auto row=first_+12*i;
                if(file_.word(row,2)!=tag)continue;
                valid(!out.type,"Duplicate ImageJ TIFF tag");
                out.type=std::uint16_t(file_.word(row+2,2));
                out.count=file_.word(row+4,4);
                if(!bytes) {
                    valid(out.type==3 || out.type==4,"Invalid ImageJ TIFF integer tag type");
                    bytes=out.type==3?2:4;
                }
                const auto span_bytes=std::uint64_t(out.count)*bytes;
                out.value=span_bytes<=4?row+8:file_.word(row+8,4);
                file_.span(out.value,span_bytes);
            }
            return out;
        }
        std::uint32_t at(const Field& field,std::uint32_t index) const {
            valid(index<field.count,"ImageJ TIFF tag has too few entries");
            const unsigned bytes=field.type==3?2:4;
            return file_.word(field.value+std::uint64_t(index)*bytes,bytes);
        }
        std::uint32_t number(unsigned tag,std::uint32_t fallback=0) const {
            const auto entry=field(tag);
            if(!entry.type)return fallback;
            valid(entry.count==1,"Expected a scalar ImageJ TIFF tag");
            return at(entry,0);
        }
        double resolution(unsigned tag) const {
            const auto entry=field(tag,8);
            if(!entry.type)return 0;
            valid(entry.type==5 && entry.count==1,"Invalid ImageJ TIFF resolution tag");
            const auto a=file_.word(entry.value,4),b=file_.word(entry.value+4,4);
            valid(a && b,"ImageJ TIFF resolution must be positive");
            return double(a)/b;
        }
        std::string_view description() const {
            const auto entry=field(270,1);
            valid(entry.type==2 && entry.count>1 && entry.count<=65536,
                  "Missing bounded ImageJ TIFF description");
            const auto* chars=reinterpret_cast<const char*>(file_.span(entry.value,entry.count));
            valid(chars[entry.count-1]==0,"ImageJ TIFF description lacks a terminator");
            return {chars,entry.count-1};
        }
    };
};

using Properties=std::map<std::string_view,std::string_view>;
Properties imagej_description(std::string_view description) {
    valid(description.rfind("ImageJ=",0)==0 && description.find('\0')==std::string_view::npos,
          "ImageJ TIFF description signature is missing");
    Properties result;
    while(!description.empty()) {
        const auto length=description.find('\n');
        auto line=description.substr(0,length);
        if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
        if(!line.empty()) {
            const auto split=line.find('=');
            valid(split!=std::string_view::npos && split && result.size()<128 &&
                  result.emplace(line.substr(0,split),line.substr(split+1)).second,
                  "Malformed or duplicate ImageJ TIFF description property");
        }
        if(length==std::string_view::npos)break;
        description.remove_prefix(length+1);
    }
    valid(!result.at("ImageJ").empty(),"Missing ImageJ TIFF version");
    return result;
}
std::string_view property(const Properties& props,std::string_view key,std::string_view fallback={}) {
    const auto i=props.find(key);
    return i==props.end()?fallback:i->second;
}
template<class T> T numeric(std::string_view text) {
    valid(!text.empty(),"Empty ImageJ TIFF numeric property");
    T out{};
    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),out);
    valid(parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size(),"Invalid ImageJ TIFF numeric property");
    return out;
}
std::uint32_t axis(const Properties& props,std::string_view key) {
    const auto value=numeric<std::uint32_t>(property(props,key,"1"));
    valid(value && value<=65535,"ImageJ TIFF axis count is outside its bound");
    return value;
}
double spacing(const Properties& props,std::string_view key,std::string_view fallback="0") {
    const auto value=numeric<double>(property(props,key,fallback));
    valid(std::isfinite(value) && value>=0,"Invalid ImageJ TIFF calibration");
    return value;
}
double micron_unit(std::string_view unit) {
    if(unit=="um" || unit==u8"\u00b5m" || unit=="\\u00B5m" || unit=="\\u00b5m" ||
       unit=="micron" || unit=="micrometer")return 1;
    if(unit=="nm")return .001;
    if(unit=="mm")return 1000;
    if(unit=="cm")return 10000;
    if(unit=="inch")return 25400;
    if(unit=="pixel" || unit=="pixels")return 0;
    fail(QPX_READER_UNSUPPORTED,"ImageJ TIFF spatial unit is outside the calibrated profile");
}
double seconds_unit(std::string_view unit) {
    if(unit=="sec" || unit=="s" || unit=="second")return 1;
    if(unit=="ms" || unit=="msec" || unit=="millisecond")return .001;
    if(unit=="min" || unit=="minute")return 60;
    fail(QPX_READER_UNSUPPORTED,"ImageJ TIFF time unit is outside the calibrated profile");
}

struct Raster {
    std::int64_t width=0,height=0;
    std::uint32_t bands=1,z_planes=1,timepoints=1,bytes=1,type=QPX_READER_UINT8;
    static constexpr const char* vendor="ImageJ TIFF";
    double pitch_x=0,pitch_y=0,pitch_z=0,frame_seconds=0;
    std::vector<std::string> names;
    std::unique_ptr<std::uint8_t[]> raw;
    unsigned channels() const {return bands;}
    unsigned sample_bytes() const {return bytes;}
    std::uint32_t sample_type() const {return type;}
    const char* channel_name(unsigned index) const {return names[index].c_str();}
    void publish_calibration(qpx_reader_metadata_v1& out) const {
        for(const auto& axis:{std::tuple{pitch_x,QPX_READER_CALIBRATION_X,&out.pixel_width_um},
                             std::tuple{pitch_y,QPX_READER_CALIBRATION_Y,&out.pixel_height_um},
                             std::tuple{pitch_z,QPX_READER_CALIBRATION_Z,&out.z_spacing_um},
                             std::tuple{frame_seconds,QPX_READER_CALIBRATION_TIME,&out.time_interval_seconds}}) {
            const auto [value,flag,target]=axis;
            if(value>0) {out.calibration_flags|=flag;*target=value;}
        }
    }
    void rgba(const std::uint8_t* sample,std::uint8_t* target) const {
        double normalized=double(sample[0])/255;
        if(type==QPX_READER_UINT16) {
            std::uint16_t value=0;std::memcpy(&value,sample,2);
            normalized=double(value)/65535;
        } else if(type==QPX_READER_FLOAT32) {
            float value=0;std::memcpy(&value,sample,4);
            if(!std::isfinite(value))return;
            normalized=std::clamp(double(value),0.,1.);
        }
        target[0]=target[1]=target[2]=std::uint8_t(std::floor(255*normalized+.5));
        target[3]=255;
    }
};

struct Codec {
    static constexpr const char *provider_id="org.qupathxx.imagej-tiff",*name="ImageJ TIFF hyperstack",
        *version=QPX_IMAGEJ_TIFF_VERSION,*contract="imagej-classic-tiff-hyperstack/1";
    static constexpr std::uint64_t input_limit=work_limit;

    static Raster decode(const std::uint8_t* input,std::size_t size,Budget& budget,qpx_reader_cancel_v1 cancel) {
        ClassicTiff file(input,size);
        auto next=file.word(4,4);
        const ClassicTiff::Directory first(file,next);
        constexpr std::size_t metadata_charge=32*1024;
        require(budget.remaining>=metadata_charge,"ImageJ TIFF metadata exceeds work budget");
        budget.remaining-=metadata_charge;
        const auto props=imagej_description(first.description());
        const auto order=property(props,"order","czt");
        valid(order=="czt" || order=="CZT","ImageJ TIFF requires C-fastest C/Z/T page order");
        for(const auto key:{"xorigin","yorigin","zorigin"})
            valid(numeric<double>(property(props,key,"0"))==0,"ImageJ TIFF requires a zero spatial origin");
        valid(property(props,"inverty","false")=="false" && property(props,"8bitcolor","false")=="false",
              "ImageJ TIFF requires a non-inverted grayscale lattice");
        Raster out;
        out.width=first.number(256);out.height=first.number(257);
        out.bands=axis(props,"channels");out.z_planes=axis(props,"slices");out.timepoints=axis(props,"frames");
        const auto count=std::uint64_t(out.bands)*out.z_planes*out.timepoints;
        valid(out.width && out.height && out.bands<=64 && count<=65535 && count==axis(props,"images"),
              "ImageJ TIFF C/Z/T shape does not match the declared image count");
        const auto bits=first.number(258,1),sample=first.number(339,1);
        if(bits==8 && sample==1)out.type=QPX_READER_UINT8;
        else if(bits==16 && sample==1)out.type=QPX_READER_UINT16;
        else if(bits==32 && sample==3)out.type=QPX_READER_FLOAT32;
        else fail(QPX_READER_UNSUPPORTED,"ImageJ TIFF requires scalar UInt8, UInt16 or Float32 samples");
        out.bytes=bits/8;
        const auto unit=property(props,"unit","pixel");
        const auto micron_x=micron_unit(unit),micron_y=micron_unit(property(props,"yunit",unit)),
                   micron_z=micron_unit(property(props,"zunit",unit));
        const auto res_unit=first.number(296,1);
        valid(res_unit==1 || (res_unit==2 && micron_x==25400) || (res_unit==3 && micron_x==10000),
              "ImageJ TIFF description and resolution units differ");
        const auto dx=first.resolution(282),dy=first.resolution(283);
        valid((!micron_x || dx) && (!micron_y || dy),"Calibrated ImageJ TIFF lacks XY resolution tags");
        if(micron_x)out.pitch_x=micron_x/dx;
        if(micron_y)out.pitch_y=micron_y/dy;
        out.pitch_z=micron_z*spacing(props,"spacing",out.z_planes>1?"1":"0");
        const auto interval=spacing(props,"finterval"),fps=spacing(props,"fps");
        if(interval)out.frame_seconds=interval*seconds_unit(property(props,"tunit","sec"));
        else if(fps)out.frame_seconds=1/fps;
        valid(std::isfinite(out.pitch_x) && std::isfinite(out.pitch_y) && std::isfinite(out.pitch_z) &&
              std::isfinite(out.frame_seconds),"ImageJ TIFF calibration exceeds binary64");
        for(unsigned i=0;i<out.bands;++i)out.names.push_back("Channel "+std::to_string(i+1));

        const auto pixels=std::uint64_t(out.width)*std::uint64_t(out.height);
        valid(pixels<=work_limit/out.bytes/count,"ImageJ TIFF decoded stack exceeds its size bound");
        out.raw=budget.array(pixels*out.bytes*count);
        std::uint64_t previous_strip_end=8;
        for(std::uint64_t page=0;page<count;++page) {
            checkpoint(cancel);
            const ClassicTiff::Directory directory(file,next);
            valid(directory.number(256)==out.width && directory.number(257)==out.height &&
                  directory.number(258,1)==bits && directory.number(339,1)==sample &&
                  directory.number(259,1)==1 && directory.number(262)==1 && directory.number(274,1)==1 &&
                  directory.number(277,1)==1 && directory.number(284,1)==1 && directory.number(317,1)==1 &&
                  !directory.field(324).type && !directory.field(330).type,
                  "ImageJ TIFF planes must be coherent uncompressed top-left grayscale strips");
            const auto page_x=directory.resolution(282),page_y=directory.resolution(283);
            valid((!page_x || page_x==dx) && (!page_y || page_y==dy) && directory.number(296,res_unit)==res_unit,
                  "ImageJ TIFF page calibration differs from the stack");
            const auto rows=directory.number(278,UINT32_MAX);
            const auto offsets=directory.field(273),lengths=directory.field(279);
            valid(rows && offsets.count==lengths.count &&
                  offsets.count==(std::uint64_t(out.height)+rows-1)/rows,"Invalid ImageJ TIFF strip geometry");
            const auto plane=page/out.bands,channel=page%out.bands;
            std::uint64_t at=0;
            for(std::uint32_t strip=0;strip<offsets.count;++strip) {
                const auto begin=directory.at(offsets,strip),length=directory.at(lengths,strip);
                const auto strip_pixels=std::min(pixels-at,std::uint64_t(rows)*out.width);
                valid(begin>=previous_strip_end && length==strip_pixels*out.bytes,
                      "ImageJ TIFF strips overlap, are out of order, or have the wrong extent");
                previous_strip_end=std::uint64_t(begin)+length;
                const auto* bytes_at=file.span(begin,length);
                for(std::uint64_t i=0;i<strip_pixels;++i) {
                    if((i&4095)==0)checkpoint(cancel);
                    auto* dst=out.raw.get()+((plane*pixels+at+i)*out.bands+channel)*out.bytes;
                    const auto* src=bytes_at+i*out.bytes;
                    if(file.big_endian)std::reverse_copy(src,src+out.bytes,dst);
                    else std::memcpy(dst,src,out.bytes);
                }
                at+=strip_pixels;
            }
            next=directory.next();
            valid((page+1==count)==(next==0),"ImageJ TIFF IFD chain differs from the declared stack");
        }
        return out;
    }
};
} // namespace

extern "C" QPX_READER_EXPORT qpx_reader_status_v1 QPX_READER_CALL qpx_reader_entry_v1(
    std::uint32_t version,qpx_reader_api_v1* out,qpx_reader_text_v1* error) {
    return PackedImageReader<Codec,Raster,true,true,false,false,false,true>::entry(version,out,error);
}
