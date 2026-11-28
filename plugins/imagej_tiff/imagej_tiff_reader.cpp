// SPDX-License-Identifier: AGPL-3.0-only
#include "../image-common/rgba8_reader.hpp"
#include <array>
#include <charconv>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

namespace {
using namespace qpx_image_plugin;

std::uint32_t read_word(const std::uint8_t* input,unsigned bytes,bool big_endian) {
    std::uint32_t value=0;
    for(unsigned i=0;i<bytes;++i)
        value=(value<<8)|input[big_endian?i:bytes-1-i];
    return value;
}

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
        return read_word(span(at,bytes),bytes,big_endian);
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
                valid(out.type!=0,"Invalid ImageJ TIFF tag type");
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
    if(unit=="um" || unit==u8"\u00b5m" || unit==u8"\u03bcm" || unit=="\\u00B5m" || unit=="\\u00b5m" ||
       unit=="micron" || unit=="microns" || unit=="micrometer" || unit=="micrometers")return 1;
    if(unit=="nm" || unit=="nanometer" || unit=="nanometers")return .001;
    if(unit=="mm" || unit=="millimeter" || unit=="millimeters")return 1000;
    if(unit=="cm" || unit=="centimeter" || unit=="centimeters")return 10000;
    if(unit=="m" || unit=="meter" || unit=="meters" || unit=="metre" || unit=="metres")return 1000000;
    if(unit=="inch" || unit=="inches" || unit=="in")return 25400;
    if(unit=="pixel" || unit=="pixels")return 0;
    fail(QPX_READER_UNSUPPORTED,"ImageJ TIFF spatial unit is outside the calibrated profile");
}
double seconds_unit(std::string_view unit) {
    if(unit=="us" || unit==u8"\u00b5s" || unit==u8"\u03bcs" || unit=="\\u00B5s" || unit=="\\u00b5s" ||
       unit=="usec" || unit=="microsecond" || unit=="microseconds")return 1e-6;
    if(unit=="ms" || unit=="msec" || unit=="millisecond" || unit=="milliseconds")return .001;
    if(unit=="sec" || unit=="s" || unit=="second" || unit=="seconds")return 1;
    if(unit=="min" || unit=="minute" || unit=="minutes")return 60;
    if(unit=="hr" || unit=="h" || unit=="hour" || unit=="hours")return 3600;
    fail(QPX_READER_UNSUPPORTED,"ImageJ TIFF time unit is outside the calibrated profile");
}

char ascii_lower(char value) {
    return value>='A' && value<='Z'?static_cast<char>(value+('a'-'A')):value;
}
using PageOrder=std::array<std::size_t,3>;
PageOrder page_order(std::string_view value) {
    if(value.size()==5 && ascii_lower(value[0])=='x' && ascii_lower(value[1])=='y')
        value.remove_prefix(2);
    constexpr std::string_view axes="czt";
    constexpr const char* error="Invalid ImageJ TIFF hyperstack dimension order";
    valid(value.size()==axes.size(),error);
    const PageOrder order{axes.find(ascii_lower(value[0])),axes.find(ascii_lower(value[1])),
                          axes.find(ascii_lower(value[2]))};
    valid(order[0]<axes.size() && order[1]<axes.size() && order[2]<axes.size() &&
          order[0]!=order[1] && order[0]!=order[2] && order[1]!=order[2],error);
    return order;
}
struct PageLayout {
    PageOrder order; // C, Z and T axis indices, fastest to slowest.
    std::array<std::uint32_t,3> extents;

    std::array<std::uint32_t,3> coordinates(std::uint32_t page) const {
        std::array<std::uint32_t,3> result{};
        for(const auto index:order) {
            result[index]=page%extents[index];
            page/=extents[index];
        }
        return result;
    }
};

constexpr std::uint32_t max_channels=64;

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

std::string decode_label(const std::uint8_t* input,std::uint32_t length,bool big_endian) {
    valid(length<=1024 && length%2==0,"Invalid ImageJ TIFF UTF-16 label byte length");
    std::string label;
    const auto emit=[&](std::uint32_t byte) {label.push_back(static_cast<char>(byte));};
    for(std::uint32_t at=0;at<length;at+=2) {
        auto code=read_word(input+at,2,big_endian);
        if(code>=0xd800 && code<=0xdbff) {
            valid(length-at>=4,"Unpaired surrogate in ImageJ TIFF label");
            const auto trail=read_word(input+at+2,2,big_endian);
            valid(trail>=0xdc00 && trail<=0xdfff,"Unpaired surrogate in ImageJ TIFF label");
            code=0x10000u+((code-0xd800u)<<10)+(trail-0xdc00u);
            at+=2;
        } else {
            valid(code<0xdc00 || code>0xdfff,"Unpaired surrogate in ImageJ TIFF label");
        }
        valid(code>=0x20 && code!=0x7f && code!=0xfffe && code!=0xffff,
              "Forbidden code point in ImageJ TIFF label");
        if(code<=0x7f) {
            emit(code);
        } else if(code<=0x7ff) {
            emit(0xc0u|(code>>6));
            emit(0x80u|(code&0x3fu));
        } else if(code<=0xffff) {
            emit(0xe0u|(code>>12));
            emit(0x80u|((code>>6)&0x3fu));
            emit(0x80u|(code&0x3fu));
        } else {
            emit(0xf0u|(code>>18));
            emit(0x80u|((code>>12)&0x3fu));
            emit(0x80u|((code>>6)&0x3fu));
            emit(0x80u|(code&0x3fu));
        }
        valid(label.size()<=256,"ImageJ TIFF UTF-8 label exceeds 256 bytes");
    }
    return label;
}

void read_channel_labels(const ClassicTiff& file,const ClassicTiff::Directory& first,
                         const PageLayout& layout,std::uint32_t page_count,Raster& out,
                         Budget& budget,qpx_reader_cancel_v1 cancel) {
    const auto counts_entry=first.field(50838,4),meta_entry=first.field(50839,1);
    valid(bool(counts_entry.type)==bool(meta_entry.type),"Unmatched ImageJ TIFF IJMetadata tags");
    if(!meta_entry.type)return;
    valid(counts_entry.type==4 && counts_entry.count>=1 && counts_entry.count<=65536 &&
          (meta_entry.type==1 || meta_entry.type==7) && meta_entry.count>=4 && meta_entry.count<=4*1024*1024,
          "Invalid ImageJ TIFF IJMetadata tag type or count");
    require(meta_entry.count<=budget.remaining,"ImageJ TIFF IJMetadata exceeds work budget");
    budget.remaining-=meta_entry.count;

    const auto header_bytes=first.at(counts_entry,0);
    valid(header_bytes>=4 && (header_bytes-4)%8==0,"Invalid ImageJ TIFF IJMetadata header length");
    // Bound each increment by the declared byte length before adding it.
    std::uint32_t byte_sum=0;
    for(std::uint32_t i=0;i<counts_entry.count;++i) {
        if((i&4095u)==0)checkpoint(cancel);
        const auto length=first.at(counts_entry,i);
        valid(length<=meta_entry.count-byte_sum,"ImageJ TIFF IJMetadata byte count sum differs");
        byte_sum+=length;
    }
    valid(byte_sum==meta_entry.count,"ImageJ TIFF IJMetadata byte count sum differs");

    const auto* data=file.span(meta_entry.value,meta_entry.count);
    const bool big_endian=std::memcmp(data,"IJIJ",4)==0;
    valid(big_endian || std::memcmp(data,"JIJI",4)==0,"Invalid ImageJ TIFF IJMetadata magic");
    const auto item_limit=counts_entry.count-1;
    const auto header_count=(header_bytes-4)/8;
    std::uint32_t items_seen=0,label_first=0,label_count=0;
    for(std::uint32_t i=0;i<header_count;++i) {
        if((i&4095u)==0)checkpoint(cancel);
        const auto* entry=data+4+8*i;
        const auto type=read_word(entry,4,big_endian),item_count=read_word(entry+4,4,big_endian);
        valid(item_count<=item_limit-items_seen,"ImageJ TIFF IJMetadata item count sum differs");
        if(type==0x6c61626cu) { // labl
            valid(!label_first,"Duplicate ImageJ TIFF labl header entry");
            label_first=items_seen+1; // counts[0] is the header length.
            label_count=item_count;
        }
        items_seen+=item_count;
    }
    valid(items_seen==item_limit,"ImageJ TIFF IJMetadata item count sum differs");
    if(!label_count)return;
    valid(label_count==page_count,"ImageJ TIFF labl count differs from the stack plane count");

    struct ChannelLabel {std::string value;bool consistent=true;};
    std::array<ChannelLabel,max_channels> labels{};
    auto offset=header_bytes;
    for(std::uint32_t i=1;i<counts_entry.count;++i) {
        if(((i-1)&4095u)==0)checkpoint(cancel);
        const auto length=first.at(counts_entry,i);
        if(i>=label_first && i-label_first<label_count) {
            const auto channel=layout.coordinates(i-label_first)[0];
            auto label=decode_label(data+offset,length,big_endian);
            auto& candidate=labels[channel];
            if(label.empty())candidate.consistent=false;
            else if(candidate.value.empty())candidate.value=std::move(label);
            else if(candidate.value!=label)candidate.consistent=false;
        }
        offset+=length;
    }
    for(std::uint32_t channel=0;channel<out.bands;++channel)
        if(labels[channel].consistent && !labels[channel].value.empty())
            out.names[channel]=std::move(labels[channel].value);
}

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
        const auto order=page_order(property(props,"order","czt"));
        for(const auto key:{"xorigin","yorigin","zorigin"})
            valid(numeric<double>(property(props,key,"0"))==0,"ImageJ TIFF requires a zero spatial origin");
        valid(property(props,"inverty","false")=="false" && property(props,"8bitcolor","false")=="false",
              "ImageJ TIFF requires a non-inverted grayscale lattice");
        Raster out;
        out.width=first.number(256);out.height=first.number(257);
        out.bands=axis(props,"channels");out.z_planes=axis(props,"slices");out.timepoints=axis(props,"frames");
        const auto stack_size=std::uint64_t(out.bands)*out.z_planes*out.timepoints;
        valid(out.width && out.height && out.bands<=max_channels && stack_size<=65535 &&
              stack_size==axis(props,"images"),
              "ImageJ TIFF C/Z/T shape does not match the declared image count");
        const auto count=static_cast<std::uint32_t>(stack_size);
        const PageLayout layout{order,{out.bands,out.z_planes,out.timepoints}};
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
        const auto from_interval=interval*seconds_unit(property(props,"tunit","sec"));
        const auto from_fps=fps>0?1.0/fps:0.0;
        valid(std::isfinite(out.pitch_x) && std::isfinite(out.pitch_y) && std::isfinite(out.pitch_z) &&
              std::isfinite(from_interval) && std::isfinite(from_fps),"ImageJ TIFF calibration exceeds binary64");
        if(interval>0 && fps>0)
            valid(std::abs(from_interval-from_fps)<=1e-4*std::max(from_interval,from_fps),
                  "Conflicting ImageJ TIFF finterval and fps time calibration");
        out.frame_seconds=interval>0?from_interval:from_fps;
        for(unsigned i=0;i<out.bands;++i)out.names.push_back("Channel "+std::to_string(i+1));
        read_channel_labels(file,first,layout,count,out,budget,cancel);

        const auto pixels=std::uint64_t(out.width)*std::uint64_t(out.height);
        valid(pixels<=work_limit/out.bytes/count,"ImageJ TIFF decoded stack exceeds its size bound");
        out.raw=budget.array(pixels*out.bytes*count);
        std::uint64_t previous_strip_end=8;
        for(std::uint32_t page=0;page<count;++page) {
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
            const auto [channel,z,t]=layout.coordinates(page);
            const auto plane=std::uint64_t(t)*out.z_planes+z;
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
