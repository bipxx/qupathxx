#include <filesystem>
#include "reader_file_guard.hpp"
#include "qupathxx/image_server.hpp"
#include "qupathxx/workflow.hpp"
#include <charconv>
#include <cmath>
#include <locale>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string_view>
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
std::vector<std::string> mirax_companions(openslide_t* slide, const std::string& locator) {
    auto directory = std::filesystem::u8path(locator);
    directory.replace_extension();
    const auto count_text = property(slide, "mirax.DATAFILE.FILE_COUNT");
    if (count_text.empty()) throw std::runtime_error("MIRAX is missing the data file count");
    const auto end = count_text.data() + count_text.size();
    int count = 0;
    const auto parsed = std::from_chars(count_text.data(), end, count);
    // Slidedat.ini and the index also count toward the 63-companion source limit.
    if (parsed.ec != std::errc{} || parsed.ptr != end || count < 1 || count > 61)
        throw std::runtime_error("MIRAX data file count is outside the supported range");

    std::vector<std::string> paths{(directory / "Slidedat.ini").u8string()};
    auto add = [&](std::string_view name) {
        if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != name.npos)
            throw std::runtime_error("MIRAX requires named companion files directly inside its slide directory");
        paths.push_back((directory / std::filesystem::u8path(name)).u8string());
    };
    add(property(slide, "mirax.HIERARCHICAL.INDEXFILE"));
    for (int i = 0; i < count; ++i)
        add(property(slide, ("mirax.DATAFILE.FILE_" + std::to_string(i)).c_str()));
    return paths;
}

std::optional<double> calibration(openslide_t* handle, const char* key) {
    const char* value = openslide_get_property_value(handle, key); check(handle);
    if (!value) return std::nullopt;
    std::istringstream stream(value); stream.imbue(std::locale::classic()); double result;
    if (!(stream >> result) || !std::isfinite(result) || result <= 0) return std::nullopt;
    stream >> std::ws;
    return stream.eof() ? std::optional<double>(result) : std::nullopt;
}
class OpenSlideServer final : public ImageServer {
public:
    explicit OpenSlideServer(const std::string& path):locator_(std::filesystem::absolute(std::filesystem::u8path(path)).lexically_normal().u8string()) {
        detail::ReaderFileGuard guard(locator_);
        auto pending = open_handle(locator_);
        FileGuards companions;
        if (property(pending.get(), OPENSLIDE_PROPERTY_NAME_VENDOR) == "mirax") {
            const auto paths = mirax_companions(pending.get(), locator_);
            for (const auto& companion : paths)
                companions.push_back(std::make_unique<detail::ReaderFileGuard>(companion));
            // Reopen with the full set guarded before using metadata or decoded pixels.
            pending.reset();
            pending = open_handle(locator_);
            if (property(pending.get(), OPENSLIDE_PROPERTY_NAME_VENDOR) != "mirax" ||
                mirax_companions(pending.get(), locator_) != paths)
                throw WorkflowInputChanged("MIRAX companion set changed during opening");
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
        guard.verify();
        if (companions.empty()) {
            source_ = make_reader_source("openslide", locator_, "primary_file", guard.version());
        } else {
            std::vector<FileVersion> versions;
            for (const auto& companion : companions) {
                companion->verify();
                versions.push_back(*companion->version());
            }
            source_ = make_compound_reader_source("openslide", locator_, guard.version(), std::move(versions));
        }
        handle_ = pending.release();
    }
    ~OpenSlideServer() override { if (handle_) openslide_close(handle_); }
    const ImageMetadata& metadata() const override { return metadata_; }
    std::string reader_id() const override {return "openslide";}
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
                throw WorkflowInputChanged("MIRAX source files changed; reopen the slide");
        }
        PixelBuffer result(r.width,r.height);
        std::vector<std::uint32_t> argb(result.bytes().size()/4);
        openslide_read_region(handle_,argb.data(),r.x,r.y,r.level,r.width,r.height); check(handle_);
        for (const auto& guard : guards) guard->verify();
        unpack_argb(argb,result); return result;
    }
    void close() override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (handle_) { openslide_close(handle_); handle_ = nullptr; }
        closed_.store(true);
    }
    bool closed() const override { return closed_.load(); }
private:
    std::string locator_;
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
std::shared_ptr<ImageServer> open_scanner_tiff_for_nominal_rgb(const std::string&) {return {};}
}
}
#endif
