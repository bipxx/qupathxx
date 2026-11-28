#include <filesystem>
#include "ascii_case.hpp"
#include "reader_file_guard.hpp"
#include "reader_registry.hpp"
#include "sha256.hpp"
#include "qupathxx/image_server.hpp"
#include "qupathxx/workflow.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace qpx {
namespace {
constexpr std::string_view bounds_prefix="openslide-bounds-v1:";
constexpr std::string_view full_prefix="openslide-full-v1:";
bool is_saved_view(const std::string& id,std::string_view prefix) noexcept {
    return id.size()==prefix.size()+64 && id.compare(0,prefix.size(),prefix)==0 &&
           std::all_of(id.begin()+prefix.size(),id.end(),[](char c){
               return (c>='0' && c<='9') || (c>='a' && c<='f');
           });
}
}
bool detail::is_qupath_openslide_view(const std::string& id) noexcept {
    return is_qupath_openslide_bounds_view(id) || is_saved_view(id,full_prefix);
}
bool detail::is_qupath_openslide_bounds_view(const std::string& id) noexcept {
    return is_saved_view(id,bounds_prefix);
}
}

#ifdef QUPATHXX_HAS_OPENSLIDE
#include <openslide.h>

namespace qpx {
namespace {
void check(openslide_t* handle) {
    if (const char* error = openslide_get_error(handle)) throw std::runtime_error(std::string("OpenSlide: ") + error);
}
using SlideHandle = std::unique_ptr<openslide_t, decltype(&openslide_close)>;
using FileGuards = std::vector<std::unique_ptr<detail::ReaderFileGuard>>;

SlideHandle open_handle(const std::string& locator) {
    SlideHandle slide(openslide_open(locator.c_str()), &openslide_close);
    if (!slide) throw std::runtime_error("OpenSlide cannot open or recognize: " + locator);
    check(slide.get());
    return slide;
}
std::string_view property(openslide_t* slide, const char* name) {
    const char* value = openslide_get_property_value(slide, name);
    check(slide);
    return value ? std::string_view(value) : std::string_view{};
}
bool plain_companion_name(std::string_view name) {
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == name.npos;
}
int positive_count(std::string_view text) {
    if (text.empty()) return 0;
    const auto end = text.data() + text.size();
    int count = 0;
    const auto parsed = std::from_chars(text.data(), end, count);
    return parsed.ec == std::errc{} && parsed.ptr == end && count > 0 ? count : 0;
}
std::vector<std::string> mirax_companions(openslide_t* slide, const std::string& locator) {
    auto directory = std::filesystem::u8path(locator);
    directory.replace_extension();
    const int count = positive_count(property(slide, "mirax.DATAFILE.FILE_COUNT"));
    // Slidedat.ini and the index also count toward the 63-companion source limit.
    if (count < 1 || count > 61)
        throw std::runtime_error("MIRAX data file count is outside the supported range");

    std::vector<std::string> paths{(directory / "Slidedat.ini").u8string()};
    auto add = [&](std::string_view name) {
        if (!plain_companion_name(name))
            throw std::runtime_error("MIRAX requires named companion files directly inside its slide directory");
        paths.push_back((directory / std::filesystem::u8path(name)).u8string());
    };
    add(property(slide, "mirax.HIERARCHICAL.INDEXFILE"));
    for (int i = 0; i < count; ++i)
        add(property(slide, ("mirax.DATAFILE.FILE_" + std::to_string(i)).c_str()));
    return paths;
}

std::vector<std::string> hamamatsu_companions(openslide_t* slide, const std::filesystem::path& directory, bool vms) {
    const auto jpeg_cols = property(slide, "hamamatsu.NoJpegColumns");
    const auto jpeg_rows = property(slide, "hamamatsu.NoJpegRows");
    // OpenSlide uses one slot for VMU. Confirm the layout from decoder
    // properties so a VMS file renamed to .vmu cannot omit other slots.
    if (!vms && (!jpeg_cols.empty() || !jpeg_rows.empty() ||
                 property(slide, "hamamatsu.BitsPerPixel") != "36" ||
                 property(slide, "hamamatsu.PixelOrder") != "RGB")) return {};
    const int cols = vms ? positive_count(jpeg_cols) : 1;
    const int rows = vms ? positive_count(jpeg_rows) : 1;
    if (!cols || !rows || rows > 62 / cols) return {};

    std::vector<std::string> paths;
    auto add = [&](std::string_view name) {
        // The published property is the literal INI value. Escaped and nested
        // names need their own observation contract.
        if (!plain_companion_name(name)) return false;
        paths.push_back((directory / std::filesystem::u8path(name)).u8string());
        return true;
    };
    if (!add(property(slide, "hamamatsu.MapFile"))) return {};
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            const auto position = std::to_string(col) + "," + std::to_string(row) + ")";
            auto name = property(slide, ("hamamatsu.ImageFile(" + position).c_str());
            if (name.empty()) name = property(slide, ("hamamatsu.ImageFile(0," + position).c_str());
            if (name.empty() && !row && !col) {
                name = property(slide, "hamamatsu.ImageFile");
                if (name.empty()) name = property(slide, "hamamatsu.ImageFile(0)");
            }
            // OpenSlide has already validated that each decoded grid slot is unique.
            if (!add(name)) return {};
        }
    }
    const auto macro = property(slide, "hamamatsu.MacroImage");
    if (!macro.empty() && !add(macro)) return {};
    const auto hints = vms ? property(slide, "hamamatsu.OptimisationFile") : std::string_view{};
    if (!hints.empty()) {
        if (!add(hints)) return {};
        std::error_code error;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(paths.back()), error)) return {};
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    return paths.size() <= 63 ? paths : std::vector<std::string>{};
}

std::vector<std::string> slide_companions(openslide_t* slide, const std::string& locator) {
    const auto vendor = property(slide, OPENSLIDE_PROPERTY_NAME_VENDOR);
    if (vendor == "mirax") return mirax_companions(slide, locator);
    if (vendor == "hamamatsu") {
        const auto path = std::filesystem::u8path(locator);
        auto extension = path.extension().u8string();
        detail::ascii_lower_in_place(extension);
        if (extension == ".vms" || extension == ".vmu")
            return hamamatsu_companions(slide, path.parent_path(), extension == ".vms");
    }
    return {};
}

std::optional<double> calibration(openslide_t* handle, const char* key) {
    const char* value = openslide_get_property_value(handle, key); check(handle);
    if (!value) return std::nullopt;
    std::istringstream stream(value); stream.imbue(std::locale::classic()); double result;
    if (!(stream >> result) || !std::isfinite(result) || result <= 0) return std::nullopt;
    stream >> std::ws;
    return stream.eof() ? std::optional<double>(result) : std::nullopt;
}
struct BoundsView {
    std::int64_t x, y, width, height;
};
enum class SlideView { Native, QuPathFull, QuPathBounds };

std::optional<BoundsView> qupath_bounds(openslide_t* slide,const ImageMetadata& full) {
    const char* keys[]{OPENSLIDE_PROPERTY_NAME_BOUNDS_X,OPENSLIDE_PROPERTY_NAME_BOUNDS_Y,
                       OPENSLIDE_PROPERTY_NAME_BOUNDS_WIDTH,OPENSLIDE_PROPERTY_NAME_BOUNDS_HEIGHT};
    std::string_view values[4];
    for(std::size_t i=0;i<4;++i) {
        values[i]=property(slide,keys[i]);
        if(values[i].empty())return {};
    }
    std::int64_t numbers[4];
    for(std::size_t i=0;i<4;++i) {
        const auto end=values[i].data()+values[i].size();
        const auto parsed=std::from_chars(values[i].data(),end,numbers[i]);
        if(parsed.ec!=std::errc{} || parsed.ptr!=end)
            throw std::invalid_argument("invalid OpenSlide bounding box");
    }
    const auto [x,y,w,h]=numbers;
    if(full.width>std::numeric_limits<std::int32_t>::max() ||
       full.height>std::numeric_limits<std::int32_t>::max() ||
       x<0 || y<0 || w<=0 || h<=0 || w>full.width || h>full.height ||
       x>full.width-w || y>full.height-h)
        throw std::invalid_argument("OpenSlide bounding box is outside the slide");
    if(!x && !y && w==full.width && h==full.height)return {};
    return BoundsView{x,y,w,h};
}

unsigned qupath_background(openslide_t* slide) {
    unsigned background=0;
    auto color=property(slide,OPENSLIDE_PROPERTY_NAME_BACKGROUND_COLOR);
    if(!color.empty() && color.front()=='#')color.remove_prefix(1);
    if(!color.empty()) {
        const auto end=color.data()+color.size();
        const auto parsed=std::from_chars(color.data(),end,background,16);
        if(color.size()!=6 || parsed.ec!=std::errc{} || parsed.ptr!=end)
            throw std::invalid_argument("invalid OpenSlide display background");
    }
    return background;
}

void display_sample(std::uint32_t pixel,unsigned background,std::uint8_t* rgba) {
    const auto alpha=pixel>>24;
    for(unsigned channel=0;channel<3;++channel) {
        const auto shift=16-8*channel;
        const auto sample=(pixel>>shift)&255u;
        const auto component=(background>>shift)&255u;
        rgba[channel]=static_cast<std::uint8_t>(std::min(255u,sample+(component*(255u-alpha)+127u)/255u));
    }
    rgba[3]=255;
}

// Return the range of requested sample indices inside the saved view.
std::pair<std::int64_t,std::int64_t> crop_axis(std::int64_t start,std::int64_t count,
                                             std::int64_t step,std::int64_t extent) {
    if(start>=extent || start<=-count*step)return {};
    const auto first=start<0?1+(-start-1)/step:0;
    if(first>=count)return {};
    const auto origin=start+first*step;
    if(origin>=extent)return {};
    return {first,first+std::min(count-first,1+(extent-origin-1)/step)};
}

class OpenSlideServer final : public ImageServer {
public:
    explicit OpenSlideServer(const std::string& path,SlideView mode=SlideView::Native,const std::string& expected_view={})
        :locator_(std::filesystem::absolute(std::filesystem::u8path(path)).lexically_normal().u8string()) {
        detail::ReaderFileGuard guard(locator_);
        auto pending = open_handle(locator_);
        FileGuards companions;
        const auto paths = slide_companions(pending.get(), locator_);
        if (!paths.empty()) {
            for (const auto& companion : paths)
                companions.push_back(std::make_unique<detail::ReaderFileGuard>(companion));
            // Reopen with the full set guarded before using metadata or decoded pixels.
            pending.reset();
            pending = open_handle(locator_);
            if (slide_companions(pending.get(), locator_) != paths)
                throw WorkflowInputChanged("OpenSlide companion set changed during opening");
        }
        auto count = openslide_get_level_count(pending.get()); check(pending.get());
        if (count <= 0) throw std::runtime_error("OpenSlide returned no pyramid levels");
        for (std::int32_t i = 0; i < count; ++i) {
            std::int64_t w, h; openslide_get_level_dimensions(pending.get(),i,&w,&h); check(pending.get());
            double scale = openslide_get_level_downsample(pending.get(),i); check(pending.get());
            if (w <= 0 || h <= 0 || !std::isfinite(scale) || scale <= 0) throw std::runtime_error("invalid pyramid metadata");
            metadata_.levels.push_back({w,h,scale});
        }
        metadata_.width = metadata_.levels[0].width; metadata_.height = metadata_.levels[0].height;
        metadata_.pixel_width_um = calibration(pending.get(), OPENSLIDE_PROPERTY_NAME_MPP_X);
        metadata_.pixel_height_um = calibration(pending.get(), OPENSLIDE_PROPERTY_NAME_MPP_Y);
        const auto vendor = property(pending.get(), OPENSLIDE_PROPERTY_NAME_VENDOR);
        metadata_.vendor = vendor.empty() ? "unknown" : std::string(vendor);
        if(mode==SlideView::QuPathBounds)bounds_=qupath_bounds(pending.get(),metadata_);
        if(mode!=SlideView::Native)background_=qupath_background(pending.get());
        if(bounds_) {
            const auto& view=*bounds_;
            metadata_.width=view.width;
            metadata_.height=view.height;
            for(auto& level:metadata_.levels) {
                if(level.downsample<1 || std::floor(level.downsample)!=level.downsample ||
                   level.downsample>std::min(view.width,view.height))
                    throw std::invalid_argument("OpenSlide bounds view requires integer pyramid scales that fit the bounds");
                const auto step=static_cast<std::int64_t>(level.downsample);
                level.width=view.width/step;
                level.height=view.height/step;
            }
            Sha256 identity;
            for(auto value:{view.x,view.y,view.width,view.height,std::int64_t(*background_)})
                identity.integer(value);
            reader_=std::string(bounds_prefix)+identity.finish();
        } else if(background_) {
            Sha256 identity;
            for(auto value:{metadata_.width,metadata_.height,std::int64_t(*background_)})
                identity.integer(value);
            reader_=std::string(full_prefix)+identity.finish();
        }
        if(!expected_view.empty() && expected_view!=reader_)
            throw std::invalid_argument("OpenSlide bounds or display background differ from the saved view");
        guard.verify();
        if (companions.empty()) {
            source_ = make_reader_source(reader_, locator_, "primary_file", guard.version());
        } else {
            std::vector<FileVersion> versions;
            for (const auto& companion : companions) {
                companion->verify();
                versions.push_back(*companion->version());
            }
            source_ = make_compound_reader_source(reader_, locator_, guard.version(), std::move(versions));
        }
        handle_ = pending.release();
    }
    ~OpenSlideServer() override { if (handle_) openslide_close(handle_); }
    const ImageMetadata& metadata() const override { return metadata_; }
    std::string reader_id() const override {return reader_;}
    std::string source_locator() const override {return locator_;}
    std::shared_ptr<const ReaderSource> reader_source() const override {return source_;}
    PixelBuffer read_region(const RegionRequest& r) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!handle_) throw std::runtime_error("image server is closed");
        validate_region(metadata_,r);
        FileGuards guards;
        if (!source_->companions.empty()) {
            auto observed = *source_;
            guards.push_back(std::make_unique<detail::ReaderFileGuard>(observed.primary->path));
            observed.primary = guards.back()->version();
            for (auto& companion : observed.companions) {
                guards.push_back(std::make_unique<detail::ReaderFileGuard>(companion.path));
                companion = *guards.back()->version();
            }
            if (!detail::same_reader_files(*source_, observed))
                throw WorkflowInputChanged("OpenSlide source files changed; reopen the slide");
        }
        PixelBuffer result(r.width,r.height);
        if(bounds_) {
            read_bounds(r,result);
            for(const auto& guard:guards)guard->verify();
            return result;
        }
        std::vector<std::uint32_t> argb(result.bytes().size()/4);
        openslide_read_region(handle_,argb.data(),r.x,r.y,r.level,r.width,r.height); check(handle_);
        for (const auto& guard : guards) guard->verify();
        if(background_)display_full(r,argb,result);
        else unpack_argb(argb,result);
        return result;
    }
    void close() override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (handle_) { openslide_close(handle_); handle_ = nullptr; }
        closed_.store(true);
    }
    bool closed() const override { return closed_.load(); }
private:
    void display_full(const RegionRequest& request,const std::vector<std::uint32_t>& argb,PixelBuffer& result) const {
        const long double scale=metadata_.levels[request.level].downsample;
        auto& rgba=result.writable_bytes();
        for(std::int64_t row=0;row<request.height;++row) {
            const auto y=request.y+row*scale;
            if(y<0 || y>=metadata_.height)continue;
            for(std::int64_t col=0;col<request.width;++col) {
                const auto x=request.x+col*scale;
                if(x<0 || x>=metadata_.width)continue;
                const auto i=row*request.width+col;
                display_sample(argb[i],*background_,rgba.data()+4*i);
            }
        }
    }

    void read_bounds(const RegionRequest& request,PixelBuffer& result) const {
        const auto& view=*bounds_;
        const auto& level=metadata_.levels[request.level];
        const auto step=static_cast<std::int64_t>(level.downsample);
        const auto [left,right]=crop_axis(request.x,request.width,step,level.width*step);
        const auto [top,bottom]=crop_axis(request.y,request.height,step,level.height*step);
        if(left==right || top==bottom)return;
        const auto x=request.x+left*step+view.x;
        const auto y=request.y+top*step+view.y;
        const auto width=right-left,height=bottom-top;
        std::vector<std::uint32_t> argb(region_byte_count(width,height)/4);
        openslide_read_region(handle_,argb.data(),x,y,request.level,width,height);
        check(handle_);
        auto& rgba=result.writable_bytes();
        for(std::int64_t row=0;row<height;++row) {
            for(std::int64_t col=0;col<width;++col) {
                const auto output=4*((top+row)*request.width+left+col);
                display_sample(argb[row*width+col],*background_,rgba.data()+output);
            }
        }
    }
    std::string locator_;
    std::string reader_="openslide";
    std::optional<BoundsView> bounds_;
    std::optional<unsigned> background_;
    std::shared_ptr<const ReaderSource> source_;
    openslide_t* handle_ = nullptr;
    std::atomic<bool> closed_{false};
    ImageMetadata metadata_;
    mutable std::mutex mutex_;
};
}
bool has_openslide() { return true; }
std::shared_ptr<ImageServer> open_slide(const std::string& path) { return std::make_shared<OpenSlideServer>(path); }
namespace detail {
std::shared_ptr<ImageServer> open_qupath_openslide_view(const std::string& path,bool apply_bounds) {
    return std::make_shared<OpenSlideServer>(path,apply_bounds?SlideView::QuPathBounds:SlideView::QuPathFull);
}
std::shared_ptr<ImageServer> reopen_qupath_openslide_view(const std::string& path,const std::string& expected_view) {
    const auto mode=is_qupath_openslide_bounds_view(expected_view)?SlideView::QuPathBounds:SlideView::QuPathFull;
    return std::make_shared<OpenSlideServer>(path,mode,expected_view);
}
std::shared_ptr<ImageServer> open_scanner_tiff_for_nominal_rgb(const std::string& path) {
    const auto absolute=std::filesystem::absolute(std::filesystem::u8path(path)).lexically_normal().u8string();
    const ReaderFileGuard guard(absolute);
    const char* detected=openslide_detect_vendor(absolute.c_str());
    const std::string_view vendor=detected?detected:"";
    auto server=(vendor=="huron" || vendor=="trestle")?open_slide(absolute):nullptr;
    guard.verify();
    if(server && server->metadata().vendor!=vendor)
        throw WorkflowInputChanged("TIFF vendor changed during nominal RGB source selection");
    return server;
}
}
}
#else
namespace qpx {
bool has_openslide() { return false; }
std::shared_ptr<ImageServer> open_slide(const std::string&) { throw std::runtime_error("rebuild with QUPATHXX_BUILD_OPENSLIDE=ON and OpenSlide_ROOT pointing to an SDK"); }
namespace detail {
std::shared_ptr<ImageServer> open_qupath_openslide_view(const std::string& path,bool) {
    return open_slide(path);
}
std::shared_ptr<ImageServer> reopen_qupath_openslide_view(const std::string& path,const std::string&) {
    return open_slide(path);
}
std::shared_ptr<ImageServer> open_scanner_tiff_for_nominal_rgb(const std::string&) {return {};}
}
}
#endif
