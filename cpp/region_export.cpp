#include "qupathxx/region_export.hpp"
#include "qupathxx/workflow.hpp"
#include "qupathxx/project.hpp"
#include "atomic_export_directory.hpp"
#include "export_output.hpp"
#include "format_import_internal.hpp"
#include "format_plugin_loader.hpp"
#include "qupathxx/directory_store.hpp"
#include "raw_numpy_write.hpp"
#include "ome_zarr_internal.hpp"
#include "project_database_output.hpp"
#include "project_export_guard.hpp"
#include "project_source_internal.hpp"
#include "reader_plugin.hpp"
#include "reader_registry.hpp"
#include "sha256.hpp"
#include "stored_zip_read.hpp"
#include "strict_json.hpp"
#include "tiff_metadata_export.hpp"
#include "workflow_input.hpp"
#include "utf8_text.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <cstring>
#include <thread>

namespace qpx {
namespace {
using Json = nlohmann::json;
constexpr std::size_t bundle_array_limit=256u*1024*1024;
constexpr std::size_t bundle_receipt_limit=4u*1024*1024;
constexpr std::size_t bundle_framing_limit=4096;
void guard_project_region_output(const detail::WorkflowInput& input,const Project& project,
                                 const std::vector<ProjectImage>& catalog,const std::string& output,
                                 const std::atomic<bool>* cancelled) {
    input.verify(false,cancelled);
    detail::guard_project_database_output(input.path(),"",output);
    detail::guard_project_export_output(project,catalog,output,cancelled);
}
class SourceCapture {
    ReaderSource source_;
    std::vector<std::unique_ptr<detail::ReaderFileGuard>> guards_;
    std::shared_ptr<const DirectoryStoreSnapshot> store_;
    std::shared_ptr<const OmeZarrSource> native_zarr_;

  public:
    SourceCapture(const ImageServer& server, const ReaderSource& source, const std::atomic<bool>* cancelled)
        : source_(source) {
        source_.validate();
        if (source_.scope == "directory_store") {
            if (server.reader_id() == "ome-zarr") {
                native_zarr_ = detail::capture_native_ome_zarr_source(server);
                if (!native_zarr_ || native_zarr_->directory() != source_.locator ||
                    native_zarr_->sha256() != source_.directory_sha256)
                    throw std::invalid_argument("Raw directory export requires an identified OME-Zarr source");
            } else {
                store_ = detail::capture_native_reader_plugin_store(server);
                if (!store_ || store_->directory() != source_.locator ||
                    store_->observed_sha256() != source_.directory_sha256)
                    throw std::invalid_argument("Raw directory export requires an identified native store");
            }
            verify(cancelled);
            return;
        }
        if (!source_.primary ||
            (source_.scope != "single_file" && source_.scope != "compound_files"))
            throw std::invalid_argument("Raw file export requires an observed file or companion set");
        guards_.reserve(source_.companions.size() + 1);
        guards_.push_back(std::make_unique<detail::ReaderFileGuard>(source_.primary->path));
        for (const auto& file : source_.companions) {
            workflow_checkpoint(cancelled);
            guards_.push_back(std::make_unique<detail::ReaderFileGuard>(file.path));
        }
        auto current = source_;
        current.primary = guards_[0]->version();
        for (std::size_t i = 1; i < guards_.size(); ++i)
            current.companions[i - 1] = *guards_[i]->version();
        if (!detail::same_reader_files(source_, current))
            throw WorkflowInputChanged("Raw export source changed before capture");
        verify(cancelled);
    }
    void verify(const std::atomic<bool>* cancelled) const {
        if (native_zarr_)
            native_zarr_->require_current(cancelled);
        if (store_)
            store_->require_current(cancelled);
        for (const auto& guard : guards_) {
            workflow_checkpoint(cancelled);
            try {
                guard->verify();
            } catch (const std::exception& e) {
                throw WorkflowInputChanged(std::string("Raw export source changed: ") + e.what());
            }
        }
    }
    const OmeZarrSource* native_zarr() const { return native_zarr_.get(); }
    void protect(const std::string& output) const {
        std::vector<std::string> paths{source_.primary->path};
        if (source_.scope == "directory_store")
            paths.push_back(source_.locator);
        for (const auto& file : source_.companions)
            paths.push_back(file.path);
        detail::guard_export_output(output, paths);
    }
};
bool default_tiff(const TiffOpenOptions& t) {
    return !t.view.series && !t.view.z && !t.view.t &&
           t.view.channels == std::array<std::int32_t, 3>{-2, -2, -2} &&
           std::all_of(t.view.lower.begin(), t.view.lower.end(),
                       [](double v) { return std::isnan(v); }) &&
           std::all_of(t.view.upper.begin(), t.view.upper.end(),
                       [](double v) { return std::isnan(v); }) &&
           t.decode_bytes == 64u * 1024 * 1024 && t.cache_bytes == 64u * 1024 * 1024;
}
std::optional<double> output_spacing(std::optional<double> base, double downsample) {
    if (!base)
        return {};
    const double spacing = *base * downsample;
    if (!std::isfinite(spacing) || spacing <= 0)
        throw std::invalid_argument("OME-Zarr selected level pixel spacing is outside the physical calibration range");
    return spacing;
}
Json project_source_json(const RawRegionProjectSource& source) {
    return {{"project_id",source.project_id},{"project_sha256",source.project_sha256},
            {"generation",source.generation},{"image_id",source.image_id}};
}
Json project_axes_json(const RawRegionProjectAxes& axes) {
    const auto quantity=[](std::optional<double> value) {return value?Json(*value):Json(nullptr);};
    return {{"z_spacing_um",quantity(axes.z_spacing_um)},{"z_position_um",quantity(axes.z_position_um)},
            {"timepoint_seconds",quantity(axes.timepoint_seconds)}};
}
Json project_xy_json(const RawRegionProjectXY& xy) {
    return {{"base_pixel_width_um",xy.base_pixel_width_um?Json(*xy.base_pixel_width_um):Json(nullptr)},
            {"base_pixel_height_um",xy.base_pixel_height_um?Json(*xy.base_pixel_height_um):Json(nullptr)}};
}
Json acquisition_channel_times_json(const std::vector<std::optional<double>>& times) {
    auto result=Json::array();
    for(const auto time:times)result.push_back(time?Json(*time):Json(nullptr));
    return result;
}
Json bundle_receipt(const RawRegionExportReport& report) {
    const auto& meta=*report.metadata;
    const auto& level=meta.levels.at(std::size_t(report.request.region.level));
    Json calibration{{"level_downsample", level.downsample}};
    if(meta.pixel_width_um)calibration["base_pixel_width_um"]=*meta.pixel_width_um;
    if(meta.pixel_height_um)calibration["base_pixel_height_um"]=*meta.pixel_height_um;
    if(meta.z_spacing_um)calibration["z_spacing_um"]=*meta.z_spacing_um;
    if(meta.time_interval_seconds)calibration["time_interval_seconds"]=*meta.time_interval_seconds;
    return Json{{"schema", report.project?"qpx.raw-region-bundle/3":"qpx.raw-region-bundle/2"}, {"array", "raw.npy"},
                {"region", Json::parse(raw_region_export_report_json(report))},
                {"reader_source", Json::parse(reader_source_json(*report.source))},
                {"calibration", std::move(calibration)}};
}
std::string sha256(std::string_view bytes) {
    Sha256 digest;
    digest.update(bytes.data(),bytes.size());
    return digest.finish();
}
[[noreturn]] void invalid_bundle(const char* reason) {
    throw std::invalid_argument(std::string("Invalid raw region bundle: ")+reason);
}
void verify_bundle_project(const Json& project) {
    const auto hex=[&](const char* key,std::size_t length) {
        const auto* value=project.at(key).get_ptr<const std::string*>();
        return value && value->size()==length && value->find_first_not_of("0123456789abcdef")==std::string::npos;
    };
    const auto positive=[&](const char* key) {
        const auto& value=project.at(key);
        return value.is_number_unsigned() && value.get<std::uint64_t>()>0;
    };
    if(!project.is_object() || project.size()!=4 || !project.contains("project_id") ||
       !project.contains("project_sha256") || !project.contains("generation") || !project.contains("image_id") ||
       !hex("project_id",32) || !hex("project_sha256",64) || !positive("generation") || !positive("image_id") ||
       project.at("generation").get<std::uint64_t>()>std::uint64_t(std::numeric_limits<std::int64_t>::max()))
        invalid_bundle("invalid project source");
}
void verify_bundle_project_axes(const Json& region) {
    const auto& axes=region.at("project_axes");
    if(!axes.is_object() || axes.size()!=3 || !axes.contains("z_spacing_um") ||
       !axes.contains("z_position_um") || !axes.contains("timepoint_seconds"))
        invalid_bundle("invalid project axis calibration");
    for(const auto& value:axes)
        if(!value.is_null() && (!value.is_number() || !std::isfinite(value.get<double>())))
            invalid_bundle("invalid project axis calibration");
    const auto& spacing=axes.at("z_spacing_um");
    const auto& position=axes.at("z_position_um");
    const auto& z=region.at("z");
    if(!z.is_number_unsigned() || z.get<std::uint64_t>()>std::numeric_limits<std::uint32_t>::max() ||
       spacing.is_null()!=position.is_null() ||
       (!spacing.is_null() && (spacing.get<double>()<=0 ||
         position.get<double>()!=spacing.get<double>()*z.get<std::uint32_t>())))
        invalid_bundle("inconsistent project Z calibration");
}
void verify_bundle_project_xy(const Json& xy) {
    if(!xy.is_object() || xy.size()!=2 || !xy.contains("base_pixel_width_um") ||
       !xy.contains("base_pixel_height_um"))
        invalid_bundle("invalid project XY calibration");
    for(const auto& value:xy)
        if(!value.is_null() && (!value.is_number() || !std::isfinite(value.get<double>()) ||
                                value.get<double>()<=0))
            invalid_bundle("invalid project XY calibration");
}
std::uint64_t bundle_integer(const Json& region,const char* key) {
    const auto& number=region.at(key);
    if(!number.is_number_unsigned())invalid_bundle("invalid array dimensions or count");
    return number.get<std::uint64_t>();
}
SampleType bundle_type(const Json& region) {
    const auto& name=region.at("dtype");
    for(const auto type:{SampleType::UInt8,SampleType::Int8,SampleType::UInt16,SampleType::Int16,
                         SampleType::UInt32,SampleType::Int32,SampleType::UInt64,SampleType::Int64,
                         SampleType::Float32,SampleType::Float64})
        if(name==sample_name(type))return type;
    invalid_bundle("unknown sample type");
}
struct NumpyHeader {
    std::string bytes;
    void write(const char* data,std::size_t size) { bytes.append(data,size); }
};
void verify_bundle_array(detail::stored_zip::Input& input,const detail::stored_zip::Member& member,
                         const Json& receipt,bool bound,const std::atomic<bool>* cancelled,
                         detail::AtomicExportFile* output) {
    const auto& region=receipt.at("region");
    const auto width=bundle_integer(region,"width"),height=bundle_integer(region,"height");
    const auto channels=bundle_integer(region,"channels"),valid=bundle_integer(region,"valid_pixels");
    const auto sample=bundle_type(region);
    const auto schema=region.at("schema");
    const bool structured=schema=="qpx.raw-region/3";
    if((structured && region.value("array_layout",std::string{})!="values-valid") ||
       (!structured && (region.contains("array_layout") || (schema!="qpx.raw-region/1" && schema!="qpx.raw-region/2"))))
        invalid_bundle("unsupported raw region layout");
    if(!width || !height || !channels || width>bundle_array_limit/height ||
       channels>bundle_array_limit/sample_bytes(sample))
        invalid_bundle("array dimensions exceed bounds");
    if(region.contains("acquisition_channel_times_seconds")) {
        const auto& times=region.at("acquisition_channel_times_seconds");
        if(!bound || region.contains("acquisition_timepoint_seconds") || !times.is_array() ||
           times.size()!=channels || channels>65536 ||
           std::all_of(times.begin(),times.end(),[](const Json& value){return value.is_null();}) ||
           std::any_of(times.begin(),times.end(),[](const Json& value){
               return !value.is_null() && (!value.is_number() || !std::isfinite(value.get<double>()));
           }))
            invalid_bundle("invalid acquisition channel timestamp table");
    }
    const auto pixels=width*height;
    const auto stride=static_cast<std::size_t>(channels)*sample_bytes(sample)+(structured?1:0);
    if(pixels>bundle_array_limit/stride || valid>pixels || member.size<10)
        invalid_bundle("array extent or validity count exceeds bounds");
    const auto prefix=input.record<10>();
    const auto header_size=detail::stored_zip::read_little(prefix.data()+8,2);
    if(header_size>bundle_framing_limit || header_size>member.size-prefix.size())
        invalid_bundle("invalid NPY header extent");
    std::string header(prefix.data(),prefix.size());
    header.resize(prefix.size()+header_size);
    input.read(header.data()+prefix.size(),header_size);
    auto type=detail::numpy_sample_descriptor(sample);
    const auto xy=std::to_string(height)+", "+std::to_string(width);
    const auto c=std::to_string(channels);
    bool matches=false;
    for(const char order:{'<','>'}) {
        if(sample_bytes(sample)>1)type[0]=order;
        NumpyHeader expected;
        detail::write_numpy_header(expected,structured?"[('values', '"+type+"', ("+c+",)), ('valid', '|b1')]":"'"+type+"'",
                                   structured?xy:xy+", "+c);
        matches=matches || expected.bytes==header;
    }
    auto remaining=member.size-header.size();
    if(!matches || remaining!=pixels*stride)
        invalid_bundle("NPY type, shape or extent differs from the receipt");
    Sha256 digest;
    detail::stored_zip::Checksum checksum{cancelled};
    if(bound)checksum.digest=&digest;
    checksum.write(header.data(),header.size());
    if(output)output->write(header.data(),header.size());
    std::array<char,65536> bytes{};
    std::size_t next_valid=stride-1;
    std::uint64_t observed_valid=0;
    while(remaining) {
        const auto count=std::min(remaining,bytes.size());
        input.read(bytes.data(),count);
        checksum.write(bytes.data(),count);
        if(structured) {
            for(;next_valid<count;next_valid+=stride) {
                const auto bit=static_cast<unsigned char>(bytes[next_valid]);
                if(bit>1)invalid_bundle("NPY validity contains a non-Boolean byte");
                observed_valid+=bit;
            }
            next_valid-=count;
        }
        if(output)output->write(bytes.data(),count);
        remaining-=count;
    }
    if(~checksum.crc!=member.crc)invalid_bundle("NPY CRC differs");
    if(bound && digest.finish()!=receipt.at("array_sha256"))invalid_bundle("NPY digest differs");
    if(structured && observed_valid!=valid)invalid_bundle("NPY validity count differs from the receipt");
}
} // namespace
void RawRegionExportOptions::validate() const {
    if (reader.empty() || reader.size() > 256 || reader.find('\0') != std::string::npos ||
        reader == "auto")
        throw std::invalid_argument("Raw export requires an explicit reader ID (default tiff)");
    tiff.validate();
    if (reader != "tiff" && !default_tiff(tiff))
        throw std::invalid_argument(
            "TIFF view/decode/cache options cannot be applied to another raw reader");
    if (reader_plugin_options &&
        (reader_plugin_options->empty() || !detail::valid_reader_plugin_id(reader)))
        throw std::invalid_argument("Reader options require an explicit native reader plugin and a JSON object");
    if (level_coordinates && reader != "ome-zarr")
        throw std::invalid_argument("Level coordinates require the built-in OME-Zarr reader");
    if (!request.channels || request.channels > 65536 || request.region.level < 0 ||
        (!full_width && request.region.width <= 0) || (!full_height && request.region.height <= 0))
        throw std::invalid_argument("Raw export dimensions/channels/level are invalid");
    if (!image_writer.empty() && (with_validity || bundle || level_coordinates || request.region.level ||
        request.channels > 64))
        throw std::invalid_argument("Image writer requires a level-zero crop with at most 64 channels and no bundle or validity wrapper");
    if(!z_count || !time_count || std::uint64_t(z_count)*time_count>65534 ||
       ((z_count>1 || time_count>1) && image_writer.empty()))
        throw std::invalid_argument("Z and time counts require an image stack writer and a bounded positive plane count");
    if(writer_max_bytes && (image_writer.empty() || !*writer_max_bytes ||
       *writer_max_bytes>8ull*1024*1024*1024 || *writer_max_bytes>std::numeric_limits<std::size_t>::max()))
        throw std::invalid_argument("Writer byte budget requires an explicit image writer and a limit within 8 GiB and host address space");
    if(!pyramid_levels || pyramid_levels>32 || (pyramid_levels>1 && image_writer.empty()))
        throw std::invalid_argument("Pyramid export requires an explicit image writer and 1..32 levels");
}
namespace {
constexpr std::size_t default_writer_bytes=512u*1024*1024;
using PlaneReader=std::function<RawPixelBuffer(std::uint32_t,std::uint32_t,std::uint32_t)>;
using PyramidLevels=std::vector<qpx_image_pyramid_level_v7>;

PyramidLevels export_pyramid_levels(const RawImageMetadata& metadata,const RawRegionRequest& request,
                                   std::uint32_t count,const std::string& reader,const OmeZarrSource* native_zarr) {
    const auto& crop=request.region;
    PyramidLevels result{{std::uint64_t(crop.width),std::uint64_t(crop.height),1,0}};
    if(count==1)return result;
    if(reader!="tiff" && reader!="org.qupathxx.ngff05" && !native_zarr)
        throw std::invalid_argument("Pyramid export requires an identified TIFF or OME-Zarr pixel-center lattice");
    if(count>metadata.levels.size())throw std::invalid_argument("Requested pyramid levels exceed the source");
    if(crop.x<0 || crop.y<0 || crop.width>metadata.width-crop.x || crop.height>metadata.height-crop.y)
        throw std::invalid_argument("Pyramid crop exceeds the source lattice");
    for(std::uint32_t index=1;index<count;++index) {
        const auto& source=metadata.levels[index];
        const auto scale=source.downsample;
        if(!(scale>result.back().downsample && scale<=INT32_MAX && scale==std::floor(scale)))
            throw std::invalid_argument("Pyramid requires increasing integer source scales");
        const auto factor=std::int64_t(scale);
        if(native_zarr) {
            // OME-Zarr 0.4 reading also admits shifted grids. The writer
            // represents only pixel-center levels with floor or ceil extents.
            const auto& base=native_zarr->levels().front();
            const auto& reduced=native_zarr->levels()[index];
            const auto& axes=native_zarr->axes();
            for(std::size_t axis=0;axis<axes.size();++axis) {
                if(axes[axis]!="x" && axes[axis]!="y")continue;
                const auto shift=(scale-1)*0.5*base.scale[axis];
                const auto size=base.shape[axis]/factor;
                const auto edge=base.shape[axis]%factor!=0;
                if(!std::isfinite(shift) || reduced.translation[axis]-base.translation[axis]!=shift ||
                   reduced.shape[axis]<size || reduced.shape[axis]>size+edge)
                    throw std::invalid_argument("OME-Zarr 0.4 pyramid does not match the pixel-center lattice");
            }
        }
        const auto extent=[&](std::int64_t origin,std::int64_t length,std::int64_t base,std::int64_t available) {
            if(origin%factor || (length%factor && origin+length!=base))
                throw std::invalid_argument("Pyramid crop must align to every selected source lattice or end at the image edge");
            const auto size=std::min(available-origin/factor,length/factor+(length%factor!=0));
            if(size<=0 || size<length/factor)throw std::invalid_argument("Pyramid crop exceeds the stored level");
            return std::uint64_t(size);
        };
        result.push_back({extent(crop.x,crop.width,metadata.width,source.width),
                          extent(crop.y,crop.height,metadata.height,source.height),std::uint32_t(factor),0});
    }
    return result;
}


Json source_grid_json(const RawRegionExportGrid& grid) {
    return {{"dataset",grid.dataset},{"level_x",grid.level_x},{"level_y",grid.level_y},
            {"axes",grid.axes},{"units",grid.units},{"scale",grid.scale},{"translation",grid.translation}};
}

struct StackAxes {
    double pitch_z=0,time_interval=0;
    std::optional<double> origin_z,origin_time;
    std::vector<double> timepoints_seconds,plane_times_seconds;
    const double* timestamps() const {return timepoints_seconds.empty()?nullptr:timepoints_seconds.data();}
};

double source_axis_offset(const std::optional<RawRegionExportGrid>& grid,const char* axis) {
    if(!grid)return 0;
    const auto found=std::find(grid->axes.begin(),grid->axes.end(),axis);
    if(found==grid->axes.end())return 0;
    const auto index=std::size_t(found-grid->axes.begin());
    const auto translation=grid->translation[index];
    if(translation==0 || grid->units[index].empty())return 0;
    const auto result=translation*detail::ome_zarr_axis_unit_factor(grid->units[index],axis[0]=='t');
    if(!std::isfinite(result) || result==0)throw std::invalid_argument("OME-Zarr physical axis translation is outside binary64 range");
    return result;
}

StackAxes stack_axes(const RawImageMetadata& meta,const RawRegionRequest& request,std::uint32_t time_count,
                     const ImageAxisCalibration* calibration,const std::optional<RawRegionExportGrid>& grid,
                     const std::vector<double>& selected_times,
                     bool explicit_time,const std::atomic<bool>* cancelled) {
    const auto z=calibration?calibration->z_spacing_um():meta.z_spacing_um;
    StackAxes result;
    result.pitch_z=z.value_or(0);
    if(z)result.origin_z=*z*request.z+(calibration?0:source_axis_offset(grid,"z"));
    const auto& times=calibration?calibration->timepoints_seconds():
        selected_times.empty()?meta.timepoints_seconds:selected_times;
    const auto first=selected_times.empty()?request.t:0u;
    if(!calibration && times.empty()) {
        result.time_interval=meta.time_interval_seconds.value_or(0);
        if(meta.time_interval_seconds) {
            const auto offset=source_axis_offset(grid,"t");
            result.origin_time=result.time_interval*request.t+offset;
            if(offset!=0 && explicit_time) {
                result.timepoints_seconds.reserve(time_count);
                for(std::uint32_t at=0;at<time_count;++at) {
                    if((at&4095)==0)workflow_checkpoint(cancelled);
                    const auto time=result.time_interval*(request.t+at)+offset;
                    if(!std::isfinite(time) || (at && time<=result.timepoints_seconds.back()))
                        throw std::invalid_argument("OME-Zarr translated timestamps cannot be represented in source order");
                    result.timepoints_seconds.push_back(time);
                }
                result.time_interval=0;
            }
        }
    } else if(!times.empty()) {
        if(first>=times.size() || time_count>times.size()-first)
            throw std::invalid_argument("Stack time selection requires complete saved timestamps");
        result.origin_time=times[first];
        if(explicit_time)result.timepoints_seconds.assign(times.begin()+first,times.begin()+first+time_count);
        else if(time_count>1) {
            result.time_interval=times[first+1]-*result.origin_time;
            if(!std::isfinite(result.time_interval) || result.time_interval<=0)
                throw std::invalid_argument("Stack time selection requires positive regular timestamps");
            for(std::uint32_t at=1;at<time_count;++at)
                if(times[first+at]!=*result.origin_time+at*result.time_interval)
                    throw std::invalid_argument(calibration?"Stack time selection requires regular saved timestamps":
                        "Stack time selection requires regular acquisition timestamps with this writer");
        }
    }
    if((result.origin_z && !std::isfinite(*result.origin_z)) ||
       (result.origin_time && !std::isfinite(*result.origin_time)))
        throw std::overflow_error("Stack source axis origin exceeds binary64 range");
    return result;
}

struct ImageWriterOutput {
    std::optional<RawPixelBuffer> raw;
    detail::AtomicExportFile* file;
    detail::AtomicExportDirectory* directory;
    const std::atomic<bool>* cancelled;
    const PlaneReader& read_plane;
    const PyramidLevels& levels;
    const std::uint32_t z_count,time_count;
    const std::thread::id owner=std::this_thread::get_id();
    std::atomic<bool> wrong_thread{false};
    std::exception_ptr error;
    std::uint64_t next=0;
    std::uint64_t loaded_plane=0;
    std::uint32_t loaded_level=0;
    const std::int64_t width=raw->width(),height=raw->height();
    const std::uint32_t channels=raw->channels();
    const SampleType type=raw->sample_type();

    template<class Operation> qpx_reader_status_v1 call(Operation operation) noexcept {
        if(std::this_thread::get_id()!=owner) {
            wrong_thread.store(true,std::memory_order_relaxed);
            return QPX_READER_INVALID_REQUEST;
        }
        if(error)return QPX_READER_INVALID_REQUEST;
        try {workflow_checkpoint(cancelled);operation();return QPX_READER_OK;}
        catch(const WorkflowCancelled&) {error=std::current_exception();return QPX_READER_CANCELLED;}
        catch(...) {error=std::current_exception();return QPX_READER_INVALID_REQUEST;}
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL samples(void* context,std::uint32_t channel,
        std::uint64_t first,std::uint64_t count,char* bytes) noexcept {
        return stack_samples(context,0,0,channel,first,count,bytes);
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL stack_samples(void* context,std::uint32_t time,
        std::uint32_t z,std::uint32_t channel,std::uint64_t first,std::uint64_t count,char* bytes) noexcept {
        return pyramid_samples(context,0,time,z,channel,first,count,bytes);
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL pyramid_samples(void* context,std::uint32_t level,
        std::uint32_t time,std::uint32_t z,std::uint32_t channel,std::uint64_t first,std::uint64_t count,char* bytes) noexcept {
        auto& self=*static_cast<ImageWriterOutput*>(context);
        return self.call([&] {
            if(level>=self.levels.size())throw std::invalid_argument("Invalid image writer pyramid level");
            const auto& grid=self.levels[level];
            const auto pixels=grid.width*grid.height;
            if(!bytes || !count || count>8192 || time>=self.time_count || z>=self.z_count ||
               channel>=self.channels || first>=pixels || count>pixels-first)
                throw std::invalid_argument("Invalid image writer sample page request");
            const auto plane=std::uint64_t(time)*self.z_count+z;
            std::uint64_t previous_pixels=0;
            for(std::uint32_t i=0;i<level;++i)previous_pixels+=self.levels[i].width*self.levels[i].height;
            const auto prefix=previous_pixels*self.time_count*self.z_count*self.channels;
            if(prefix+(plane*self.channels+channel)*pixels+first!=self.next)
                throw std::invalid_argument("Image writer requested samples out of order");
            if(plane!=self.loaded_plane || level!=self.loaded_level) {
                self.raw.reset();
                self.raw.emplace(self.read_plane(level,time,z));
                if(std::uint64_t(self.raw->width())!=grid.width || std::uint64_t(self.raw->height())!=grid.height ||
                   self.raw->channels()!=self.channels || self.raw->sample_type()!=self.type)
                    throw std::invalid_argument("Image writer stack plane layout differs");
                if(std::any_of(self.raw->valid().begin(),self.raw->valid().end(),[](auto valid){return valid!=1;}))
                    throw std::invalid_argument("Image writer requires a complete valid crop at every plane");
                self.loaded_plane=plane;
                self.loaded_level=level;
            }
            std::visit([&](const auto& source) {
                using T=typename std::decay_t<decltype(source)>::value_type;
                // The admitted Windows x64 profile is little-endian. Copy even
                // floating values as bytes so every NaN and signed zero survives.
                for(std::size_t i=0;i<count;++i)
                    std::memcpy(bytes+i*sizeof(T),&source[(first+i)*self.channels+channel],sizeof(T));
            },self.raw->storage());
            self.next+=count;
        });
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL sink(void* context,const char* bytes,std::uint64_t count) noexcept {
        auto& self=*static_cast<ImageWriterOutput*>(context);
        return self.call([&] {
            if(!bytes || !count || count>1024u*1024)throw std::invalid_argument("Invalid image writer output span");
            self.file->write(bytes,std::size_t(count));
        });
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL member(void* context,qpx_reader_string_v1 key,
        const char* bytes,std::uint64_t count) noexcept {
        auto& self=*static_cast<ImageWriterOutput*>(context);
        return self.call([&] {
            if(!key.data || !key.size || key.size>256 || !bytes || !count || count>1024u*1024)
                throw std::invalid_argument("Invalid image directory member descriptor");
            self.directory->member({key.data,std::size_t(key.size)},bytes,std::size_t(count));
        });
    }
    static std::int32_t QPX_FORMAT_CALL cancel(void* context) noexcept {
        const auto* flag=static_cast<ImageWriterOutput*>(context)->cancelled;
        return flag && flag->load(std::memory_order_relaxed);
    }
};

std::uint32_t image_writer_sample_type(SampleType type) {
    switch(type) {
    case SampleType::UInt8: return QPX_READER_UINT8;
    case SampleType::UInt16: return QPX_READER_UINT16;
    case SampleType::Int8: return QPX_READER_INT8;
    case SampleType::Int16: return QPX_READER_INT16;
    case SampleType::UInt32: return QPX_READER_UINT32;
    case SampleType::Int32: return QPX_READER_INT32;
    case SampleType::UInt64: return QPX_READER_UINT64;
    case SampleType::Int64: return QPX_READER_INT64;
    case SampleType::Float32: return QPX_READER_FLOAT32;
    case SampleType::Float64: return QPX_READER_FLOAT64;
    }
    throw std::invalid_argument("Unknown raw image sample type");
}

const detail::AdmittedFormatPlugin& image_writer(const std::string& provider) {
    const auto& providers=detail::format_plugin_catalog().providers;
    const auto found=std::find_if(providers.begin(),providers.end(),[&](const auto& entry) {
        return entry->info.provider_id==provider && entry->info.domain==FormatPluginDomain::ImageWriter;
    });
    if(found==providers.end())throw std::invalid_argument("Image writer provider is not admitted: "+provider);
    return **found;
}

void encode_image_region(const detail::AdmittedFormatPlugin& writer,RawPixelBuffer raw,
    RawRegionExportReport& report,detail::AtomicExportFile* file,detail::AtomicExportDirectory* directory,
    std::size_t max_output_bytes,const std::atomic<bool>* cancelled,const PlaneReader& read_plane,const StackAxes& axes,
    const PyramidLevels& levels,const detail::RawIccProfile& icc={}) {
    const auto& meta=*report.metadata;
    const auto& req=report.request;
    const auto pitch_x=report.project && report.project->xy ? report.project->xy->base_pixel_width_um : meta.pixel_width_um;
    const auto pitch_y=report.project && report.project->xy ? report.project->xy->base_pixel_height_um : meta.pixel_height_um;
    Json provenance{{"schema","qpx.raw-image-export/1"},{"reader",report.reader},
        {"source_sha256",sha256(reader_source_json(*report.source))},
        {"reader_snapshot_sha256",report.reader_snapshot_json.empty()?Json(nullptr):Json(sha256(report.reader_snapshot_json))},
        {"series",meta.series},{"source_z",req.z},{"source_time",req.t},{"first_channel",req.first_channel},
        {"crop",{{"x",req.region.x},{"y",req.region.y},{"width",raw.width()},{"height",raw.height()}}},
        {"writer_id",writer.info.provider_id},{"writer_sha256",writer.info.implementation_sha256}};
    if(report.project) {
        provenance["project"]=project_source_json(*report.project);
        if(report.project->axes)provenance["project_axes"]=project_axes_json(*report.project->axes);
    }
    if(levels.size()>1)provenance["source_pyramid_levels"]=levels.size();
    if(report.output_grid)provenance["source_grid"]=source_grid_json(*report.output_grid);
    if(!icc.bytes.empty())provenance["icc_profile_sha256"]=sha256(
        {reinterpret_cast<const char*>(icc.bytes.data()),icc.bytes.size()});
    const bool stack=detail::image_writer_stack_abi(writer.info.abi);
    if(stack) {
        provenance["source_z_count"]=report.z_count;
        provenance["source_time_count"]=report.time_count;
        if(axes.origin_z)provenance["source_z_origin_um"]=*axes.origin_z;
        if(axes.origin_time)provenance["source_time_origin_seconds"]=*axes.origin_time;
        if(!axes.plane_times_seconds.empty())provenance["source_plane_time_count"]=axes.plane_times_seconds.size();
    }
    const auto text=provenance.dump();
    std::vector<qpx_reader_string_v1> names(raw.channels());
    for(std::size_t i=0;i<names.size();++i) {
        const auto channel=req.first_channel+i;
        if(channel<meta.channel_names.size()) {
            const auto& name=meta.channel_names[channel];
            names[i]={name.data(),name.size()};
        }
    }
    ImageWriterOutput output{std::move(raw),file,directory,cancelled,read_plane,levels,report.z_count,report.time_count};
    const qpx_image_writer_request_v1 request{sizeof(request),image_writer_sample_type(output.type),output.channels,0,
        std::uint64_t(output.width),std::uint64_t(output.height),max_output_bytes,pitch_x.value_or(0),pitch_y.value_or(0),
        names.data(),{text.data(),text.size()},{ImageWriterOutput::cancel,&output},&output,
        stack?nullptr:ImageWriterOutput::samples,file?ImageWriterOutput::sink:nullptr};
    std::array<char,4096> buffer{};
    qpx_reader_text_v1 error{buffer.data(),buffer.size(),0};
    qpx_reader_status_v1 status;
    {
        std::lock_guard<std::mutex> lock(writer.calls);
        workflow_checkpoint(cancelled);
        try {
            if(directory) {
                const qpx_image_directory_request_v2 store{sizeof(store),0,request,ImageWriterOutput::member};
                if(stack) {
                    const qpx_image_stack_request_v3 stack_request{sizeof(stack_request),0,report.z_count,report.time_count,
                        axes.pitch_z,axes.time_interval,store,writer.info.abi==QPX_IMAGE_WRITER_ABI_V7?nullptr:ImageWriterOutput::stack_samples};
                    if(writer.info.abi==QPX_IMAGE_WRITER_ABI_V7) {
                        const qpx_image_timed_directory_request_v6 timed{sizeof(timed),0,stack_request,axes.timestamps()};
                        const qpx_image_pyramid_request_v7 pyramid{sizeof(pyramid),std::uint32_t(levels.size()),timed,
                            levels.data(),ImageWriterOutput::pyramid_samples};
                        if(axes.plane_times_seconds.empty())status=writer.image_pyramid.encode(&pyramid,&error);
                        else {
                            const qpx_image_directory_plane_times_request_v1 plane_timing{sizeof(plane_timing),0,pyramid,
                                axes.plane_times_seconds.data(),axes.plane_times_seconds.size()};
                            status=writer.image_directory_plane_times(&plane_timing,&error);
                        }
                    } else if(writer.info.abi==QPX_IMAGE_WRITER_ABI_V6) {
                        const qpx_image_timed_directory_request_v6 timed{sizeof(timed),0,stack_request,axes.timestamps()};
                        status=writer.image_timed_directory.encode(&timed,&error);
                    } else status=writer.image_stack.encode(&stack_request,&error);
                } else status=writer.image_directory.encode(&store,&error);
            } else if(stack) {
                const qpx_image_file_stack_request_v4 stack_request{sizeof(stack_request),0,report.z_count,report.time_count,
                    axes.pitch_z,axes.time_interval,request,writer.info.abi==QPX_IMAGE_WRITER_ABI_V8?nullptr:ImageWriterOutput::stack_samples};
                if(writer.info.abi==QPX_IMAGE_WRITER_ABI_V8) {
                    const qpx_image_timed_stack_request_v5 timed{sizeof(timed),0,stack_request,axes.timestamps()};
                    const qpx_image_file_pyramid_request_v8 pyramid{sizeof(pyramid),std::uint32_t(levels.size()),timed,
                        levels.data(),ImageWriterOutput::pyramid_samples};
                    if(axes.plane_times_seconds.empty())status=writer.image_file_pyramid.encode(&pyramid,&error);
                    else {
                        const qpx_image_file_plane_times_request_v1 plane_timing{sizeof(plane_timing),0,pyramid,
                            axes.plane_times_seconds.data(),axes.plane_times_seconds.size()};
                        status=writer.image_file_plane_times(&plane_timing,&error);
                    }
                } else if(writer.info.abi==QPX_IMAGE_WRITER_ABI_V5) {
                    const qpx_image_timed_stack_request_v5 timed{sizeof(timed),0,stack_request,axes.timestamps()};
                    status=writer.image_timed_stack.encode(&timed,&error);
                } else status=writer.image_file_stack.encode(&stack_request,&error);
            } else if(writer.info.abi==QPX_IMAGE_WRITER_ABI_V9) {
                const qpx_image_color_request_v9 color{sizeof(color),icc.layout,request,icc.bytes.data(),icc.bytes.size()};
                status=writer.image_color.encode(&color,&error);
            } else status=writer.image_writer.encode(&request,&error);
        }
        catch(...) {throw std::runtime_error("Image writer threw across its C ABI");}
    }
    workflow_checkpoint(cancelled);
    if(output.wrong_thread.load(std::memory_order_relaxed) || error.data!=buffer.data() ||
       error.capacity!=buffer.size() || error.size>buffer.size())
        throw std::runtime_error("Image writer violated the output ABI");
    if(output.error)std::rethrow_exception(output.error);
    if(status!=QPX_READER_OK) {
        const std::string reason(buffer.data(),std::size_t(error.size));
        detail::bounded_utf8(reason,buffer.size());
        throw std::runtime_error("Image writer refused output: "+reason);
    }
    const auto bytes=directory?directory->bytes():file->bytes();
    if(!bytes || output.next!=report.valid_pixels*output.channels)
        throw std::runtime_error("Image writer did not consume the complete crop");
    report.image_writer=writer.info.provider_id;
    report.writer_implementation_sha256=writer.info.implementation_sha256;
    report.output_bytes=bytes;
}

RawRegionExportReport export_opened_region(const std::shared_ptr<ImageServer>& server,
                                           const std::string& destination,
                                           const RawRegionExportOptions& options,
                                           const std::atomic<bool>* cancelled,
                                           const std::function<void()>& protect_project = {},
                                           std::optional<RawRegionProjectSource> project = {},
                                           const SourceFileAssociation* verified_source = nullptr,
                                           const ImageAxisCalibration* calibration = nullptr) {
    const auto metadata = server->raw_metadata(cancelled);
    const auto source = server->reader_source();
    if (!metadata || !source)
        throw std::invalid_argument(
            "Selected reader does not expose identified native raw samples");
    SourceCapture capture(*server, *source, cancelled);
    capture.protect(destination);
    if(verified_source)
        detail::require_verified_project_source(*verified_source,*source,cancelled);
    auto request = options.request;
    if (request.region.level < 0 || std::size_t(request.region.level) >= metadata->levels.size())
        throw std::out_of_range("Invalid raw pyramid level");
    const auto& level = metadata->levels[request.region.level];
    if (options.full_width)
        request.region.width = level.width;
    if (options.full_height)
        request.region.height = level.height;
    if (!options.level_coordinates)
        request.validate(*metadata);
    if(request.z>=metadata->z_planes || options.z_count>metadata->z_planes-request.z ||
       request.t>=metadata->timepoints || options.time_count>metadata->timepoints-request.t)
        throw std::out_of_range("Raw export Z or time range exceeds the source axes");
    std::optional<RawRegionExportGrid> output_grid;
    if (const auto* zarr = capture.native_zarr()) {
        const auto [level_x, level_y] = options.level_coordinates
            ? std::array<std::int64_t, 2>{request.region.x, request.region.y}
            : zarr->region_level_origin(request);
        const auto& dataset = zarr->levels().at(std::size_t(request.region.level));
        output_grid = RawRegionExportGrid{level.downsample,
                                         output_spacing(metadata->pixel_width_um, level.downsample),
                                         output_spacing(metadata->pixel_height_um, level.downsample),
                                         level_x, level_y, dataset.path, zarr->axes(), zarr->units(),
                                         dataset.scale, dataset.translation, options.level_coordinates};
    }
    auto raw = options.level_coordinates
        ? detail::read_native_ome_zarr_level(*server, request, cancelled)
        : server->read_raw(request, cancelled);
    server->require_raw_current(cancelled);
    capture.verify(cancelled);
    const auto valid =
        std::uint64_t(std::count(raw.valid().begin(), raw.valid().end(), std::uint8_t(1)));
    if (!options.image_writer.empty() && valid != std::uint64_t(raw.width())*std::uint64_t(raw.height()))
        throw std::invalid_argument("Image writer requires a complete valid crop");
    if (!options.with_validity && options.reader != "tiff" &&
        valid != std::uint64_t(raw.width()) * std::uint64_t(raw.height())) {
        if (options.reader == "ome-zarr")
            throw std::invalid_argument("OME-Zarr NumPy array export requires complete valid samples; "
                                        "choose an in-bounds region or use --with-validity");
        throw std::invalid_argument("Plugin NumPy array export requires complete valid samples; "
                                    "choose an in-bounds region without missing pixels");
    }
    if(project && project->xy && project->xy->base_pixel_width_um==metadata->pixel_width_um &&
       project->xy->base_pixel_height_um==metadata->pixel_height_um)
        project->xy.reset();
    RawRegionExportReport report{server->reader_id(),
                                 request,
                                 metadata,
                                 std::make_shared<const ReaderSource>(*source),
                                 {},
                                 valid,
                                 raw.payload_bytes(),
                                 options.with_validity,
                                 output_grid,
                                 std::move(project)};
    if(options.image_writer.empty() && metadata->timepoints_seconds.empty() && !options.level_coordinates) {
        report.acquisition_channel_times_seconds=detail::ome_tiff_raw_crop_times(*server,request,cancelled);
        if(report.acquisition_channel_times_seconds.empty()) {
            const auto times=detail::capture_native_reader_plugin_plane_times(*server,request,1,1,cancelled);
            report.acquisition_channel_times_seconds.assign(times.begin(),times.end());
        }
    }
    if (detail::valid_reader_plugin_id(options.reader)) {
        const auto link = detail::capture_native_reader_plugin_link(*server);
        if (!link)
            throw std::invalid_argument("Raw file export requires a native plugin reader snapshot");
        report.reader_snapshot_json = detail::encode_reader_plugin_link(*link);
    }
    capture.protect(destination);
    detail::require_new_export(destination);
    capture.verify(cancelled);
    if(options.bundle && raw.payload_bytes()>bundle_array_limit)
        throw std::length_error("Raw array exceeds its bundle size limit");
    const auto verify_output=[&] {
        capture.verify(cancelled);
        capture.protect(destination);
        if(protect_project)protect_project();
    };
    const detail::AdmittedFormatPlugin* writer=nullptr;
    const auto writer_bytes=std::size_t(options.writer_max_bytes.value_or(default_writer_bytes));
    StackAxes axes;
    PyramidLevels levels;
    detail::RawIccProfile icc;
    const PlaneReader read_plane=[&](std::uint32_t index,std::uint32_t time,std::uint32_t z) {
        auto plane=request;
        plane.t+=time;
        plane.z+=z;
        plane.region.level=std::int32_t(index);
        plane.region.width=std::int64_t(levels[index].width);
        plane.region.height=std::int64_t(levels[index].height);
        if(capture.native_zarr() && levels.size()>1) {
            plane.region.x/=levels[index].downsample;
            plane.region.y/=levels[index].downsample;
            return detail::read_native_ome_zarr_level(*server,plane,cancelled);
        }
        return server->read_raw(plane,cancelled);
    };
    if(!options.image_writer.empty()) {
        writer=&image_writer(options.image_writer);
        if(writer->info.abi==QPX_IMAGE_WRITER_ABI_V10)
            throw std::invalid_argument("Selected image writer requires the project display preview route");
        const auto& format=writer->info.format_id;
        const bool color_writer=writer->info.abi==QPX_IMAGE_WRITER_ABI_V9;
        if(color_writer || format=="png-gray" || format=="png-ga" || format=="png-rgb" || format=="png-rgba") {
            icc=detail::capture_native_reader_plugin_icc_profile(*server,cancelled);
            if(color_writer) {
                if(icc.bytes.empty())throw std::invalid_argument("Selected image writer requires an admitted source ICC profile");
                if(request.first_channel || request.channels!=icc.layout)
                    throw std::invalid_argument("ICC export requires every RGB or straight RGBA source channel in order");
            } else if(!icc.bytes.empty() || report.reader=="org.qupathxx.png-icc") {
                throw std::invalid_argument("Selected PNG writer would discard the source ICC profile");
            }
        }
        if(options.pyramid_levels>1 && !detail::image_writer_pyramid_abi(writer->info.abi))
            throw std::invalid_argument("Selected image writer does not support pyramid export");
        levels=export_pyramid_levels(*metadata,request,options.pyramid_levels,server->reader_id(),capture.native_zarr());
        const bool stack=detail::image_writer_stack_abi(writer->info.abi);
        if(!stack && (options.z_count>1 || options.time_count>1))
            throw std::invalid_argument("Selected image writer supports one Z/time plane");
        if(stack) {
            auto selected_times=!calibration && metadata->timepoints_seconds.empty()?
                detail::ome_tiff_selected_times(*server,request,options.z_count,options.time_count,cancelled):detail::OmeTiffSelectedTimes{};
            if(!calibration && selected_times.uniform.empty() && selected_times.planes.empty() && metadata->timepoints_seconds.empty()) {
                selected_times.planes=detail::capture_native_reader_plugin_plane_times(*server,request,options.z_count,options.time_count,cancelled);
                if(!selected_times.planes.empty()) {
                    const auto per_time=std::size_t(options.z_count)*request.channels;
                    for(std::size_t first=0;first<selected_times.planes.size();first+=per_time) {
                        const auto value=selected_times.planes[first];
                        if(!std::all_of(selected_times.planes.begin()+first,selected_times.planes.begin()+first+per_time,
                                       [value](double time){return time==value;}))break;
                        selected_times.uniform.push_back(value);
                    }
                    if(selected_times.uniform.size()==options.time_count)selected_times.planes.clear();
                    else selected_times.uniform.clear();
                }
            }
            if(!selected_times.planes.empty() && !writer->image_file_plane_times && !writer->image_directory_plane_times)
                throw std::invalid_argument("Selected planes have different timestamps at one time index and the writer does not support per-plane times");
            axes=stack_axes(*metadata,request,options.time_count,calibration,report.output_grid,
                            selected_times.uniform,detail::image_writer_explicit_time_abi(writer->info.abi),cancelled);
            if(!selected_times.planes.empty()) {
                axes.time_interval=0;
                axes.origin_time.reset();
                axes.plane_times_seconds=std::move(selected_times.planes);
            }
            report.z_count=options.z_count;
            report.time_count=options.time_count;
            const auto planes=std::size_t(report.z_count)*report.time_count;
            if(raw.payload_bytes()>std::numeric_limits<std::size_t>::max()/planes)
                throw WorkflowCaptureLimit("Stack source byte total exceeds address space");
            report.raw_bytes*=planes;
            report.valid_pixels*=planes;
            report.pyramid_levels=options.pyramid_levels;
            const auto bytes_per_pixel=sample_bytes(raw.sample_type())*raw.channels()+1;
            for(std::size_t i=1;i<levels.size();++i) {
                const auto pixels=levels[i].width*levels[i].height*planes;
                if(pixels>(std::numeric_limits<std::size_t>::max()-report.raw_bytes)/bytes_per_pixel)
                    throw WorkflowCaptureLimit("Pyramid source byte total exceeds address space");
                report.raw_bytes+=std::size_t(pixels)*bytes_per_pixel;
                report.valid_pixels+=pixels;
            }
        }
        if(detail::image_writer_directory_abi(writer->info.abi)) {
            detail::AtomicExportDirectory directory(destination,writer_bytes,cancelled);
            encode_image_region(*writer,std::move(raw),report,nullptr,&directory,writer_bytes,cancelled,read_plane,axes,levels);
            verify_output();
            directory.commit();
            return report;
        }
    }
    const auto receipt_limit=options.bundle?bundle_receipt_limit:0;
    detail::AtomicExportFile file(destination, options.image_writer.empty()?
        raw.payload_bytes()+receipt_limit+bundle_framing_limit:writer_bytes, cancelled);
    const auto write_raw=[&](auto& output) {
        if(options.with_validity)
            detail::write_raw_numpy_with_validity(output,raw);
        else
            detail::write_raw_numpy(output,raw);
    };
    if(writer) {
        encode_image_region(*writer,std::move(raw),report,&file,nullptr,writer_bytes,cancelled,read_plane,axes,levels,icc);
    } else if(options.bundle) {
        Sha256 array_digest;
        const auto array=detail::stored_zip::write_member(file,"raw.npy",cancelled,write_raw,&array_digest);
        auto receipt=bundle_receipt(report);
        receipt["array_sha256"]=array_digest.finish();
        receipt["receipt_sha256"]=sha256(receipt.dump());
        const auto text=receipt.dump()+"\n";
        if(text.size()>receipt_limit)
            throw std::length_error("Raw region receipt exceeds its bundle size limit");
        const auto provenance=detail::stored_zip::write_member(file,"receipt.json",cancelled,
            [&](auto& output){output.write(text.data(),text.size());});
        detail::stored_zip::finish(file,std::array{array,provenance});
    } else {
        write_raw(file);
    }
    verify_output();
    file.commit(false);
    return report;
}
} // namespace
RawRegionExportReport export_raw_region(const std::string& input, const std::string& output,
                                        const RawRegionExportOptions& options,
                                        const std::atomic<bool>* cancelled) {
    options.validate();
    workflow_checkpoint(cancelled);
    const auto destination = detail::export_path(output);
    detail::require_new_export(destination);
    detail::ReaderOpenOptions opening;
    opening.tiff = options.tiff;
    const auto selection =
        detail::select_reader(input, options.reader, detail::ReaderPolicy::RegionCli);
    auto server = options.reader_plugin_options
                      ? detail::open_reader_with_plugin_options(input, selection,
                                                                *options.reader_plugin_options, cancelled)
                      : detail::open_reader(input, selection, opening, cancelled);
    return export_opened_region(server,destination,options,cancelled);
}
RawRegionExportReport export_project_raw_region(const std::string& path,std::uint64_t image,
                                                const std::string& output,
                                                const ProjectRawRegionExportOptions& requested,
                                                const std::atomic<bool>* cancelled) {
    auto options=requested.region;
    if(options.reader!="tiff" || options.reader_plugin_options || !default_tiff(options.tiff))
        throw std::invalid_argument("Project raw export uses the saved reader and options");
    const detail::WorkflowInput input(path,1024ull*1024*1024,true,cancelled);
    const auto project=Project::open_without_journal_recovery(input.path());
    const auto document=project->document(image);
    options.reader=document->server()->reader_id();
    if(const auto view=document->server()->raw_view()) {
        if(requested.follow_saved_z)options.request.z=view->z;
        if(requested.follow_saved_time)options.request.t=view->t;
    }
    options.validate();
    const auto destination=detail::export_path(output);
    if(std::filesystem::is_directory(std::filesystem::u8path(destination)))
        throw WorkflowOutputExists("A directory already exists at "+destination+"; nothing was replaced");
    const auto catalog=project->images();
    const auto protect=[&] {guard_project_region_output(input,*project,catalog,destination,cancelled);};
    protect();
    detail::require_new_export(destination);
    const auto server=detail::open_project_image_reader(*document,cancelled);
    const auto verified_source=project->source_verification(image);
    RawRegionProjectSource project_source{project->identity(),input.sha256(),project->generation(),image};
    project_source.xy=RawRegionProjectXY{document->pixel_width_um(),document->pixel_height_um()};
    if(document->image_axis_calibration())
        project_source.axes=RawRegionProjectAxes{document->z_spacing_um(),
            document->z_position_um(options.request.z),document->timepoint_seconds(options.request.t)};
    const auto& calibration=document->image_axis_calibration();
    return export_opened_region(server,destination,options,cancelled,protect,
        std::move(project_source),verified_source.get(),calibration?&*calibration:nullptr);
}
std::string raw_region_export_report_json(const RawRegionExportReport& r) {
    if (!r.metadata || !r.source)
        throw std::invalid_argument("Raw export report is incomplete");
    const auto& p = r.request;
    // Preserve legacy TIFF output and schema exactly; new plugins are additive.
    if (r.reader == "tiff" && !r.with_validity && r.image_writer.empty()) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "{\"schema\":\"qpx.raw-region/1\",\"dtype\":\""
            << sample_name(r.metadata->sample_type) << "\",\"height\":" << p.region.height
            << ",\"width\":" << p.region.width << ",\"channels\":" << p.channels
            << ",\"series\":" << r.metadata->series << ",\"z\":" << p.z << ",\"time\":" << p.t
            << ",\"first_channel\":" << p.first_channel << ",\"x\":" << p.region.x
            << ",\"y\":" << p.region.y << ",\"level\":" << p.region.level
            << ",\"valid_pixels\":" << r.valid_pixels << ",\"raw_bytes\":" << r.raw_bytes;
        if(p.t<r.metadata->timepoints_seconds.size())
            out << ",\"acquisition_timepoint_seconds\":" << Json(r.metadata->timepoints_seconds[p.t]).dump();
        else if(!r.acquisition_channel_times_seconds.empty())
            out << ",\"acquisition_channel_times_seconds\":" << acquisition_channel_times_json(r.acquisition_channel_times_seconds).dump();
        if(r.project) {
            out << ",\"project\":" << project_source_json(*r.project).dump();
            if(r.project->axes)
                out << ",\"project_axes\":" << project_axes_json(*r.project->axes).dump();
            if(r.project->xy)
                out << ",\"project_xy\":" << project_xy_json(*r.project->xy).dump();
        }
        out << "}\n";
        return out.str();
    }
    Json result{{"schema", r.with_validity ? "qpx.raw-region/3" : "qpx.raw-region/2"},
                {"reader", r.reader},
                {"dtype", sample_name(r.metadata->sample_type)},
                {"width", p.region.width},
                {"height", p.region.height},
                {"channels", p.channels},
                {"series", r.metadata->series},
                {"z", p.z},
                {"time", p.t},
                {"first_channel", p.first_channel},
                {"x", p.region.x},
                {"y", p.region.y},
                {"level", p.region.level},
                {"valid_pixels", r.valid_pixels},
                {"raw_bytes", r.raw_bytes}};
    if(p.t<r.metadata->timepoints_seconds.size())
        result["acquisition_timepoint_seconds"]=r.metadata->timepoints_seconds[p.t];
    else if(!r.acquisition_channel_times_seconds.empty())
        result["acquisition_channel_times_seconds"]=acquisition_channel_times_json(r.acquisition_channel_times_seconds);
    if (r.with_validity)
        result["array_layout"] = "values-valid";
    if(!r.image_writer.empty()) {
        result["image_writer"]=r.image_writer;
        result["writer_implementation_sha256"]=r.writer_implementation_sha256;
        result["output_bytes"]=r.output_bytes;
        if(r.pyramid_levels>1)result["pyramid_levels"]=r.pyramid_levels;
        if(r.z_count>1 || r.time_count>1) {
            result["z_count"]=r.z_count;
            result["time_count"]=r.time_count;
        }
    }
    if(r.project) {
        result["project"]=project_source_json(*r.project);
        if(r.project->axes)
            result["project_axes"]=project_axes_json(*r.project->axes);
        if(r.project->xy)
            result["project_xy"]=project_xy_json(*r.project->xy);
    }
    if (r.reader == "ome-zarr") {
        if (!r.output_grid)
            throw std::invalid_argument("OME-Zarr raw export report is missing the selected output grid");
        result["reader_source"] = Json::parse(reader_source_json(*r.source));
        result["level_downsample"] = r.output_grid->downsample;
        result["coordinate_space"] = r.output_grid->level_coordinates ? "level-array" : "level-zero";
        result["source_grid"] = source_grid_json(*r.output_grid);
        if (r.output_grid->pixel_width_um)
            result["pixel_width_um"] = *r.output_grid->pixel_width_um;
        if (r.output_grid->pixel_height_um)
            result["pixel_height_um"] = *r.output_grid->pixel_height_um;
        if (r.metadata->z_spacing_um)
            result["z_spacing_um"] = *r.metadata->z_spacing_um;
        if (r.metadata->time_interval_seconds)
            result["time_interval_seconds"] = *r.metadata->time_interval_seconds;
    } else if (!r.reader_snapshot_json.empty() || (r.image_writer.empty() && !r.with_validity))
        result["reader_snapshot"] = Json::parse(r.reader_snapshot_json);
    return result.dump() + '\n';
}
namespace {
std::string inspect_raw_region_bundle(const std::string& zip,const std::string* output,
                                     const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto path=detail::export_path(zip);
    const std::vector<std::string> protected_paths{path};
    std::string destination;
    if(output) {
        destination=detail::export_path(*output);
        detail::require_new_export(destination);
        detail::guard_export_output(destination,protected_paths);
    }
    const detail::ReaderFileGuard guard(path);
    const auto size=guard.version()->bytes;
    if(size>bundle_array_limit+bundle_receipt_limit+2*bundle_framing_limit)
        invalid_bundle("archive exceeds its size limit");
    detail::stored_zip::Input input(std::filesystem::u8path(path),size,cancelled,"raw region bundle");
    const auto array=input.member("raw.npy",bundle_array_limit+bundle_framing_limit);
    const auto array_offset=input.offset();
    input.seek(array_offset+array.size);
    const auto provenance=input.member("receipt.json",bundle_receipt_limit);
    std::string text(provenance.size,'\0');
    input.read(text.data(),text.size());
    detail::stored_zip::Checksum receipt_crc{cancelled};
    receipt_crc.write(text.data(),text.size());
    if(~receipt_crc.crc!=provenance.crc)invalid_bundle("receipt CRC differs");
    input.finish(std::array{array,provenance});

    detail::StrictJson strict("raw region bundle receipt");
    Json::sax_parse(text,&strict);
    auto receipt=Json::parse(text);
    const auto version=receipt.at("schema");
    const bool project_bound=version=="qpx.raw-region-bundle/3";
    const bool bound=project_bound || version=="qpx.raw-region-bundle/2";
    if((!bound && version!="qpx.raw-region-bundle/1") || receipt.at("array")!="raw.npy" ||
       !receipt.at("reader_source").is_object() || !receipt.at("calibration").is_object() || receipt.dump()+"\n"!=text)
        invalid_bundle("unsupported or noncanonical receipt");
    const auto& region=receipt.at("region");
    if(project_bound!=region.contains("project"))invalid_bundle("inconsistent project source");
    if(project_bound)verify_bundle_project(region.at("project"));
    if(region.contains("project_axes")) {
        if(!project_bound)invalid_bundle("unexpected project axis calibration");
        verify_bundle_project_axes(region);
    }
    if(region.contains("project_xy")) {
        if(!project_bound)invalid_bundle("unexpected project XY calibration");
        verify_bundle_project_xy(region.at("project_xy"));
    }
    const auto& source=receipt.at("reader_source");
    if((region.contains("reader_source") && region.at("reader_source")!=source) ||
       (region.contains("reader_snapshot") && region.at("reader_snapshot").at("observed")!=source))
        invalid_bundle("inconsistent observed source");
    if(bound) {
        const auto digest=receipt.at("receipt_sha256").get<std::string>();
        receipt.erase("receipt_sha256");
        if(sha256(receipt.dump())!=digest)invalid_bundle("receipt digest differs");
    }
    input.seek(array_offset);
    std::optional<detail::AtomicExportFile> extracted;
    if(output)extracted.emplace(destination,array.size,cancelled);
    verify_bundle_array(input,array,receipt,bound,cancelled,extracted?&*extracted:nullptr);
    guard.verify();
    workflow_checkpoint(cancelled);
    if(extracted)
        detail::commit_export_output(*extracted,destination,ExportWritePolicy::CreateNew,protected_paths);
    return text;
}
} // namespace
std::string verify_raw_region_bundle(const std::string& zip,const std::atomic<bool>* cancelled) {
    return inspect_raw_region_bundle(zip,nullptr,cancelled);
}
std::string extract_raw_region_bundle(const std::string& zip,const std::string& output,
                                      const std::atomic<bool>* cancelled) {
    return inspect_raw_region_bundle(zip,&output,cancelled);
}
namespace {
void publish_region_pam(const PixelBuffer& pixels, const std::string& destination,
                        const std::shared_ptr<const ReaderSource>& source,
                        const std::atomic<bool>* cancelled,
                        const std::function<void(const std::string&)>& before_commit = {}) {
    workflow_checkpoint(cancelled);
    constexpr std::size_t maximum = 256u * 1024 * 1024;
    if (pixels.width() <= 0 || pixels.height() <= 0 ||
        std::uint64_t(pixels.width()) > maximum / 4 ||
        std::uint64_t(pixels.height()) > maximum / (std::uint64_t(pixels.width()) * 4) ||
        pixels.bytes().size() != std::uint64_t(pixels.width()) * pixels.height() * 4)
        throw std::invalid_argument("PAM export requires a complete bounded RGBA8 display buffer");
    std::vector<std::string> protected_paths;
    if (source) {
        source->validate();
        if (!source->locator.empty())
            protected_paths.push_back(source->locator);
        if (source->primary)
            protected_paths.push_back(source->primary->path);
        for (const auto& file : source->companions)
            protected_paths.push_back(file.path);
    }
    detail::guard_export_output(destination, protected_paths);
    detail::require_new_export(destination);
    const auto header = "P7\nWIDTH " + std::to_string(pixels.width()) + "\nHEIGHT " +
                        std::to_string(pixels.height()) +
                        "\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
    detail::AtomicExportFile file(destination, pixels.bytes().size() + header.size(), cancelled);
    file.write(header.data(), header.size());
    file.write(reinterpret_cast<const char*>(pixels.bytes().data()), pixels.bytes().size());
    workflow_checkpoint(cancelled);
    if(before_commit)before_commit(header);
    detail::commit_export_output(file, destination, ExportWritePolicy::CreateNew, protected_paths);
}
struct PreviewOutput {
    detail::AtomicExportFile& file;
    const std::atomic<bool>* cancelled;
    const std::thread::id thread=std::this_thread::get_id();
    std::atomic<bool> wrong_thread{false};
    std::exception_ptr error{};
    Sha256 hash{};

    static int QPX_READER_CALL cancel(void* context) noexcept {
        const auto* flag=static_cast<const PreviewOutput*>(context)->cancelled;
        return flag && flag->load();
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL sink(void* context,const char* data,std::uint64_t count) noexcept {
        auto& out=*static_cast<PreviewOutput*>(context);
        if(std::this_thread::get_id()!=out.thread) {
            out.wrong_thread=true;
            return QPX_READER_INVALID_REQUEST;
        }
        if(out.error || !data || !count || count>std::numeric_limits<std::size_t>::max())return QPX_READER_INVALID_REQUEST;
        try {
            out.file.write(data,std::size_t(count));
            out.hash.update(data,std::size_t(count));
            return QPX_READER_OK;
        } catch(...) {
            out.error=std::current_exception();
            return QPX_READER_IO_ERROR;
        }
    }
};

std::string encode_display_preview(const detail::AdmittedFormatPlugin& writer,const PixelBuffer& pixels,
        double pitch_x,double pitch_y,detail::AtomicExportFile& file,const std::atomic<bool>* cancelled) {
    const auto& bytes=pixels.bytes();
    if(bytes.size()!=region_byte_count(pixels.width(),pixels.height()))
        throw std::invalid_argument("Preview export requires a complete RGBA8 display buffer");
    for(std::size_t at=3;at<bytes.size();at+=4) {
        if((at&65535)==3)workflow_checkpoint(cancelled);
        if(bytes[at]!=255)throw std::invalid_argument("Preview export requires an opaque crop without padding");
    }
    PreviewOutput output{file,cancelled};
    const qpx_image_preview_request_v10 request{sizeof(request),0,std::uint64_t(pixels.width()),
        std::uint64_t(pixels.height()),default_writer_bytes,pitch_x,pitch_y,bytes.data(),bytes.size(),
        {PreviewOutput::cancel,&output},&output,PreviewOutput::sink};
    std::array<char,4096> buffer{};
    qpx_reader_text_v1 error{buffer.data(),buffer.size(),0};
    qpx_reader_status_v1 status;
    {
        std::lock_guard<std::mutex> lock(writer.calls);
        workflow_checkpoint(cancelled);
        try {status=writer.image_preview.encode(&request,&error);}
        catch(...) {throw std::runtime_error("Preview writer threw across its C ABI");}
    }
    workflow_checkpoint(cancelled);
    if(output.wrong_thread || error.data!=buffer.data() || error.capacity!=buffer.size() || error.size>buffer.size())
        throw std::runtime_error("Preview writer violated the output ABI");
    if(output.error)std::rethrow_exception(output.error);
    if(status!=QPX_READER_OK) {
        const std::string reason(buffer.data(),std::size_t(error.size));
        detail::bounded_utf8(reason,buffer.size());
        throw std::runtime_error("Preview writer refused output: "+reason);
    }
    if(!file.bytes())throw std::runtime_error("Preview writer produced an empty file");
    return output.hash.finish();
}

std::string project_display_region(const std::string& path,std::uint64_t image,
                                  const RegionRequest& request,const std::string& output,
                                  bool with_receipt,const std::atomic<bool>* cancelled,
                                  const detail::AdmittedFormatPlugin* writer=nullptr) {
    const detail::WorkflowInput input(path,1024ull*1024*1024,true,cancelled);
    const auto project=Project::open_without_journal_recovery(input.path());
    const auto document=project->document(image);
    const auto server=document->server();
    const auto catalog=project->images();
    const auto destination=detail::export_path(output);
    guard_project_region_output(input,*project,catalog,destination,cancelled);
    detail::require_new_export(destination);
    const auto verified=project->source_verification(image);
    const detail::FormatImportImageGuard observed(server,cancelled,verified.get());
    observed.protect(destination);
    const auto pixels=server->read_region(request);
    const auto source=server->reader_source();
    const auto verify=[&] {
        guard_project_region_output(input,*project,catalog,destination,cancelled);
        observed.verify(cancelled);
        observed.protect(destination);
    };
    const auto make_report=[&](const std::string& format,const std::string& sha,std::size_t bytes) {
        Json report{{"schema","qpx.project-display-region/1"},{"format",format},
                    {"output",destination},{"sha256",sha},{"bytes",bytes},
                    {"project",project_source_json({project->identity(),input.sha256(),project->generation(),image})},
                    {"reader",server->reader_id()},
                    {"reader_source",Json::parse(reader_source_json(*source))},
                    {"region",{{"x",request.x},{"y",request.y},{"level",request.level},
                               {"width",pixels.width()},{"height",pixels.height()}}}};
        if(const auto view=server->raw_view())
            report["view"]={{"series",view->series},{"z",view->z},{"t",view->t},
                            {"channels",view->channels},{"lower",view->lower},{"upper",view->upper}};
        return report;
    };
    if(writer) {
        const auto scale=server->metadata().levels.at(std::size_t(request.level)).downsample;
        const auto pitch_x=output_spacing(document->pixel_width_um(),scale);
        const auto pitch_y=output_spacing(document->pixel_height_um(),scale);
        detail::AtomicExportFile file(destination,default_writer_bytes,cancelled);
        const auto digest=encode_display_preview(*writer,pixels,pitch_x.value_or(0),pitch_y.value_or(0),file,cancelled);
        auto report=make_report(writer->info.format_id,digest,file.bytes());
        report["writer_id"]=writer->info.provider_id;
        report["writer_sha256"]=writer->info.implementation_sha256;
        report["calibration"]={{"level_downsample",scale},
                               {"pixel_width_um",pitch_x?Json(*pitch_x):Json(nullptr)},
                               {"pixel_height_um",pitch_y?Json(*pitch_y):Json(nullptr)}};
        auto receipt=report.dump()+'\n';
        verify();
        file.commit(false);
        return receipt;
    }
    std::string receipt;
    publish_region_pam(pixels,destination,source,cancelled,[&](const std::string& header) {
        if(with_receipt) {
            Sha256 digest;
            digest.update(header.data(),header.size());
            const auto& bytes=pixels.bytes();
            for(std::size_t at=0;at<bytes.size();) {
                workflow_checkpoint(cancelled);
                const auto count=std::min<std::size_t>(bytes.size()-at,65536);
                digest.update(bytes.data()+at,count);
                at+=count;
            }
            receipt=make_report("pam-rgba8",digest.finish(),header.size()+bytes.size()).dump()+'\n';
        }
        verify();
    });
    return receipt;
}
} // namespace
void save_region_pam(const PixelBuffer& pixels, const std::string& output,
                     const std::shared_ptr<const ReaderSource>& source,
                     const std::atomic<bool>* cancelled) {
    publish_region_pam(pixels,detail::export_path(output),source,cancelled);
}
void export_project_display_region(const std::string& path,std::uint64_t image,
                                   const RegionRequest& request,const std::string& output,
                                   const std::atomic<bool>* cancelled) {
    project_display_region(path,image,request,output,false,cancelled);
}
std::string export_project_display_region_with_receipt(const std::string& path,std::uint64_t image,
    const RegionRequest& request,const std::string& output,const std::atomic<bool>* cancelled) {
    return project_display_region(path,image,request,output,true,cancelled);
}
std::string export_project_display_region_with_writer(const std::string& path,std::uint64_t image,
    const RegionRequest& request,const std::string& output,const std::string& provider,const std::atomic<bool>* cancelled) {
    const auto& writer=image_writer(provider);
    if(writer.info.abi!=QPX_IMAGE_WRITER_ABI_V10)
        throw std::invalid_argument("Selected image writer does not support display previews");
    return project_display_region(path,image,request,output,true,cancelled,&writer);
}
} // namespace qpx
