#include "qupathxx/raw_image.hpp"
#include "qupathxx/geometry.hpp"
#include "qupathxx/core.hpp"
#include "qupathxx/source_identity.hpp"
#include "atomic_export.hpp"
#include "ascii_case.hpp"
#include "sha256.hpp"
#include "raw_statistics_internal.hpp"
#include "raw_numpy_write.hpp"
#include "reader_file_guard.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace qpx {
bool is_ome_tiff_path(const std::string& path) {
    auto name=std::filesystem::u8path(path).filename().u8string();detail::ascii_lower_in_place(name);
    const auto ext=std::filesystem::u8path(name).extension().u8string();return name.find(".ome.")!=std::string::npos && (ext==".tif" || ext==".tiff" || ext==".tf2" || ext==".tf8" || ext==".btf");
}
namespace {
std::size_t pixels(std::int64_t w,std::int64_t h,std::uint32_t c,SampleType t) {
    constexpr std::uint64_t maximum=256*1024*1024;
    const auto bytes=sample_bytes(t);
    if(w<=0 || h<=0 || !c || c>65536 || std::uint64_t(w)>maximum/(std::uint64_t(c)*bytes+1) ||
       std::uint64_t(h)>maximum/(std::uint64_t(w)*(std::uint64_t(c)*bytes+1))) throw std::length_error("raw region exceeds the 256 MiB samples/validity limit");
    return static_cast<std::size_t>(w*h);
}
void coordinates(const RawImageMetadata& m,const RawRegionRequest& r) {
    if(!r.channels || r.first_channel>=m.channels || r.channels>m.channels-r.first_channel || r.z>=m.z_planes || r.t>=m.timepoints)
        throw std::out_of_range("raw channel/Z/time selection is outside the image");
    const auto& p=r.region;if(p.width<=0 || p.height<=0 || p.level<0 || std::size_t(p.level)>=m.levels.size()) throw std::invalid_argument("invalid raw region dimensions or level");
    const auto d=m.levels[p.level].downsample;if(!std::isfinite(d) || d<1) throw std::invalid_argument("invalid raw pyramid scale");const auto limit=static_cast<long double>(std::numeric_limits<std::int64_t>::max());
    const auto ex=std::ceil(static_cast<long double>(p.width)*d),ey=std::ceil(static_cast<long double>(p.height)*d);
    if(!std::isfinite(ex) || !std::isfinite(ey) || ex>=limit || ey>=limit || p.x>std::numeric_limits<std::int64_t>::max()-std::int64_t(ex) || p.y>std::numeric_limits<std::int64_t>::max()-std::int64_t(ey)) throw std::invalid_argument("raw region coordinate overflow");
}
}
std::size_t sample_bytes(SampleType type) {
    switch(type) {case SampleType::UInt8:case SampleType::Int8:return 1;case SampleType::UInt16:case SampleType::Int16:return 2;
    case SampleType::UInt32:case SampleType::Int32:case SampleType::Float32:return 4;case SampleType::UInt64:case SampleType::Int64:case SampleType::Float64:return 8;}
    throw std::invalid_argument("invalid raw sample type");
}
std::string sample_name(SampleType type) {
    static const char* names[]={"uint8","uint16","int8","int16","uint32","int32","uint64","int64","float32","float64"};
    sample_bytes(type);return names[static_cast<unsigned>(type)];
}
std::size_t RawImageMetadata::payload_bytes() const {auto bytes=sizeof(*this)+64+dimension_order.capacity()+levels.capacity()*sizeof(ImageLevel)+channel_names.capacity()*sizeof(std::string)+timepoints_seconds.capacity()*sizeof(double);for(const auto& name:channel_names) bytes+=name.capacity();return bytes;}
void RawRegionRequest::validate(const RawImageMetadata& m) const {coordinates(m,*this);pixels(region.width,region.height,channels,m.sample_type);}
RawPixelBuffer::RawPixelBuffer(std::int64_t w,std::int64_t h,std::uint32_t c,SampleType t):width_(w),height_(h),channels_(c),type_(t) {
    const auto n=pixels(w,h,c,t);valid_.resize(n);const auto count=n*c;
    switch(t) {
#define QPX_RAW_ALLOC(code,T) case SampleType::code:values_=std::vector<T>(count);break
    QPX_RAW_ALLOC(UInt8,std::uint8_t);QPX_RAW_ALLOC(UInt16,std::uint16_t);QPX_RAW_ALLOC(Int8,std::int8_t);QPX_RAW_ALLOC(Int16,std::int16_t);
    QPX_RAW_ALLOC(UInt32,std::uint32_t);QPX_RAW_ALLOC(Int32,std::int32_t);QPX_RAW_ALLOC(UInt64,std::uint64_t);QPX_RAW_ALLOC(Int64,std::int64_t);
    QPX_RAW_ALLOC(Float32,float);QPX_RAW_ALLOC(Float64,double);
#undef QPX_RAW_ALLOC
    }
}
std::size_t RawPixelBuffer::payload_bytes() const {return valid_.capacity()+std::visit([](const auto& v){return v.capacity()*sizeof(typename std::decay_t<decltype(v)>::value_type);},values_);}
RawPixelBuffer ImageServer::read_raw(const RawRegionRequest&,const std::atomic<bool>*) const {throw std::runtime_error("image reader does not expose raw quantitative samples");}
std::shared_ptr<ImageServer> ImageServer::with_tiff_view(const TiffView&,const std::atomic<bool>*) const {throw std::runtime_error("image reader does not expose TIFF display views");}
ObjectPlane Document::active_plane() const {
    const auto view=server_->raw_view();return view?ObjectPlane{-1,view->z,view->t}:ObjectPlane{};
}
void Document::validate_object_plane(const ObjectPlane& plane) const {
    plane.validate();if(plane==ObjectPlane{})return;
    const auto raw=server_->raw_metadata();
    if(!raw)throw std::invalid_argument("object plane requires a quantitative source");
    if(plane.z>=raw->z_planes || plane.t>=raw->timepoints || (plane.c>=0 && std::uint32_t(plane.c)>=raw->channels))
        throw std::invalid_argument("object plane is unavailable in the source series");
}
bool Document::object_visible(std::uint64_t id) const {
    const auto& plane=find(id).plane;const auto view=server_->raw_view();
    if(!view)return plane==ObjectPlane{};
    return plane.z==view->z && plane.t==view->t && (plane.c==-1 || std::find(view->channels.begin(),view->channels.end(),plane.c)!=view->channels.end());
}
void Document::require_object_raw_plane(std::uint64_t id,std::uint32_t first,std::uint32_t channels,std::uint32_t z,std::uint32_t t) const {
    const auto& plane=find(id).plane;
    if(!plane.matches_raw(first,channels,z,t))
        throw std::invalid_argument("raw analysis selection does not match the object plane");
}
void Document::require_object_display_plane(std::uint64_t id) const {
    if(!object_visible(id))throw std::invalid_argument("object is not on the displayed image plane");
    const auto& plane=find(id).plane;if(plane.c==-1)return;
    const auto view=server_->raw_view();
    // RGB/stain kernels consume the displayed composite. Channel-specific masks
    // must not silently measure another channel mixed into that composite.
    if(!view || std::any_of(view->channels.begin(),view->channels.end(),[&](auto c){return c>=0 && c!=plane.c;}))
        throw std::invalid_argument("channel-specific object requires a matching single-channel display or raw analysis");
}
void Document::adopt_tiff_source(std::shared_ptr<ImageServer> next) {
    if(server_->reader_id()=="ome-zarr"){
        if(!next || next->reader_id()!="ome-zarr" || next->source_locator()!=server_->source_locator() || !next->raw_view())throw std::invalid_argument("Raw view must retain its source");
        const auto old_source=server_->reader_source(),new_source=next->reader_source();
        if(!old_source || !new_source || !detail::same_reader_files(*old_source,*new_source))throw std::runtime_error("Raw source changed; reopen explicitly");
        const auto& a=metadata();const auto& b=next->metadata();if(a.width!=b.width || a.height!=b.height || a.levels.size()!=b.levels.size())throw std::invalid_argument("Raw view lattice changed");
        for(std::size_t i=0;i<a.levels.size();++i)if(a.levels[i].width!=b.levels[i].width || a.levels[i].height!=b.levels[i].height || a.levels[i].downsample!=b.levels[i].downsample)throw std::invalid_argument("Raw view pyramid changed");
        const auto old=server_->raw_view(),fresh=next->raw_view();
        if(old->channels==fresh->channels && old->lower==fresh->lower && old->upper==fresh->upper && old->z==fresh->z && old->t==fresh->t)return;
        validate_axis_source(*next);if(revision_==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Document revision exhausted");
        const bool planes=old->channels!=fresh->channels || old->z!=fresh->z || old->t!=fresh->t;
        server_=std::move(next);++revision_;render_revision_=revision_;if(planes)object_plane_revision_=revision_;
        return;
    }
    const auto previous_view=server_->tiff_view();const auto next_view=next?next->tiff_view():nullptr;
    if(!previous_view || !next_view || next->reader_id()!="tiff" || next->source_locator()!=server_->source_locator()) throw std::invalid_argument("TIFF view changes must retain the same source file");
    if(previous_view->series!=next_view->series) throw std::invalid_argument("open another TIFF series as a separate image/document");
    if(previous_view->quarter_turns_clockwise!=next_view->quarter_turns_clockwise || previous_view->reflect_x!=next_view->reflect_x ||
       !(previous_view->crop==next_view->crop))
        throw std::invalid_argument("TIFF view changes must retain the same image canvas");
    const auto& a=metadata();const auto& b=next->metadata();if(a.width!=b.width || a.height!=b.height || a.levels.size()!=b.levels.size()) throw std::invalid_argument("TIFF view source dimensions changed");
    for(std::size_t i=0;i<a.levels.size();++i) if(a.levels[i].width!=b.levels[i].width || a.levels[i].height!=b.levels[i].height || a.levels[i].downsample!=b.levels[i].downsample) throw std::invalid_argument("TIFF view source pyramid changed");
    const auto old=server_->reader_source(),fresh=next->reader_source();
    if(old && old->primary && fresh && fresh->primary) {const auto& x=*old->primary;const auto& y=*fresh->primary;
        if(x.identity_scheme!=y.identity_scheme || x.identity!=y.identity || x.bytes!=y.bytes || x.modified_token!=y.modified_token || x.change_token!=y.change_token || x.stamp_scheme!=y.stamp_scheme) throw std::runtime_error("TIFF source changed; relink/reopen the image explicitly");}
    if(tiff_view_encode(*previous_view)==tiff_view_encode(*next_view)) return;
    validate_axis_source(*next);
    if(revision_==std::numeric_limits<std::uint64_t>::max()) throw std::overflow_error("document revision exhausted");
    const bool visibility_changed=previous_view->z!=next_view->z || previous_view->t!=next_view->t || previous_view->channels!=next_view->channels;
    server_=std::move(next);++revision_;render_revision_=revision_;
    if(visibility_changed)object_plane_revision_=revision_;
}
void Document::set_tiff_view(const TiffView& view) {
    if(!server_->tiff_view()) throw std::invalid_argument("document does not use the TIFF quantitative reader");
    adopt_tiff_source(server_->with_tiff_view(view));
}
void Document::set_raw_view(const TiffView& view) {
    if(server_->reader_id()=="tiff"){set_tiff_view(view);return;}
    if(server_->reader_id()!="ome-zarr" || !server_->raw_view())throw std::invalid_argument("Document has no supported quantitative view");
    adopt_tiff_source(server_->with_raw_view(view));
}
void TiffView::validate(bool resolved) const {
    if(series>=65536 || z>=65536 || t>=65536) throw std::out_of_range("TIFF series/Z/time index exceeds limits");
    if(quarter_turns_clockwise>3) throw std::invalid_argument("invalid TIFF quarter-turn count");
    if(crop) {
        const auto& c=*crop;
        if(quarter_turns_clockwise || reflect_x || c.x<0 || c.y<0 || c.width<=0 || c.height<=0 ||
           c.width>c.source_width || c.height>c.source_height ||
           c.x>c.source_width-c.width || c.y>c.source_height-c.height)
            throw std::invalid_argument("invalid TIFF crop bounds or transform");
    }
    bool automatic=false,explicit_channel=false;
    for(std::size_t i=0;i<3;++i) {
        if(channels[i]==-2) automatic=true;else explicit_channel=true;
        if(channels[i]<(resolved?-1:-2) || channels[i]>=65536) throw std::invalid_argument("invalid TIFF display channel");
        if(!resolved && std::isnan(lower[i]) && std::isnan(upper[i])) continue;
        if(!std::isfinite(lower[i]) || !std::isfinite(upper[i]) || lower[i]>=upper[i] || !std::isfinite(upper[i]-lower[i])) throw std::invalid_argument("TIFF display range/span must be finite and increasing");
    }
    if(automatic && explicit_channel) throw std::invalid_argument("automatic TIFF channel selection must apply to all colors");
    if(resolved && std::all_of(channels.begin(),channels.end(),[](auto c){return c<0;})) throw std::invalid_argument("TIFF display requires an enabled channel");
}
void TiffOpenOptions::validate() const {view.validate();if(decode_bytes<65536 || decode_bytes>256*1024*1024 || cache_bytes>256*1024*1024) throw std::invalid_argument("TIFF decode/cache budgets must be 64 KiB..256 MiB / 0..256 MiB");}
std::string tiff_view_encode(const TiffView& view) {
    view.validate(true);std::ostringstream out;out.imbue(std::locale::classic());out<<std::setprecision(17)
        <<(view.crop?"qpx.tiff-view/4\n":view.reflect_x?"qpx.tiff-view/3\n":view.quarter_turns_clockwise?"qpx.tiff-view/2\n":"qpx.tiff-view/1\n")<<view.series<<' '<<view.z<<' '<<view.t;
    if(view.quarter_turns_clockwise || view.reflect_x)out<<' '<<view.quarter_turns_clockwise;
    out<<'\n';
    if(view.crop) {
        const auto& c=*view.crop;
        out<<c.x<<' '<<c.y<<' '<<c.width<<' '<<c.height<<' '<<c.source_width<<' '<<c.source_height<<'\n';
    }
    for(std::size_t i=0;i<3;++i) out<<view.channels[i]<<' '<<view.lower[i]<<' '<<view.upper[i]<<'\n';
    const auto text=out.str();Sha256 hash;hash.update(text.data(),text.size());return text+hash.finish();
}
TiffView tiff_view_decode(const std::string& text) {
    if(text.size()<80 || text.size()>4096) throw std::invalid_argument("invalid TIFF view payload length");const auto n=text.size()-64;
    Sha256 hash;hash.update(text.data(),n);if(hash.finish()!=text.substr(n)) throw std::invalid_argument("TIFF view checksum mismatch");
    std::istringstream input(text.substr(0,n));input.imbue(std::locale::classic());std::string header;std::getline(input,header);TiffView view;
    view.reflect_x=header=="qpx.tiff-view/3";
    if((header!="qpx.tiff-view/1" && header!="qpx.tiff-view/2" && header!="qpx.tiff-view/4" && !view.reflect_x) || !(input>>view.series>>view.z>>view.t)) throw std::invalid_argument("invalid TIFF view header");
    if((header=="qpx.tiff-view/2" || view.reflect_x) && !(input>>view.quarter_turns_clockwise)) throw std::invalid_argument("invalid TIFF view rotation");
    if(header=="qpx.tiff-view/4") {
        auto& c=view.crop.emplace();
        if(!(input>>c.x>>c.y>>c.width>>c.height>>c.source_width>>c.source_height))
            throw std::invalid_argument("invalid TIFF crop view");
    }
    for(std::size_t i=0;i<3;++i) if(!(input>>view.channels[i]>>view.lower[i]>>view.upper[i])) throw std::invalid_argument("invalid TIFF view channel");
    input>>std::ws;if(!input.eof()) throw std::invalid_argument("trailing TIFF view data");view.validate(true);if(tiff_view_encode(view)!=text) throw std::invalid_argument("noncanonical TIFF view payload");return view;
}
std::string detail::tiff_view_source_identity(const TiffView& view) {
    auto descriptor=tiff_view_encode(view);
    const auto digest_start=descriptor.size()-64;
    if(view.crop)return "tiff:qpx.tiff-view/4:"+descriptor.substr(digest_start);
    descriptor.resize(digest_start);
    return "tiff:"+descriptor;
}
void save_raw_numpy(const RawPixelBuffer& buffer,const std::string& path,bool replace,const std::atomic<bool>* cancelled) {
    detail::AtomicExportFile file(detail::export_path(path),buffer.payload_bytes()+4096,cancelled);
    detail::write_raw_numpy(file,buffer);
    file.commit(replace);
}
void RawStatisticsKernel::validate_coordinates(const RawImageMetadata& metadata,const RawRegionRequest& request) {coordinates(metadata,request);}
RawRegionStatistics RawStatisticsKernel::run(const ImageServer& server,const RawRegionRequest& r,std::size_t tile,const Roi* mask,std::uint64_t maximum,const std::atomic<bool>* cancelled,Sha256* digest,std::atomic<std::uint64_t>* completed,bool collect_statistics) {
    const auto metadata=server.raw_metadata(cancelled);if(!metadata) throw std::invalid_argument("image has no raw quantitative samples");coordinates(*metadata,r);
    if(tile<16 || tile>1024 || !maximum || maximum>1000000000000ULL || std::uint64_t(r.region.width)>maximum/std::uint64_t(r.region.height)) throw std::length_error("raw statistics exceeds pixel/tile limits");
    const auto d=metadata->levels[r.region.level].downsample;if(d!=std::floor(d)) throw std::invalid_argument("raw statistics requires an integer natural pyramid scale");
    RawRegionStatistics result;result.pixels=std::uint64_t(r.region.width)*r.region.height;if(collect_statistics) {result.finite_samples.resize(r.channels);result.nonfinite_samples.resize(r.channels);result.means.resize(r.channels);result.minima.resize(r.channels);result.maxima.resize(r.channels);}
    for(std::int64_t y=0;y<r.region.height;y+=tile) for(std::int64_t x=0;x<r.region.width;x+=tile) {
        detail::export_checkpoint(cancelled);auto next=r;next.region=RegionRequest(r.region.x+x*std::int64_t(d),r.region.y+y*std::int64_t(d),r.region.level,std::min<std::int64_t>(tile,r.region.width-x),std::min<std::int64_t>(tile,r.region.height-y));const auto block=server.read_raw(next,cancelled);
        if(digest) {
            for(auto value:{next.region.x,next.region.y,next.region.width,next.region.height}) digest->integer(static_cast<std::uint64_t>(value));
            digest->update(block.valid().data(),block.valid().size());
            const std::uint16_t one=1;const bool little=*reinterpret_cast<const unsigned char*>(&one)==1;
            std::visit([&](const auto& values) {
                using T=typename std::decay_t<decltype(values)>::value_type;
                if(little || sizeof(T)==1) digest->update(values.data(),values.size()*sizeof(T));
                else for(const auto& value:values) {const auto* bytes=reinterpret_cast<const unsigned char*>(&value);unsigned char canonical[sizeof(T)];for(std::size_t i=0;i<sizeof(T);++i) canonical[i]=bytes[sizeof(T)-1-i];digest->update(canonical,sizeof(T));}
            },block.storage());
        }
        if(collect_statistics) std::visit([&](const auto& values) {for(std::size_t i=0;i<block.valid().size();++i) {
            if(!block.valid()[i]) continue;const auto bx=i%std::size_t(block.width()),by=i/std::size_t(block.width());
            const auto grid_x=next.region.x/std::int64_t(d)-(next.region.x%std::int64_t(d)<0),grid_y=next.region.y/std::int64_t(d)-(next.region.y%std::int64_t(d)<0);
            if(mask && !mask->contains({(grid_x+double(bx)+.5)*d,(grid_y+double(by)+.5)*d})) continue;++result.valid_pixels;
            for(std::size_t c=0;c<r.channels;++c) {const auto value=static_cast<double>(values[i*r.channels+c]);if(!std::isfinite(value)) {++result.nonfinite_samples[c];continue;}
                const auto count=++result.finite_samples[c];const auto previous=result.means[c].value_or(0);const auto delta=value-previous;
                result.means[c]=std::isfinite(delta)?previous+delta/count:previous*(1-1.0/count)+value/count;
                result.minima[c]=result.minima[c]?std::min(*result.minima[c],value):value;result.maxima[c]=result.maxima[c]?std::max(*result.maxima[c],value):value;
            }
        }},block.storage());
        if(completed) completed->fetch_add(1,std::memory_order_relaxed);
    }return result;
}
RawRegionStatistics raw_region_statistics(const ImageServer& server,const RawRegionRequest& request,std::size_t tile,const Roi* mask,std::uint64_t maximum,const std::atomic<bool>* cancelled) {
    return RawStatisticsKernel::run(server,request,tile,mask,maximum,cancelled);
}
}
