#include "qupathxx/format_import.hpp"
#include "qupathxx/expression_matrix_project.hpp"
#include "qupathxx/object_properties.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/raw_image.hpp"
#include "qupathxx/format_plugin.h"
#include "qupathxx/matrix_spatial_plugin.h"
#include "qupathxx/matrix_link_plugin.h"
#include "format_plugin_runtime.hpp"
#include "format_plugin_loader.hpp"
#include "format_import_internal.hpp"
#include "directory_inventory.hpp"
#include "project_database_output.hpp"
#include "project_export_guard.hpp"
#include "project_source_internal.hpp"
#include "expression_matrix_external.hpp"
#include "expression_matrix_writer.hpp"
#include "expression_matrix_project_internal.hpp"
#include "workflow_input.hpp"
#include "reader_file_guard.hpp"
#include "reader_plugin_link.hpp"
#include "spatial_output_guard.hpp"
#include "spatial_count_text.hpp"
#include "strict_json.hpp"
#include "sha256.hpp"
#include "tiff_metadata_export.hpp"
#include "utf8_text.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
#include <tuple>
#include <string_view>
#include <thread>

namespace qpx {
namespace {
// Covers bounded ABI pages, fingerprint/guard owners, receipt serialization,
// one row's property construction, and fixed native wrapper allocations. The
// assigned DLL allowance and variable retained vectors are charged separately.
constexpr std::size_t host_workspace=4u*1024*1024;
constexpr std::size_t max_work=1024ull*1024*1024;
constexpr auto ome_roi_provider="org.qupathxx.ome-roi";
constexpr auto polygon_source_provider="org.qupathxx.spatialdata-shapes";
constexpr auto polygon_region="qpx.annotation-plugin.spatialdata_region";
bool valid_spatialdata_region(std::string_view region){
    return !region.empty() && region.size()<=256 && region.back()!='.' && region.back()!=' ' &&
           region.find_first_of("/\\:<>\"|?*")==std::string_view::npos;
}
std::string spatialdata_shape_region(const std::string& source){
    const auto path=std::filesystem::u8path(source);
    if(path.filename()!="shapes.parquet" || path.parent_path().parent_path().filename()!="shapes")return {};
    auto region=path.parent_path().filename().u8string();
    if(!valid_spatialdata_region(region))throw std::invalid_argument("SpatialData region is not a single local shape element name");
    return detail::spatial_identifier(region);
}
void text(Sha256& hash,const std::string& value){hash.integer(value.size());hash.update(value.data(),value.size());}
void charge(std::size_t& n,std::size_t extra,std::size_t limit){workflow_capture_charge(n,extra,limit);}
std::size_t product(std::uint64_t a,std::size_t b){if(a>std::numeric_limits<std::size_t>::max()/b)throw WorkflowCaptureLimit("Format import allocation overflows address space");return std::size_t(a)*b;}
Roi orient_ome_tiff_geometry(const Roi& roi,const detail::OmeTiffRoiFrame& frame,const std::atomic<bool>* cancelled) {
    if(frame.orientation==1)return roi;
    const double width=frame.transpose?frame.height:frame.width;
    const double height=frame.transpose?frame.width:frame.height;
    const auto map_ring=[&](Ring& ring){
        for(std::size_t i=0;i<ring.size();++i){
            if((i&4095)==0)workflow_checkpoint(cancelled);
            auto& p=ring[i];if(frame.transpose)std::swap(p.x,p.y);
            if(frame.reverse_x)p.x=width-p.x;
            if(frame.reverse_y)p.y=height-p.y;
        }
    };
    const auto kind=roi.kind();
    if(kind==RoiKind::Rectangle || kind==RoiKind::Ellipse){
        auto bounds=roi.bounds();
        if(frame.transpose){std::swap(bounds.x,bounds.y);std::swap(bounds.width,bounds.height);}
        if(frame.reverse_x)bounds.x=width-(bounds.x+bounds.width);
        if(frame.reverse_y)bounds.y=height-(bounds.y+bounds.height);
        return kind==RoiKind::Rectangle?Roi::rectangle(bounds):Roi::ellipse(bounds);
    }
    if(kind==RoiKind::Polyline || kind==RoiKind::Points){
        auto paths=roi.paths();map_ring(paths.front());
        return kind==RoiKind::Polyline?Roi::polyline(std::move(paths.front())):Roi::points(std::move(paths.front()));
    }
    auto parts=roi.polygon_parts();
    for(auto& part:parts){map_ring(part.shell);for(auto& hole:part.holes)map_ring(hole);}
    return Roi::multipolygon(std::move(parts));
}
void work_limits(std::size_t work,std::size_t plugin){
    if(work>max_work || plugin<65536 || plugin>256u*1024*1024)throw std::invalid_argument("Format import work/plugin budget exceeds limits");
    std::size_t used=host_workspace;charge(used,plugin,work);
}
void field(const std::string& value,bool nonempty=true){detail::bounded_utf8(value,4096);if(nonempty && value.empty())throw std::invalid_argument("Empty format import field");}
std::uint64_t real_bits(double value){std::uint64_t bits;std::memcpy(&bits,&value,8);return bits;}
const std::string& imported_source_id(const Annotation& object) {
    if(!object.properties)throw std::logic_error("Annotation preview has no source binding");
    return object.properties->metadata().at("qpx.annotation-plugin.source_id");
}
ObjectPlane resolve_annotation_plane(const Document& doc,const detail::PluginAnnotationObject& source,
        const AnnotationPluginImportOptions& options,const std::atomic<bool>* cancelled) {
    auto channel=source.c,z=source.z,time=source.t;
    if(source.plane_kind==QPX_ANNOTATION_PLANE_LINEAR_POSITION) {
        if(!source.linear_position || source.linear_position>65536)throw std::out_of_range("Legacy annotation position exceeds native axis bounds");
        const auto index=std::int32_t(source.linear_position-1);
        switch(options.legacy_position_axis) {
        case AnnotationLinearAxis::Channel:channel=index;break;
        case AnnotationLinearAxis::Z:z=index;break;
        case AnnotationLinearAxis::Time:time=index;break;
        default:throw std::invalid_argument("Legacy annotation stack position requires an explicit channel/Z/time axis");
        }
    }
    const auto metadata=doc.server()->raw_metadata(cancelled);
    const auto z_planes=metadata?metadata->z_planes:1,timepoints=metadata?metadata->timepoints:1;
    auto resolve=[](std::int32_t source_index,std::uint32_t count,const std::optional<std::uint32_t>& choice,const char* axis) {
        if(source_index>=0)return std::uint32_t(source_index);
        if(choice)return *choice;
        if(count==1)return std::uint32_t(0);
        throw std::invalid_argument(std::string("Unpositioned annotation requires an explicit ")+axis+" plane");
    };
    ObjectPlane plane(channel,resolve(z,z_planes,options.unpositioned_z,"Z"),resolve(time,timepoints,options.unpositioned_time,"time"));
    doc.validate_object_plane(plane);return plane;
}
template<class Iterator,class Less> void cancellable_sort(Iterator first,Iterator last,Less less,const std::atomic<bool>* c){
    std::size_t comparisons=0;workflow_checkpoint(c);
    std::sort(first,last,[&](const auto& a,const auto& b){if((comparisons++&4095)==0)workflow_checkpoint(c);return less(a,b);});workflow_checkpoint(c);
}
std::string registry_identity(const Document& doc,const std::atomic<bool>* c){
    Sha256 hash;text(hash,"qpx.annotation-plugin-class-registry/1");hash.integer(doc.classes().size());
    for(const auto& [key,value]:doc.classes()) {workflow_checkpoint(c);text(hash,key);text(hash,value.name);text(hash,value.parent);hash.integer(value.color);hash.integer(value.alpha);hash.integer(value.color_present);}
    return hash.finish();
}
CoordinateFrame target_frame(const Document& doc,const std::atomic<bool>* c){
    auto frame=image_coordinate_frame(doc,"qpx.annotation-plugin-image/1",ObjectPlane{},c);
    frame.id="qpx.annotation-plugin-image/1:"+frame.source_id;frame.validate();return frame;
}
std::map<std::string,std::string> receipt_properties(const FormatPluginReceipt& receipt){
    (void)format_plugin_receipt_json(receipt);const auto& p=receipt.provider;
    if(p.domain!=FormatPluginDomain::Annotation)throw std::invalid_argument("Annotation import needs an annotation provider");
    const std::string prefix="qpx.annotation-plugin.";
    std::map<std::string,std::string> properties;
    auto put=[&](const std::string& name,const std::string& value){field(value,false);properties.emplace(prefix+name,value);};
    put("schema",p.abi==QPX_ANNOTATION_ABI_V6?"qpx.annotation-plugin-object/6":p.abi==4?"qpx.annotation-plugin-object/4":p.abi==3?"qpx.annotation-plugin-object/3":p.abi==2?"qpx.annotation-plugin-object/2":"qpx.annotation-plugin-object/1");put("domain","annotation");put("provider_id",p.provider_id);put("format_id",p.format_id);put("display_name",p.display_name);
    put("version",p.version);put("contract",p.contract);put("profile",p.profile);put("abi",std::to_string(p.abi));
    put("implementation_sha256",p.implementation_sha256);put("module_sha256",p.module_sha256);
    put("options",receipt.options);put("source_sha256",receipt.source_sha256);put("receipt_sha256",format_plugin_receipt_identity(receipt));
    put("dependency_count",std::to_string(p.dependencies.size()));
    for(std::size_t i=0;i<p.dependencies.size();++i){const auto key="dependency."+std::to_string(i)+".";put(key+"name",p.dependencies[i].name);put(key+"sha256",p.dependencies[i].sha256);}
    return properties;
}
std::size_t object_payload(const Annotation& object){
    std::size_t n=object.name.capacity()+object.class_name.capacity()+64;
    charge(n,object.geometry.payload_bytes(),max_work);
    if(object.properties){charge(n,object.properties->payload_bytes()+64,max_work);for(const auto& [key,value]:object.properties->metadata()){charge(n,key.capacity()-key.size()+value.capacity()-value.size(),max_work);}}
    return n;
}
std::size_t class_map_payload(const std::map<std::string,std::string>& map){std::size_t n=0;for(const auto& [a,b]:map){charge(n,128+a.capacity()+b.capacity(),max_work);}return n;}
std::size_t receipt_payload(const FormatPluginReceipt& receipt){
    std::size_t n=sizeof(receipt)+128;const auto& p=receipt.provider;
    for(const auto* s:{&p.provider_id,&p.format_id,&p.display_name,&p.version,&p.contract,&p.profile,&p.implementation_sha256,&p.module_sha256,&p.default_options,&receipt.options,&receipt.source_sha256})charge(n,s->capacity()+32,max_work);
    charge(n,product(p.dependencies.capacity(),sizeof(FormatPluginDependency)),max_work);
    for(const auto& d:p.dependencies)charge(n,d.name.capacity()+d.sha256.capacity()+64,max_work);return n;
}
void admit_annotation_append(std::size_t payload,std::size_t count,std::size_t limit){
    std::size_t work=host_workspace;charge(work,payload,limit);charge(work,payload,limit);charge(work,product(count,sizeof(AnnotationPluginObjectMapping)+256),limit);
}
}

void MatrixPluginImportOptions::validate() const {
    frame.validate();positions.validate();limits.validate();work_limits(limits.work_bytes,plugin_work_bytes);
    if(limits.format!=ExpressionCatalogueFormat::Qpx)throw std::invalid_argument("External matrix format is selected by its provider, not a legacy catalogue format");
}
void MatrixStorePluginImportOptions::validate() const {
    matrix.validate();inventory.validate();content.validate();
    detail::bounded_utf8(primary_key,4096);
    if(primary_key.empty())throw std::invalid_argument("Matrix store requires an explicit primary metadata key");
    // Check simultaneous capture bounds before observing any directory. Actual
    // primary components/membership use reader_source's native validator.
    std::size_t capture=host_workspace;
    charge(capture,matrix.plugin_work_bytes,matrix.limits.work_bytes);
    charge(capture,inventory.inventory_bytes,matrix.limits.work_bytes);
    charge(capture,inventory.inventory_bytes,matrix.limits.work_bytes);
    charge(capture,4u*1024*1024,matrix.limits.work_bytes);
    if(matrix.limits.work_bytes-capture<4u*1024*1024)
        throw WorkflowCaptureLimit("Matrix store capture leaves no indexed writer budget");
}
namespace {
void preflight_matrix_store_outputs(const std::string& directory, const std::string& positions,
        const std::string& input_project, const std::string& new_qmx, const std::string& new_project,
        bool copies_beside_input) {
    namespace fs = std::filesystem;
    const auto input = detail::export_path(directory);
    const auto table = positions.empty()?std::string{}:detail::export_path(positions);
    const auto project = detail::export_path(input_project);
    const auto qmx = detail::export_path(new_qmx);
    const auto output = detail::export_path(new_project);
    if (!fs::is_directory(fs::u8path(input)))
        throw std::invalid_argument("Matrix store requires an existing input directory");
    for (const auto* path : {&qmx, &output}) {
        detail::guard_file_output(input, "", *path);
        if(!table.empty())detail::protect_spatial_path(table, "", *path);
        detail::protect_spatial_path(project, "", *path);
        detail::guard_project_companion_output(project,*path);
        std::error_code error;
        const auto status = fs::symlink_status(fs::u8path(*path), error);
        if (error && error != std::errc::no_such_file_or_directory)
            throw fs::filesystem_error("Inspect new matrix project output", fs::u8path(*path), error);
        if (status.type() != fs::file_type::not_found)
            throw WorkflowOutputExists("Matrix project output already exists: " + *path);
    }
    detail::protect_spatial_path(qmx, "", output);
    const auto check_managed_folder = [&](const std::string& path) {
        const auto managed = fs::u8path(path).parent_path() / ".qpx-expression";
        detail::guard_file_output(input, "", managed.u8string());
        const auto folder = managed.u8string();
        std::error_code error;
        const auto status = fs::symlink_status(managed, error);
        if (error && error != std::errc::no_such_file_or_directory)
            throw fs::filesystem_error("Inspect managed matrix directory", managed, error);
        if (status.type() != fs::file_type::not_found && status.type() != fs::file_type::directory)
            throw std::invalid_argument("Invalid managed matrix directory: " + folder);
        // A file destination cannot double as the managed directory.
        const auto a = fs::weakly_canonical(managed);
        for (const auto* file : {&qmx, &output}) {
            const auto b = fs::weakly_canonical(fs::u8path(*file));
#ifdef _WIN32
            const auto& x = a.native(); const auto& y = b.native();
            const bool collision = CompareStringOrdinal(x.data(), int(x.size()), y.data(), int(y.size()), TRUE) == CSTR_EQUAL;
#else
            const bool collision = a == b;
#endif
            if (collision) throw std::invalid_argument("Output conflicts with managed matrix directory: " + folder);
        }
    };
    if(copies_beside_input)check_managed_folder(project);
    check_managed_folder(output);
}
}
void preflight_matrix_store_project_outputs(const std::string& directory, const std::string& positions,
        const std::string& input_project, const std::string& new_qmx, const std::string& new_project) {
    preflight_matrix_store_outputs(directory,positions,input_project,new_qmx,new_project,true);
}
#ifdef QUPATHXX_HAS_PROJECT
namespace {
struct PolygonMatrixTarget {
    std::vector<PolygonExpressionLink> rows;
    std::string frame_sha256;
    std::size_t work_bytes=0;
};
// Both source factories use this same catalogue/position/value authority.
ExpressionMatrixImportResult import_matrix_session(detail::MatrixPluginSession& session,
        const detail::WorkflowInput* coordinates,const std::string& store,
        const MatrixPluginImportOptions& options,const std::string& source_sha256,
        std::uint64_t source_bytes,const std::function<void()>& verify,const std::atomic<bool>* c,
        const PolygonMatrixTarget* polygons=nullptr) {
    const auto dimensions=session.metadata();
    if(!dimensions.features || dimensions.features>options.limits.max_features || !dimensions.observations || dimensions.observations>options.limits.max_observations || dimensions.features>std::numeric_limits<std::uint64_t>::max()/dimensions.observations)throw WorkflowCaptureLimit("External matrix dimensions exceed import limits");
    const auto logical_entries=dimensions.features*dimensions.observations;
    const auto entries=dimensions.stored_entries.value_or(logical_entries);
    if(entries>options.limits.max_entries)throw WorkflowCaptureLimit("External matrix entries exceed import limits");
    if(session.receipt().source_sha256!=source_sha256)throw WorkflowInputChanged("Matrix provider source differs from native snapshot");
    std::size_t reserved=host_workspace;charge(reserved,std::size_t(session.retained_work_bytes()),options.limits.work_bytes);
    if(polygons)charge(reserved,polygons->work_bytes,options.limits.work_bytes);
    if(options.limits.work_bytes-reserved<4u*1024*1024)throw WorkflowCaptureLimit("External matrix leaves no indexed writer budget");
    SpatialPositionTable table;
    ExternalMatrixReceipt receipt{session.receipt(),source_sha256,{"embedded_observation_id","embedded_x","embedded_y"}};
    if(coordinates) {
        auto position_options=options.positions;
        position_options.work_bytes=std::min(position_options.work_bytes,options.limits.work_bytes-reserved);
        table=read_spatial_positions(coordinates->path(),position_options,c);
        if(table.source_sha256!=coordinates->sha256())throw WorkflowInputChanged("Position parser source differs from native snapshot");
        if(table.observations.size()!=dimensions.observations)throw std::invalid_argument("Matrix and position observation sets differ");
        charge(reserved,product(table.observations.capacity(),sizeof(SpatialObservation)),options.limits.work_bytes);
        for(const auto& row:table.observations){workflow_checkpoint(c);charge(reserved,row.id.capacity()+32,options.limits.work_bytes);}
        cancellable_sort(table.observations.begin(),table.observations.end(),[](const auto& a,const auto& b){return a.id<b.id;},c);
        receipt.positions_sha256=coordinates->sha256();
        receipt.position_columns=options.positions.columns;
    } else if(!polygons && session.spatial_frame(c)!=detail::matrix::frame_text(options.frame)) {
        throw std::invalid_argument("Embedded matrix frame differs from the saved image frame");
    }
    const auto& store_source=session.store_source();
    std::optional<ExternalMatrixStoreReceipt> store_receipt;
    if(store_source)store_receipt=ExternalMatrixStoreReceipt{receipt,store_source->primary_key,store_source->observed_sha256,
        store_source->content_sha256,store_source->files,store_source->bytes};
    const auto abi=receipt.reader.provider.abi;
    const bool typed=abi==QPX_MATRIX_ABI_V2 || abi==QPX_MATRIX_ABI_V5;
    std::optional<detail::matrix::LinkedStoreReceipt> linked;
    if(polygons){
        if(!store_receipt || polygons->rows.size()!=dimensions.observations)throw std::logic_error("Linked matrix source or observation links missing");
        linked=detail::matrix::LinkedStoreReceipt{*store_receipt,polygons->frame_sha256};
    }
    const auto recipe=linked?detail::matrix::linked_store_recipe(*linked,dimensions.domain,dimensions.value_domain):
        store_receipt?detail::matrix::store_external_recipe_identity(*store_receipt,options.frame,dimensions.domain,dimensions.value_domain):
        typed?detail::matrix::typed_external_recipe_identity(receipt,options.frame,dimensions.domain,dimensions.value_domain):detail::matrix::external_recipe_identity(receipt,options.frame);
    ExpressionMatrixMetadata metadata;metadata.features=dimensions.features;metadata.observations=dimensions.observations;metadata.entries=entries;
    metadata.input_profile=linked?detail::matrix::linked_store_external_profile:store_receipt?(dimensions.stored_entries?detail::matrix::sparse_store_external_profile:
                                                                   detail::matrix::store_external_profile):
        dimensions.stored_entries?detail::matrix::sparse_file_external_profile:
        typed?detail::matrix::typed_external_profile:detail::matrix::external_profile;
    if(!linked)metadata.spatial_frame=options.frame;
    metadata.domain=dimensions.domain;metadata.value_domain=dimensions.value_domain;
    auto writer=linked?std::make_unique<detail::matrix::Writer>(store,metadata,options.limits,reserved,c,*linked):
        store_receipt?std::make_unique<detail::matrix::Writer>(store,metadata,options.limits,reserved,c,*store_receipt):
        std::make_unique<detail::matrix::Writer>(store,metadata,options.limits,reserved,c,receipt);
    for(std::uint64_t at=0;at<dimensions.features;){const auto count=std::min<std::uint64_t>(64,dimensions.features-at);auto rows=session.features(at,count,c);if(rows.size()!=count)throw std::invalid_argument("Matrix feature page count differs");for(const auto& row:rows){if(row.index!=at)throw std::invalid_argument("Matrix feature index differs");const auto id=detail::spatial_identifier(row.id);writer->feature_row(at++,id,row.name.empty()?id:detail::spatial_identifier(row.name),"feature");}}
    Sha256 observation_hash;text(observation_hash,"qpx.external-observation-axis/1");observation_hash.integer(dimensions.observations);
    Sha256 named_axis_hash;
    if(typed)detail::matrix::begin_named_observation_axis(named_axis_hash,dimensions.observations);
    bool named_observations=false;
    for(std::uint64_t at=0;at<dimensions.observations;) {
        const auto count=std::min<std::uint64_t>(QPX_MATRIX_SPATIAL_PAGE_V1,dimensions.observations-at);
        const auto rows=session.observations(at,count,c);
        if(rows.size()!=count)throw std::invalid_argument("Matrix observation page count differs");
        const auto embedded=coordinates || polygons?std::vector<Point>{}:session.spatial_positions(at,count,c);
        for(std::size_t i=0;i<rows.size();++i) {
            workflow_checkpoint(c);
            const auto& row=rows[i];
            if(row.index!=at)throw std::invalid_argument("Matrix observation index differs");
            const auto id=detail::spatial_identifier(row.id);
            if(polygons){
                auto link=polygons->rows[std::size_t(at)];link.observation_id=id;
                writer->observation_row(at,id,{},row.name);
                writer->polygon_link(at++,link);
                continue;
            }
            Point position;
            if(coordinates) {
                const auto found=std::lower_bound(table.observations.begin(),table.observations.end(),id,
                    [](const auto& a,const auto& b){return a.id<b;});
                if(found==table.observations.end() || found->id!=id)throw std::invalid_argument("Matrix observation is missing from positions");
                position=found->position;
            } else {
                position=embedded[i];
            }
            writer->observation_row(at++,id,position,row.name);
            text(observation_hash,id);
            if(typed) {
                detail::matrix::text(named_axis_hash,id);
                detail::matrix::text(named_axis_hash,row.name);
                named_observations|=!row.name.empty();
            }
        }
    }
    if(dimensions.stored_entries) {
        std::optional<std::uint64_t> previous;
        for(std::uint64_t at=0;at<entries;) {
            const auto count=std::min<std::uint64_t>(4096,entries-at);
            for(const auto& entry:session.sparse_values(at,count,c)) {
                if(entry.linear>=logical_entries || (previous && entry.linear<=*previous))
                    throw std::invalid_argument("Sparse matrix coordinate is outside axes or out of order");
                previous=entry.linear;
                const auto feature=entry.linear%dimensions.features,observation=entry.linear/dimensions.features;
                if(metadata.domain==ExpressionValueDomain::Counts)writer->count(feature,observation,entry.value_bits);
                else writer->continuous(feature,observation,detail::matrix::real_value(entry.value_bits));
            }
            at+=count;
        }
    } else if(metadata.domain==ExpressionValueDomain::Counts) {
        for(std::uint64_t at=0;at<entries;){const auto count=std::min<std::uint64_t>(4096,entries-at);auto values=session.values(at,count,c);if(values.size()!=count)throw std::invalid_argument("Matrix value page count differs");for(auto value:values){if((at&4095)==0)workflow_checkpoint(c);writer->count(at%dimensions.features,at/dimensions.features,value);++at;}}
    } else {
        for(std::uint64_t at=0;at<entries;){const auto count=std::min<std::uint64_t>(4096,entries-at);auto values=session.continuous_values(at,count,c);if(values.size()!=count)throw std::invalid_argument("Matrix value page count differs");for(auto value:values){if((at&4095)==0)workflow_checkpoint(c);writer->continuous(at%dimensions.features,at/dimensions.features,value);++at;}}
    }
    const auto position_bytes=coordinates?coordinates->bytes():0;
    if(position_bytes>std::numeric_limits<std::uint64_t>::max()-source_bytes)throw WorkflowCaptureLimit("Matrix input byte sum overflows");
    return writer->finish({source_sha256,recipe,named_observations?named_axis_hash.finish():observation_hash.finish()},source_bytes+position_bytes,verify);
}
}
#endif
ExpressionMatrixImportResult import_expression_matrix_plugin(const std::string& provider_id,const std::string& input,const std::string& positions,const std::string& store,const MatrixPluginImportOptions& options,const std::optional<std::string>& plugin_options,const std::atomic<bool>* c){
    return detail::import_matrix_file_guarded(provider_id,input,positions,store,options,plugin_options,{},c);
}
ExpressionMatrixImportResult detail::import_matrix_file_guarded(const std::string& provider_id,
        const std::string& input,const std::string& positions,const std::string& store,
        const MatrixPluginImportOptions& options,const std::optional<std::string>& plugin_options,
        const std::function<void()>& verify_target,const std::atomic<bool>* c) {
    options.validate();workflow_checkpoint(c);
#ifdef QUPATHXX_HAS_PROJECT
    detail::WorkflowInput primary(input,options.limits.file_bytes,false,c),coordinates(positions,options.positions.file_bytes,false,c);
    detail::ReaderFileGuard primary_guard(primary.path()),coordinates_guard(coordinates.path());primary.verify(true,c);coordinates.verify(true,c);
    auto session=detail::MatrixPluginSession::open_with_file_limit(provider_id,primary.path(),plugin_options,options.plugin_work_bytes,options.limits.file_bytes,c);
    return import_matrix_session(*session,&coordinates,store,options,primary.sha256(),primary.bytes(),[&]{
        workflow_checkpoint(c);primary_guard.verify();coordinates_guard.verify();primary.verify(false,c);coordinates.verify(false,c);session->verify_source();
        if(verify_target)verify_target();},c);
#else
    (void)provider_id;(void)input;(void)positions;(void)store;(void)plugin_options;(void)verify_target;
    throw std::runtime_error("Expression matrix storage requires native project/SQLite support");
#endif
}
namespace {
class MatrixProjectImage {
public:
    MatrixProjectImage(const std::string& path,std::uint64_t image,const std::atomic<bool>* c)
        : base_(path,1024ull*1024*1024,true,c),guard_(base_.path()),
          project_(Project::open_without_journal_recovery(base_.path())),
          document_(project_->document(image)),target_(document_->server(),c,project_->source_verification(image).get()),
          images_(project_->images()),
          managed_((std::filesystem::u8path(base_.path()).parent_path()/".qpx-expression").u8string()) {}

    void verify(const std::string& output,const std::atomic<bool>* c) const {
        base_.verify(false,c);
        guard_.verify();
        target_.verify(c);
        target_.protect(output);
        detail::protect_spatial_path(base_.path(),guard_.version()->identity,output);
        detail::guard_project_companion_output(base_.path(),output);
        detail::guard_project_export_output(*project_,images_,output,c);
        detail::guard_directory_output(managed_,output);
    }

    CoordinateFrame frame(ObjectPlane plane,const std::atomic<bool>* c) const {
        return image_coordinate_frame(*document_,detail::indexed_matrix_frame_id(*document_),plane,c);
    }

private:
    detail::WorkflowInput base_;
    detail::ReaderFileGuard guard_;
    std::shared_ptr<Project> project_;
    std::shared_ptr<Document> document_;
    detail::FormatImportImageGuard target_;
    std::vector<ProjectImage> images_;
    std::string managed_;
};
}

ExpressionMatrixImportResult index_expression_matrix_file_for_project(const std::string& provider_id,
        const std::string& input,const std::string& positions,const std::string& new_qmx,
        const std::string& input_project,std::uint64_t image,MatrixPluginImportOptions options,
        const std::optional<std::string>& plugin_options,const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto output=detail::export_path(new_qmx);
    const auto matrix=detail::export_path(input),table=detail::export_path(positions);
    const MatrixProjectImage target(input_project,image,cancelled);
    const auto verify=[&]{
        target.verify(output,cancelled);
        detail::protect_spatial_path(matrix,"",output);
        detail::protect_spatial_path(table,"",output);
    };
    verify();
    options.frame=target.frame(options.frame.plane,cancelled);
    return detail::import_matrix_file_guarded(provider_id,matrix,table,output,options,plugin_options,verify,cancelled);
}
ExpressionMatrixImportResult index_embedded_expression_matrix_for_project(const std::string& provider_id,
        const std::string& input,const std::string& new_qmx,const std::string& input_project,std::uint64_t image,
        MatrixPluginImportOptions options,const std::optional<std::string>& plugin_options,const std::atomic<bool>* c) {
    workflow_checkpoint(c);
#ifdef QUPATHXX_HAS_PROJECT
    const auto output=detail::export_path(new_qmx);
    const auto matrix=detail::export_path(input);
    const MatrixProjectImage target(input_project,image,c);
    options.frame=target.frame(options.frame.plane,c);
    options.validate();
    const detail::WorkflowInput primary(matrix,options.limits.file_bytes,false,c);
    const detail::ReaderFileGuard guard(primary.path());
    const auto protect=[&]{
        target.verify(output,c);
        detail::protect_spatial_path(primary.path(),guard.version()->identity,output);
    };
    protect();
    primary.verify(true,c);
    auto session=detail::MatrixPluginSession::open_with_file_limit(provider_id,primary.path(),plugin_options,
        options.plugin_work_bytes,options.limits.file_bytes,c);
    return import_matrix_session(*session,nullptr,output,options,primary.sha256(),primary.bytes(),[&]{
        workflow_checkpoint(c);
        guard.verify();
        primary.verify(false,c);
        session->verify_source(c);
        protect();
    },c);
#else
    (void)provider_id;(void)input;(void)new_qmx;(void)input_project;(void)image;(void)options;(void)plugin_options;
    throw std::runtime_error("Expression matrix storage requires native project/SQLite support");
#endif
}
ExpressionMatrixImportResult import_expression_matrix_store_plugin(const std::string& provider_id,
        const std::string& input,const std::string& positions,const std::string& store,
        const MatrixStorePluginImportOptions& options,const std::optional<std::string>& plugin_options,const std::atomic<bool>* c) {
    return detail::import_matrix_store_guarded(provider_id,input,positions,store,options,plugin_options,{},c);
}
ExpressionMatrixImportResult index_native_h5ad_for_project(const std::string& input,const std::string& new_qmx,
        const std::string& input_project,std::uint64_t image,H5adOptions options,
        const ExpressionMatrixImportOptions& limits,const std::atomic<bool>* c) {
    workflow_checkpoint(c);
    const auto output=detail::export_path(new_qmx);
    const auto source=detail::export_path(input);
    const MatrixProjectImage target(input_project,image,c);
    const detail::ReaderFileGuard guard(source);
    const auto protect=[&]{
        target.verify(output,c);
        guard.verify();
        detail::protect_spatial_path(source,guard.version()->identity,output);
    };
    protect();
    options.frame=target.frame(options.frame.plane,c);
    return detail::import_h5ad_matrix_guarded(source,output,std::move(options),limits,protect,c);
}
ExpressionMatrixImportResult detail::import_matrix_store_guarded(const std::string& provider_id,
        const std::string& input,const std::string& positions,const std::string& store,
        const MatrixStorePluginImportOptions& options,const std::optional<std::string>& plugin_options,
        const std::function<void()>& verify_target,const std::atomic<bool>* c) {
    options.validate();workflow_checkpoint(c);
#ifdef QUPATHXX_HAS_PROJECT
    const auto directory=detail::export_path(input),destination=detail::export_path(store);
    detail::WorkflowInput coordinates(positions,options.matrix.positions.file_bytes,false,c);
    detail::ReaderFileGuard coordinates_guard(coordinates.path());coordinates.verify(true,c);
    const auto protect=[&]{
        detail::guard_file_output(directory,"",destination);
        detail::guard_file_output(coordinates.path(),coordinates_guard.version()->identity,destination);
    };
    protect();
    auto session=detail::MatrixPluginSession::open_store(provider_id,directory,options.primary_key,plugin_options,
        options.matrix.plugin_work_bytes,options.inventory,options.content,options.matrix.limits.work_bytes-host_workspace,c);
    const auto& source=session->store_source();
    if(!source)throw std::logic_error("Matrix directory session lacks its source receipt");
    return import_matrix_session(*session,&coordinates,destination,options.matrix,source->content_sha256,source->bytes,[&]{
        workflow_checkpoint(c);coordinates_guard.verify();coordinates.verify(false,c);session->verify_source(c);protect();
        if(verify_target)verify_target();},c);
#else
    (void)provider_id;(void)input;(void)positions;(void)store;(void)plugin_options;(void)verify_target;
    throw std::runtime_error("Expression matrix storage requires native project/SQLite support");
#endif
}

ExpressionMatrixImportResult index_expression_matrix_store_for_project(const std::string& provider_id,
        const std::string& directory,const std::string& positions,const std::string& new_qmx,
        const std::string& input_project,std::uint64_t image,MatrixStorePluginImportOptions options,
        const std::optional<std::string>& plugin_options,const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto output=detail::export_path(new_qmx);
    const MatrixProjectImage target(input_project,image,cancelled);
    const auto verify=[&]{target.verify(output,cancelled);};
    verify();
    options.matrix.frame=target.frame(options.matrix.frame.plane,cancelled);
    return detail::import_matrix_store_guarded(provider_id,directory,positions,output,options,plugin_options,verify,cancelled);
}

ExpressionMatrixImportResult index_expression_matrix_store_for_project(const std::string& provider_id,
        const std::string& directory,const std::string& positions,const std::string& new_qmx,
        const MatrixStoreProjectTarget& target,MatrixStorePluginImportOptions options,
        const std::optional<std::string>& plugin_options,const std::atomic<bool>* cancelled) {
    namespace fs=std::filesystem;
    workflow_checkpoint(cancelled);
    const auto store=detail::export_path(directory),table=detail::export_path(positions);
    const auto indexed=detail::export_path(new_qmx),output=detail::export_path(target.new_project);
    const auto folder=fs::u8path(output).parent_path();
    detail::WorkflowInput base(target.input_project,1024ull*1024*1024,true,cancelled);
    const auto project=Project::open_without_journal_recovery(base.path());
    const auto document=project->document(target.image);
    detail::FormatImportImageGuard image(document->server(),cancelled,project->source_verification(target.image).get());
    const auto images=project->images();
    const auto protect_other_inputs=[&](const std::string& path) {
        detail::guard_directory_output(store,path);
        detail::protect_spatial_path(table,"",path);
        detail::protect_spatial_path(base.path(),"",path);
    };
    const auto verify=[&] {
        base.verify(false,cancelled);
        image.verify(cancelled);
        preflight_matrix_store_outputs(store,table,base.path(),indexed,output,false);
        for(const auto& path:{indexed,output}) {
            image.protect(path);
            detail::guard_project_export_output(*project,images,path,cancelled);
        }
        const auto managed=(folder/".qpx-expression").u8string();
        detail::visit_project_inputs(*project,images,[&](const std::string& path,bool directory) {
            if(directory)detail::guard_directory_output(path,managed);
        },cancelled);
        detail::guard_project_owned_copy_outputs(*project,images,folder,cancelled,protect_other_inputs);
    };
    verify();
    options.matrix.frame=image_coordinate_frame(*document,detail::indexed_matrix_frame_id(*document),options.matrix.frame.plane,cancelled);
    return detail::import_matrix_store_guarded(provider_id,store,table,indexed,options,plugin_options,verify,cancelled);
}

#ifdef QUPATHXX_HAS_PROJECT
namespace {
std::string_view polygon_fact(const Annotation& object,const char* key){
    if(!object.properties)return {};
    const auto& metadata=object.properties->metadata();
    const auto found=metadata.find(key);
    return found==metadata.end()?std::string_view{}:std::string_view(found->second);
}
bool spatialdata_polygon(const Annotation& object){
    return (object.geometry.kind()==RoiKind::Polygon || object.geometry.kind()==RoiKind::MultiPolygon) &&
        polygon_fact(object,"qpx.annotation-plugin.provider_id")==polygon_source_provider;
}
constexpr auto shape_digest="qpx.annotation-plugin.source_sha256";
constexpr auto descriptor_digest="qpx.annotation-plugin.source.spatialdata.metadata_sha256";
constexpr auto object_digest="qpx.annotation-plugin.row_sha256";
constexpr auto instance_key="qpx.annotation-plugin.source_id";
constexpr auto polygon_frame="qpx.annotation-plugin.frame_sha256";
bool string_polygon_instance(const Annotation& object){
    return polygon_fact(object,"qpx.annotation-plugin.source.geoparquet.source_id_type").empty() &&
           polygon_fact(object,"qpx.annotation-plugin.source.spatialdata.index_encoding")!="pandas-range";
}
std::string polygon_object_identity(std::string_view row,std::string_view region,bool string_instance){
    if(region.empty() && !string_instance)return std::string(row);
    Sha256 hash;text(hash,string_instance?"qpx.spatialdata-text-polygon/1":"qpx.spatialdata-named-polygon/1");
    text(hash,std::string(row));text(hash,std::string(region));
    return hash.finish();
}

void verify_polygon_link(const Document& doc,const std::string& frame,PolygonExpressionLink& row){
    const auto found=doc.objects().find(row.object_id);
    if(found==doc.objects().end())throw WorkflowInputChanged("Linked saved polygon is missing or its imported identity changed");
    const auto& object=found->second;
    const auto region=polygon_fact(object,polygon_region);
    row.string_instance=string_polygon_instance(object);
    if(!spatialdata_polygon(object) || polygon_fact(object,instance_key)!=row.instance ||
       polygon_fact(object,shape_digest)!=row.shape_sha256 || polygon_fact(object,descriptor_digest)!=row.descriptor_sha256 ||
       polygon_fact(object,polygon_frame)!=frame ||
       polygon_object_identity(polygon_fact(object,object_digest),region,row.string_instance)!=row.object_source_sha256 ||
       (!region.empty() && region!=row.region))
        throw WorkflowInputChanged("Linked saved polygon is missing or its imported identity changed");
}

class SpatialDataRegions {
    using Key=std::tuple<std::string_view,std::string_view,std::string_view,bool>;
    struct Polygon {std::uint64_t object_id;std::string_view source,region;};
    struct Source {
        detail::WorkflowInput shape,descriptor;
        detail::ReaderFileGuard shape_guard,descriptor_guard;
        Source(const std::filesystem::path& path,std::uint64_t bytes,const std::atomic<bool>* c)
            :shape((path/"shapes.parquet").u8string(),bytes,false,c),
             descriptor((path/"zarr.json").u8string(),1024u*1024,false,c),
             shape_guard(shape.path()),descriptor_guard(descriptor.path()){
            if(std::filesystem::u8path(shape.path())!=path/"shapes.parquet" ||
               std::filesystem::u8path(descriptor.path())!=path/"zarr.json")
                throw std::invalid_argument("SpatialData shape sources must be ordinary members of the selected store");
            verify(c);
        }
        void verify(const std::atomic<bool>* c) const{
            shape_guard.verify();descriptor_guard.verify();shape.verify(false,c);descriptor.verify(false,c);
        }
    };
    std::filesystem::path root_;
    std::multimap<Key,Polygon> polygons_;
    std::map<std::string,std::unique_ptr<Source>> sources_;
    detail::DirectoryInventory legacy_inventory_;
    std::map<std::string_view,std::string> legacy_digests_;
    std::set<std::string_view> checked_legacy_regions_;
    std::set<std::uint64_t> used_;
    std::size_t work_=0,limit_;
    detail::DirectoryInventoryLimits inventory_limits_;
    std::uint64_t max_file_bytes_,legacy_bytes_=0,legacy_byte_limit_;

    const std::string& legacy_digest(const FileVersion& file,const std::atomic<bool>* c){
        const auto existing=legacy_digests_.find(file.path);
        if(existing!=legacy_digests_.end())return existing->second;
        if(file.bytes>legacy_byte_limit_-legacy_bytes_)
            throw WorkflowCaptureLimit("SpatialData legacy shape comparisons exceed the store byte allowance");
        charge(work_,256,limit_);
        detail::ReaderFileGuard guard(file.path);
        detail::require_directory_file_version(file,*guard.version());
        FileFingerprintOptions options;options.byte_limit=file.bytes;options.buffer_bytes=65536;
        auto digest=fingerprint_file(file.path,options,c)->sha256;
        guard.verify();
        legacy_bytes_+=file.bytes;
        return legacy_digests_.emplace(file.path,std::move(digest)).first->second;
    }
    void require_unique_legacy_region(const std::string& region,const Source& source,const std::atomic<bool>* c){
        if(checked_legacy_regions_.count(region))return;
        if(legacy_inventory_.empty()){
            // Keep one inventory and reserve a second for publication-time currentness checks.
            charge(work_,inventory_limits_.inventory_bytes,limit_);
            legacy_inventory_=detail::observe_directory_inventory(root_/"shapes",inventory_limits_,c);
            charge(work_,detail::directory_inventory_payload(legacy_inventory_),limit_);
        }
        const auto selected_shape=legacy_inventory_.find(region+"/shapes.parquet");
        const auto selected_descriptor=legacy_inventory_.find(region+"/zarr.json");
        if(selected_shape==legacy_inventory_.end() || selected_descriptor==legacy_inventory_.end())
            throw WorkflowInputChanged("Selected SpatialData region disappeared during legacy provenance verification");
        detail::require_directory_file_version(selected_shape->second,*source.shape_guard.version());
        detail::require_directory_file_version(selected_descriptor->second,*source.descriptor_guard.version());
        for(const auto& [key,shape]:legacy_inventory_){
            workflow_checkpoint(c);
            const auto slash=key.find('/');
            if(slash==std::string::npos || std::string_view(key).substr(slash+1)!="shapes.parquet" ||
               std::string_view(key).substr(0,slash)==region || shape.bytes!=source.shape.bytes())continue;
            const auto descriptor=legacy_inventory_.find(key.substr(0,slash+1)+"zarr.json");
            if(descriptor==legacy_inventory_.end() || descriptor->second.bytes!=source.descriptor.bytes())continue;
            if(legacy_digest(descriptor->second,c)==source.descriptor.sha256() && legacy_digest(shape,c)==source.shape.sha256())
                throw std::invalid_argument("SpatialData legacy shape provenance also matches a sibling region. Reimport the intended shapes with their region names.");
        }
        checked_legacy_regions_.insert(region);
    }
public:
    SpatialDataRegions(const std::filesystem::path& root,const Document& doc,const std::string& frame,
                      std::size_t work,const MatrixStorePluginImportOptions& options,const std::atomic<bool>* cancelled)
        :root_(root),limit_(work),inventory_limits_{options.inventory.inventory_bytes,options.inventory.max_files,
            options.inventory.max_depth,options.inventory.absolute_path_bytes},max_file_bytes_(options.matrix.limits.file_bytes),
            legacy_byte_limit_(options.content.total_bytes){
        for(const auto& [id,object]:doc.objects()){
            workflow_checkpoint(cancelled);
            if(!spatialdata_polygon(object) || polygon_fact(object,polygon_frame)!=frame)continue;
            const auto row=polygon_fact(object,object_digest);
            const auto shape=polygon_fact(object,shape_digest),descriptor=polygon_fact(object,descriptor_digest);
            const auto instance=polygon_fact(object,instance_key);
            if(row.empty() || shape.empty() || descriptor.empty() || instance.empty())continue;
            charge(work_,256,limit_);
            polygons_.emplace(Key{shape,descriptor,instance,string_polygon_instance(object)},
                Polygon{id,row,polygon_fact(object,polygon_region)});
        }
    }
    void capture(PolygonMatrixTarget& target,detail::MatrixPluginSession& session,
                 std::uint64_t limit,const std::atomic<bool>* cancelled){
        const auto n=session.metadata().observations;
        if(!n || n>limit)throw WorkflowCaptureLimit("Linked observations exceed the selected matrix limit");
        charge(work_,product(n,sizeof(PolygonExpressionLink)+768),limit_);
        target.rows.reserve(std::size_t(n));
        for(std::uint64_t first=0;first<n;first+=QPX_MATRIX_LINK_PAGE_V1){
            for(auto& row:session.observation_links(first,QPX_MATRIX_LINK_PAGE_V1,cancelled)){
                workflow_checkpoint(cancelled);
                const auto& region=row.region;
                if(!valid_spatialdata_region(region))
                    throw std::invalid_argument("SpatialData region is not a single local shape element name");
                auto found=sources_.find(region);
                if(found==sources_.end()){
                    charge(work_,128u*1024,limit_);
                    auto source=std::make_unique<Source>(root_/"shapes"/std::filesystem::u8path(region),max_file_bytes_,cancelled);
                    found=sources_.emplace(region,std::move(source)).first;
                }
                const auto& source=*found->second;
                const auto matches=polygons_.equal_range({source.shape.sha256(),source.descriptor.sha256(),row.instance,row.string_instance});
                const Polygon* named=nullptr;
                const Polygon* legacy=nullptr;
                bool multiple_legacy=false,other_region=false;
                for(auto at=matches.first;at!=matches.second;++at){
                    workflow_checkpoint(cancelled);
                    const auto& candidate=at->second;
                    if(candidate.region==region){
                        if(named)throw std::invalid_argument("SpatialData instance matches multiple saved polygons");
                        named=&candidate;
                    }else if(candidate.region.empty()){
                        multiple_legacy|=legacy!=nullptr;
                        legacy=&candidate;
                    }else other_region=true;
                }
                if(multiple_legacy || (named && legacy))throw std::invalid_argument("SpatialData instance matches multiple saved polygons without region provenance");
                const auto* object=named?named:other_region?nullptr:legacy;
                if(!object)throw std::invalid_argument("SpatialData instance has no saved polygon in region: "+region+" / "+row.instance);
                if(object->region.empty())require_unique_legacy_region(found->first,source,cancelled);
                if(!used_.insert(object->object_id).second)throw std::invalid_argument("Duplicate SpatialData region and instance link");
                target.rows.push_back({object->object_id,{},std::move(row.region),std::move(row.instance),
                    source.shape.sha256(),source.descriptor.sha256(),polygon_object_identity(object->source,object->region,row.string_instance),
                    row.string_instance});
            }
        }
        target.work_bytes=work_;
    }
    void verify(const std::atomic<bool>* c) const{
        for(const auto& [name,source]:sources_){workflow_checkpoint(c);source->verify(c);}
        if(!legacy_inventory_.empty())detail::require_directory_inventory_current(legacy_inventory_,
            detail::observe_directory_inventory(root_/"shapes",inventory_limits_,c));
    }
};
}
#endif

SpatialDataExpressionAttachment attach_spatialdata_expression(const std::string& input,
        const std::string& new_qmx,const MatrixStoreProjectTarget& target,MatrixStorePluginImportOptions options,
        const std::string& plugin_options,const std::atomic<bool>* cancelled){
#ifdef QUPATHXX_HAS_PROJECT
    namespace fs=std::filesystem;
    workflow_checkpoint(cancelled);
    const auto table=fs::u8path(detail::export_path(input));
    const auto store=table.parent_path().parent_path();
    if(table.parent_path().filename()!="tables" || store.empty() || !fs::is_directory(store/"shapes") || fs::canonical(table)!=table)
        throw std::invalid_argument("Select a table inside the same local SpatialData store as its shapes");
    const auto qmx=detail::export_path(new_qmx),output=detail::export_path(target.new_project);
    const auto folder=fs::u8path(output).parent_path();
    const detail::WorkflowInput base(target.input_project,1024ull*1024*1024,true,cancelled);
    preflight_matrix_store_outputs(store.u8string(),{},base.path(),qmx,output,false);
    const auto project=Project::open_without_journal_recovery(base.path());
    const auto document=project->document(target.image);
    const detail::FormatImportImageGuard image(document->server(),cancelled,project->source_verification(target.image).get());
    const auto images=project->images();
    const auto protect_other_inputs=[&](const std::string& path){
        detail::guard_directory_output(store.u8string(),path);
        detail::protect_spatial_path(base.path(),"",path);
    };
    const auto verify_project=[&](bool writing_sidecar){
        base.verify(false,cancelled);image.verify(cancelled);
        const auto protect=[&](const std::string& path){
            protect_other_inputs(path);image.protect(path);
            detail::guard_project_export_output(*project,images,path,cancelled);
        };
        if(writing_sidecar)protect(qmx);
        protect(output);
        detail::guard_project_owned_copy_outputs(*project,images,folder,cancelled,protect_other_inputs);
    };
    verify_project(true);
    options.primary_key="zarr.json";
    options.matrix.frame=target_frame(*document,cancelled);
    options.validate();
    auto selected=nlohmann::json::parse(detail::normalize_typed_matrix_options(plugin_options));
    if(!selected.is_object())throw std::invalid_argument("SpatialData matrix options must be an object");
    if(selected.contains("spatialdata_links") && selected.at("spatialdata_links")!=true)
        throw std::invalid_argument("SpatialData attachment requires linked observations");
    selected["spatialdata_links"]=true;
    auto session=detail::MatrixPluginSession::open_store("org.qupathxx.anndata-zarr",table.u8string(),options.primary_key,
        selected.dump(),options.matrix.plugin_work_bytes,options.inventory,options.content,options.matrix.limits.work_bytes-host_workspace,cancelled);
    auto budget=options.matrix.limits.work_bytes-host_workspace;
    if(session->retained_work_bytes()>budget)throw WorkflowCaptureLimit("Linked matrix session exceeds host work allowance");
    budget-=std::size_t(session->retained_work_bytes());
    PolygonMatrixTarget polygons;polygons.frame_sha256=options.matrix.frame.sha256();
    SpatialDataRegions regions(store,*document,polygons.frame_sha256,budget,options,cancelled);
    regions.capture(polygons,*session,options.matrix.limits.max_observations,cancelled);
    const auto verify_sources=[&]{regions.verify(cancelled);session->verify_source(cancelled);};
    const auto verify=[&]{verify_project(true);verify_sources();};
    const auto& store_source=session->store_source().value();
    const auto indexed=import_matrix_session(*session,nullptr,qmx,options.matrix,store_source.content_sha256,
        store_source.bytes,verify,cancelled,&polygons);
    const auto source=open_expression_matrix(indexed.path,indexed.file_sha256,64u*1024*1024,options.matrix.limits.store_bytes,cancelled);
    const auto id=detail::prepare_expression_matrix_attachment(*project,target.image,source,cancelled);
    project->save_new(output,512ull*1024*1024,1024ull*1024*1024,cancelled,[&]{
        verify_project(false);verify_sources();source->require_current(cancelled);
    });
    return {output,id,indexed.file_sha256,indexed.metadata.observations};
#else
    (void)input;(void)new_qmx;(void)target;(void)options;(void)plugin_options;(void)cancelled;
    throw std::runtime_error("SpatialData expression attachment requires native project/SQLite support");
#endif
}

std::vector<PolygonExpressionLink> spatialdata_expression_links(const Project& project,std::uint64_t image,
        const std::string& association_id,std::uint64_t first,std::size_t count,const std::atomic<bool>* cancelled){
#ifdef QUPATHXX_HAS_PROJECT
    if(!count || count>4096)throw std::invalid_argument("Polygon link page allows 1 through 4096 rows");
    const auto request=expression_matrix_open_request(project,image,association_id);
    const auto source=request.open(64u*1024*1024,cancelled);
    if(source->metadata().input_profile!=detail::matrix::linked_store_external_profile || first>source->metadata().observations)
        throw std::invalid_argument("Saved association has no requested polygon link page");
    const auto doc=project.document(image);
    const detail::FormatImportImageGuard guard(doc->server(),cancelled,project.source_verification(image).get());
    const detail::ReaderFileGuard matrix_guard(source->path());
    source->require_current(cancelled);
    detail::matrix::Database db(source->path(),false,64u*1024*1024,cancelled);
    const auto frame=detail::matrix::load_linked_store_receipt(db).target_frame_sha256;
    if(target_frame(*doc,cancelled).sha256()!=frame)throw WorkflowInputChanged("Stored polygon links refer to another image frame");
    const auto length=std::min<std::uint64_t>(count,source->metadata().observations-first);
    detail::matrix::Statement links(db,"SELECT l.observation,l.object_id,o.id,l.region,l.instance,l.shape_sha256,l.descriptor_sha256,l.object_source_sha256 FROM polygon_links l JOIN observations o ON o.idx=l.observation WHERE l.observation>=? AND l.observation<? ORDER BY l.observation");
    links.number(1,first);links.number(2,first+length);
    std::vector<PolygonExpressionLink> result;result.reserve(std::size_t(length));
    while(links.step()){
        workflow_checkpoint(cancelled);
        if(links.number(0)!=first+result.size() || result.size()>=length)throw WorkflowInputChanged("Stored polygon link axis differs");
        auto row=detail::matrix::polygon_expression_link(links);
        verify_polygon_link(*doc,frame,row);
        result.push_back(std::move(row));
    }
    if(result.size()!=length)throw WorkflowInputChanged("Stored polygon link page is incomplete");
    db.admit(product(result.capacity(),sizeof(PolygonExpressionLink)+768));matrix_guard.verify();source->require_current(cancelled);guard.verify(cancelled);
    return result;
#else
    (void)project;(void)image;(void)association_id;(void)first;(void)count;(void)cancelled;
    throw std::runtime_error("SpatialData expression links require native project/SQLite support");
#endif
}

std::vector<std::uint64_t> detail::spatialdata_polygon_observations(const Project& project,std::uint64_t image,
    const ExpressionMatrixSource& source,const std::vector<std::uint64_t>& polygons,std::size_t work,
    const std::atomic<bool>* c) {
#ifdef QUPATHXX_HAS_PROJECT
    if(source.metadata().input_profile!=matrix::linked_store_external_profile)
        throw std::invalid_argument("Polygon cohorts require a SpatialData linked matrix");
    const auto document=project.document(image);
    const FormatImportImageGuard guard(document->server(),c,project.source_verification(image).get());
    const ReaderFileGuard matrix_guard(source.path());
    source.require_current(c);
    std::size_t retained=source.payload_bytes();
    charge(retained,product(polygons.size(),sizeof(std::uint64_t)),work);
    matrix::Database db(source.path(),false,work-retained,c);
    const auto frame=matrix::load_linked_store_receipt(db).target_frame_sha256;
    if(target_frame(*document,c).sha256()!=frame)throw WorkflowInputChanged("Stored polygon links refer to another image frame");
    std::array<unsigned char,8> key{};
    matrix::Statement link(db,"SELECT l.observation,l.object_id,o.id,l.region,l.instance,l.shape_sha256,l.descriptor_sha256,l.object_source_sha256 FROM polygon_links l JOIN observations o ON o.idx=l.observation WHERE l.object_id=?");
    std::vector<std::uint64_t> indices;indices.reserve(polygons.size());
    for(const auto id:polygons){
        workflow_checkpoint(c);
        key=matrix::encoded(id);
        link.value(1,key);
        if(!link.step())throw std::invalid_argument("Selected polygon has no SpatialData expression link");
        auto row=matrix::polygon_expression_link(link);
        verify_polygon_link(*document,frame,row);
        indices.push_back(link.number(0));
        link.reset();
    }
    db.admit(4096);matrix_guard.verify();source.require_current(c);guard.verify(c);
    return indices;
#else
    (void)project;(void)image;(void)source;(void)polygons;(void)work;(void)c;
    throw std::runtime_error("Polygon cohorts require native project/SQLite support");
#endif
}
std::optional<ExternalMatrixReceipt> external_expression_matrix_receipt(const ExpressionMatrixSource& source,std::size_t work,const std::atomic<bool>* c){
#ifdef QUPATHXX_HAS_PROJECT
    detail::matrix::work_limit(work);source.require_current(c);detail::ReaderFileGuard guard(source.path());detail::matrix::no_sidecars(source.path());
    detail::matrix::Database db(source.path(),false,work,c);auto metadata=detail::matrix::load_meta(db,nullptr,c);detail::matrix::bind_file_identity(metadata,source.file_sha256());
    if(metadata.source_sha256!=source.metadata().source_sha256)throw WorkflowInputChanged("Expression receipt source identity differs");
    auto receipt=detail::matrix::load_external_receipt(db);
    std::size_t bytes=source.payload_bytes();charge(bytes,host_workspace,work);db.admit(bytes);guard.verify();source.require_current(c);return receipt;
#else
    (void)source;(void)work;(void)c;throw std::runtime_error("Expression matrix storage requires native project/SQLite support");
#endif
}

std::optional<ExternalMatrixStoreReceipt> external_expression_matrix_store_receipt(const ExpressionMatrixSource& source,
        std::size_t work,const std::atomic<bool>* c) {
#ifdef QUPATHXX_HAS_PROJECT
    detail::matrix::work_limit(work);source.require_current(c);detail::ReaderFileGuard guard(source.path());detail::matrix::no_sidecars(source.path());
    detail::matrix::Database db(source.path(),false,work,c);auto metadata=detail::matrix::load_meta(db,nullptr,c);detail::matrix::bind_file_identity(metadata,source.file_sha256());
    if(metadata.source_sha256!=source.metadata().source_sha256)throw WorkflowInputChanged("Expression receipt source identity differs");
    auto receipt=detail::matrix::load_external_store_receipt(db);
    std::size_t bytes=source.payload_bytes();charge(bytes,host_workspace,work);db.admit(bytes);guard.verify();source.require_current(c);return receipt;
#else
    (void)source;(void)work;(void)c;throw std::runtime_error("Expression matrix storage requires native project/SQLite support");
#endif
}

void AnnotationPluginImportOptions::validate() const {
    work_limits(work_bytes,plugin_work_bytes);field(frame_id,false);
    if(!file_bytes || file_bytes>1024ull*1024*1024 || !max_points || max_points>1000000 || !max_geometry_bytes || max_geometry_bytes>1024ull*1024*1024 || class_map.size()>4096)throw std::invalid_argument("Annotation plugin input/object/geometry/class-map limit exceeds bounds");
    if(!max_source_bytes || max_source_bytes>1024ull*1024*1024 || (unpositioned_z && *unpositioned_z>=65536) ||
        (unpositioned_time && *unpositioned_time>=65536) || std::uint32_t(legacy_position_axis)>3)
        throw std::invalid_argument("Annotation source metadata/plane policy exceeds bounds");
    for(const auto& [source,target]:class_map){field(source);field(target);}
    std::size_t bytes=host_workspace;charge(bytes,plugin_work_bytes,work_bytes);charge(bytes,class_map_payload(class_map),work_bytes);
}
CoordinateFrame annotation_plugin_target_frame(const Document& doc,const std::atomic<bool>* c){detail::FormatImportImageGuard guards(doc.server(),c);auto frame=target_frame(doc,c);guards.verify(c);return frame;}

struct AnnotationPluginPreview::Data {
    std::shared_ptr<const char> document;std::uint64_t revision=0;std::shared_ptr<ImageServer> server;
    std::string registry,sha;CoordinateFrame frame;FormatPluginReceipt receipt;
    std::map<std::string,ObjectClass> mapped_classes;
    std::unique_ptr<detail::WorkflowInput> input;std::vector<Annotation> objects;
    std::thread::id owner;std::size_t payload=0,work=0;bool consumed=false;
};
struct FormatImportKernel {
    static AnnotationPluginPreview capture(const Document& doc,const std::string& provider,const std::string& input,const AnnotationPluginImportOptions& options,const std::optional<std::string>& plugin_options,const std::atomic<bool>* c,bool stored_ome_tiff=false){
        options.validate();workflow_checkpoint(c);
        auto data=std::make_unique<AnnotationPluginPreview::Data>();data->document=doc.analysis_identity_.token;data->revision=doc.revision();data->server=doc.server();data->owner=std::this_thread::get_id();data->work=options.work_bytes;
        std::size_t retained=sizeof(*data)+options.frame_id.capacity()+class_map_payload(options.class_map);
        for(const auto& [label,key]:options.class_map){workflow_checkpoint(c);const auto found=doc.classes().find(key);if(found==doc.classes().end())throw std::invalid_argument("Annotation class mapping names an absent native class key");if(data->mapped_classes.emplace(key,found->second).second)charge(retained,192+key.capacity()+found->second.name.capacity()+found->second.parent.capacity(),options.work_bytes);}
        data->registry=registry_identity(doc,c);detail::FormatImportImageGuard target_guards(doc.server(),c);data->frame=target_frame(doc,c);
        if(!options.frame_id.empty() && options.frame_id!=data->frame.id)throw std::invalid_argument("Annotation target frame ID differs from current native image frame");
        data->input=std::make_unique<detail::WorkflowInput>(input,options.file_bytes,false,c);detail::ReaderFileGuard source_guard(data->input->path());data->input->verify(true,c);
        // WorkflowInput owns the canonical path, SHA and one bounded FileVersion.
        // Reserve that version's maximum path/tokens without exposing or growing
        // the legacy input class solely for this importer.
        charge(retained,data->input->path().capacity()+data->input->sha256().capacity()+data->frame.id.capacity()+data->frame.source_id.capacity()+data->registry.capacity()+65536,options.work_bytes);
        std::size_t live=host_workspace;charge(live,retained,options.work_bytes);charge(live,options.plugin_work_bytes,options.work_bytes);
        auto effective_options=plugin_options;
        const auto ome_frame=provider==ome_roi_provider && data->server->reader_id()=="tiff"?
            detail::ome_tiff_roi_frame(*detail::open_project_image_reader(doc,c),data->input->sha256()):std::nullopt;
        if(stored_ome_tiff){
            if(!ome_frame || ome_frame->image_id.empty())throw std::invalid_argument("OME XML must match the selected native OME-TIFF series and its referenced ROIs");
            effective_options=nlohmann::json{{"image_id",ome_frame->image_id}}.dump();
        }else if(ome_frame && ome_frame->orientation!=1){
            throw std::invalid_argument("Matching OME-TIFF ROI XML requires explicit stored-coordinate import for this orientation");
        }
        auto session=detail::AnnotationPluginSession::open(provider,data->input->path(),effective_options,options.plugin_work_bytes,c);
        if(session->receipt().source_sha256!=data->input->sha256())throw WorkflowInputChanged("Annotation provider source differs from native snapshot");
        const auto count=session->metadata().points;if(!count || count>options.max_points)throw WorkflowCaptureLimit("Annotation plugin object count exceeds import limit");
        const auto abi=session->receipt().provider.abi;
        const auto& source_metadata=session->metadata();
        if(abi==QPX_ANNOTATION_ABI_V6 &&
           (source_metadata.canvas_width!=std::uint64_t(data->frame.width) ||
            source_metadata.canvas_height!=std::uint64_t(data->frame.height)))
            throw std::invalid_argument("Annotation canvas dimensions differ from the target level-zero image: "+
                std::to_string(source_metadata.canvas_width)+"x"+std::to_string(source_metadata.canvas_height)+
                " versus "+std::to_string(data->frame.width)+"x"+std::to_string(data->frame.height));
        const bool geometry=abi>=2,source_facts=abi>=3;
        if(!source_facts && (options.unpositioned_z || options.unpositioned_time || options.legacy_position_axis!=AnnotationLinearAxis::Unspecified))
            throw std::invalid_argument("Source-plane choices require an annotation ABI3 provider");
        const auto expected_source=session->metadata().source_bytes,expected_properties=session->metadata().properties;
        if(expected_source>options.max_source_bytes)throw WorkflowCaptureLimit("Annotation source metadata bytes exceed import limit");
        std::uint64_t received_source=0,received_properties=0;
        const auto expected_geometry=session->metadata().geometry_bytes;
        if(expected_geometry>options.max_geometry_bytes)throw WorkflowCaptureLimit("Annotation plugin geometry bytes exceed import limit");
        std::uint64_t received_geometry=0;
        data->receipt=session->receipt();auto common=receipt_properties(data->receipt);
        if(abi==2)common.emplace("qpx.annotation-plugin.geometry_encoding","qro/1");
        // Receipts are bounded independently; the serialized owner and all map
        // construction scratch fit host_workspace. Persisted per-row copies are
        // charged using the native ObjectProperties authority below.
        charge(retained,receipt_payload(data->receipt),options.work_bytes);
        Sha256 recipe;text(recipe,abi==QPX_ANNOTATION_ABI_V6?"qpx.annotation-plugin-recipe/6":abi==5?"qpx.annotation-plugin-recipe/5":abi==4?"qpx.annotation-plugin-recipe/4":source_facts?"qpx.annotation-plugin-recipe/3":geometry?"qpx.annotation-plugin-recipe/2":"qpx.annotation-plugin-recipe/1");text(recipe,format_plugin_receipt_identity(data->receipt));text(recipe,data->frame.sha256());text(recipe,data->registry);recipe.integer(count);recipe.integer(options.class_map.size());for(const auto& [label,key]:options.class_map){text(recipe,label);text(recipe,key);}
        if(provider==polygon_source_provider){
            const auto region=spatialdata_shape_region(data->input->path());
            if(!region.empty()){
                common.emplace(polygon_region,region);
                text(recipe,"qpx.spatialdata-shape-region/1");text(recipe,region);
            }
        }
        if(abi==QPX_ANNOTATION_ABI_V6){
            recipe.integer(source_metadata.canvas_width);recipe.integer(source_metadata.canvas_height);
            common.emplace("qpx.annotation-plugin.canvas_width",std::to_string(source_metadata.canvas_width));
            common.emplace("qpx.annotation-plugin.canvas_height",std::to_string(source_metadata.canvas_height));
        }
        if(source_facts){recipe.integer(options.unpositioned_z?*options.unpositioned_z:UINT64_MAX);recipe.integer(options.unpositioned_time?*options.unpositioned_time:UINT64_MAX);recipe.integer(std::uint32_t(options.legacy_position_axis));}
        if(stored_ome_tiff){
            text(recipe,"ome-tiff-stored-edge-coordinates/1");recipe.integer(ome_frame->orientation);
            recipe.integer(ome_frame->width);recipe.integer(ome_frame->height);
            common.emplace("qpx.annotation-plugin.ome_tiff_coordinates","stored-pixel-edges/1");
            common.emplace("qpx.annotation-plugin.ome_tiff_orientation",std::to_string(ome_frame->orientation));
        }
        const auto recipe_sha=recipe.finish();
        const auto object_array=product(count,sizeof(Annotation));
        std::size_t capture_used=host_workspace;charge(capture_used,std::size_t(session->retained_work_bytes()),options.work_bytes);charge(capture_used,retained,options.work_bytes);charge(capture_used,object_array,options.work_bytes);
        data->objects.reserve(std::size_t(count));charge(retained,product(data->objects.capacity(),sizeof(Annotation)),options.work_bytes);
        Sha256 preview;text(preview,abi==QPX_ANNOTATION_ABI_V6?"qpx.annotation-plugin-preview/6":abi==5?"qpx.annotation-plugin-preview/5":abi==4?"qpx.annotation-plugin-preview/4":source_facts?"qpx.annotation-plugin-preview/3":geometry?"qpx.annotation-plugin-preview/2":"qpx.annotation-plugin-preview/1");text(preview,recipe_sha);preview.integer(count);
        for(std::uint64_t at=0;at<count;){
            const auto n=std::min<std::uint64_t>(geometry?1:64,count-at);
            std::size_t page_used=host_workspace;charge(page_used,std::size_t(session->retained_work_bytes()),options.work_bytes);charge(page_used,retained,options.work_bytes);
            auto rows=session->objects(at,n,options.work_bytes-page_used,c);
            if(rows.size()!=n)throw std::invalid_argument("Annotation object page count differs");
            for(const auto& row:rows){workflow_checkpoint(c);const auto id=detail::spatial_identifier(row.source_id);field(row.class_label,false);
                if(!source_facts && (row.z<0 || row.t<0))throw std::invalid_argument("Annotation plugin Z/time must be explicit nonnegative indices");
                const auto canvas_width=stored_ome_tiff?ome_frame->width:data->frame.width;
                const auto canvas_height=stored_ome_tiff?ome_frame->height:data->frame.height;
                if(row.canvas_width && (row.canvas_width!=canvas_width || row.canvas_height!=canvas_height))throw std::invalid_argument("Annotation source mask canvas differs from the selected image coordinate frame");
                const auto plane=source_facts?resolve_annotation_plane(doc,row,options,c):ObjectPlane(row.c,std::uint32_t(row.z),std::uint32_t(row.t));doc.validate_object_plane(plane);
                std::string native_class;if(!row.class_label.empty()){const auto mapped=options.class_map.find(row.class_label);if(mapped==options.class_map.end())throw std::invalid_argument("Annotation source class has no explicit native class mapping");native_class=mapped->second;}
                if(row.geometry_bytes>expected_geometry-received_geometry)throw std::invalid_argument("Annotation geometry byte total differs");received_geometry+=row.geometry_bytes;
                if(row.source_bytes>expected_source-received_source || row.source_properties.size()>expected_properties-received_properties)throw std::invalid_argument("Annotation source metadata totals differ");
                received_source+=row.source_bytes;received_properties+=row.source_properties.size();
                Sha256 row_hash;text(row_hash,abi==QPX_ANNOTATION_ABI_V6?"qpx.annotation-plugin-row/6":abi==5?"qpx.annotation-plugin-row/5":abi==4?"qpx.annotation-plugin-row/4":source_facts?"qpx.annotation-plugin-row/3":geometry?"qpx.annotation-plugin-row/2":"qpx.annotation-plugin-row/1");row_hash.integer(at);text(row_hash,id);text(row_hash,row.class_label);text(row_hash,native_class);
                if(geometry)text(row_hash,row.geometry_sha256);else{row_hash.integer(real_bits(row.x));row_hash.integer(real_bits(row.y));}row_hash.integer(std::uint64_t(std::int64_t(row.c)));row_hash.integer(std::uint32_t(row.z));row_hash.integer(std::uint32_t(row.t));
                if(source_facts){text(row_hash,row.display_name);text(row_hash,row.canonical_geometry_sha256);row_hash.integer(row.geometry_encoding);row_hash.integer(row.plane_kind);row_hash.integer(row.linear_position);row_hash.integer(std::uint64_t(std::int64_t(plane.c)));row_hash.integer(plane.z);row_hash.integer(plane.t);row_hash.integer(row.color_rgb.has_value());if(row.color_rgb)row_hash.integer(*row.color_rgb);row_hash.integer(row.source_properties.size());for(const auto& [key,value]:row.source_properties){text(row_hash,key);text(row_hash,value);}}
                if(abi>=4)row_hash.integer(row.locked);
                const auto row_sha=row_hash.finish();text(preview,row_sha);
                auto properties=common;const std::string prefix="qpx.annotation-plugin.";properties.emplace(prefix+"source_id",id);properties.emplace(prefix+"source_class",row.class_label);properties.emplace(prefix+"native_class",native_class);properties.emplace(prefix+"source_row",std::to_string(at));properties.emplace(prefix+"frame_sha256",data->frame.sha256());properties.emplace(prefix+"recipe_sha256",recipe_sha);properties.emplace(prefix+"row_sha256",row_sha);
                if(geometry)properties.emplace(prefix+"geometry_sha256",row.geometry_sha256);
                if(source_facts){
                    properties.emplace(prefix+"geometry_encoding",row.geometry_encoding==1?"qro/1":row.geometry_encoding==2?"even-odd-rings/1":"binary-mask/1");
                    properties.emplace(prefix+"canonical_geometry_sha256",row.canonical_geometry_sha256);
                    properties.emplace(prefix+"source_c",std::to_string(row.c));properties.emplace(prefix+"source_z",std::to_string(row.z));properties.emplace(prefix+"source_t",std::to_string(row.t));
                    properties.emplace(prefix+"plane_kind",std::to_string(row.plane_kind));properties.emplace(prefix+"linear_position",std::to_string(row.linear_position));
                    for(const auto& [key,value]:row.source_properties)if(!properties.emplace(prefix+"source."+key,value).second)throw std::invalid_argument("Source fact collides with native receipt");
                }
                if(abi>=4)properties.emplace(prefix+"locked",row.locked?"true":"false");
                auto imported_geometry=row.geometry;
                if(stored_ome_tiff && ome_frame->orientation!=1){
                    auto transform_work=page_used;
                    charge(transform_work,product(row.geometry.payload_bytes(),8),options.work_bytes);
                    imported_geometry=orient_ome_tiff_geometry(row.geometry,*ome_frame,c);
                }
                Annotation object;object.id=at+1;object.name=source_facts && !row.display_name.empty()?row.display_name:id;object.geometry=std::move(imported_geometry);object.class_name=std::move(native_class);object.plane=plane;object.properties=std::make_shared<const ObjectProperties>(std::move(properties),std::map<std::string,double>{},row.locked,row.color_rgb);
                auto peak=host_workspace;charge(peak,std::size_t(session->retained_work_bytes()),options.work_bytes);charge(peak,retained,options.work_bytes);charge(peak,object_payload(object),options.work_bytes);
                charge(retained,object_payload(object),options.work_bytes);data->objects.push_back(std::move(object));++at;
            }
        }
        if(received_geometry!=expected_geometry || received_source!=expected_source || received_properties!=expected_properties)throw std::invalid_argument("Annotation geometry/source metadata total differs");
        session->verify_source();source_guard.verify();data->input->verify(false,c);target_guards.verify(c);session.reset();
        // Exact IDs are never parsed as numbers. Sort views into immutable owned
        // names only after releasing the DLL reservation; comparisons poll cancel.
        std::size_t sort_work=host_workspace;charge(sort_work,retained,options.work_bytes);charge(sort_work,product(count,sizeof(std::string_view)),options.work_bytes);
        std::vector<std::string_view> ids;ids.reserve(std::size_t(count));for(const auto& object:data->objects){workflow_checkpoint(c);ids.emplace_back(imported_source_id(object));}
        cancellable_sort(ids.begin(),ids.end(),[](auto a,auto b){return a<b;},c);for(std::size_t i=1;i<ids.size();++i){if((i&4095)==0)workflow_checkpoint(c);if(ids[i]==ids[i-1])throw std::invalid_argument("Annotation plugin source IDs are not unique");}
        if(doc.analysis_identity_.token!=data->document || doc.revision()!=data->revision || doc.server()!=data->server || registry_identity(doc,c)!=data->registry || target_frame(doc,c).sha256()!=data->frame.sha256())throw WorkflowInputChanged("Annotation target changed during preview");
        source_guard.verify();data->input->verify(false,c);target_guards.verify(c);workflow_checkpoint(c);data->sha=preview.finish();charge(retained,data->sha.capacity(),options.work_bytes);data->payload=retained;
        admit_annotation_append(data->payload,data->objects.size(),data->work);
        return AnnotationPluginPreview(std::move(data));
    }
    static AnnotationPluginImportResult apply(Document& doc,AnnotationPluginPreview& preview,const std::atomic<bool>* c){
        if(!preview.data_ || preview.data_->consumed)throw std::logic_error("Annotation plugin preview is absent or already consumed");auto& data=*preview.data_;workflow_require_owner(data.owner);workflow_checkpoint(c);
        if(doc.analysis_identity_.token!=data.document || doc.revision()!=data.revision || doc.server()!=data.server || data.server->closed())throw WorkflowInputChanged("Annotation preview belongs to a changed or different document");
        if(registry_identity(doc,c)!=data.registry)throw WorkflowInputChanged("Annotation class registry changed since preview");
        for(const auto& [key,value]:data.mapped_classes){const auto found=doc.classes().find(key);if(found==doc.classes().end() || !(found->second==value))throw WorkflowInputChanged("Mapped annotation class changed since preview");}
        detail::FormatImportImageGuard target_guards(doc.server(),c);detail::ReaderFileGuard input_guard(data.input->path());data.input->verify(true,c);
        if(target_frame(doc,c).sha256()!=data.frame.sha256())throw WorkflowInputChanged("Annotation target frame changed since preview");
        // Account the result copy and a conservative private append transaction
        // (copied rows, ID maps, edit/undo nodes). Document retains its own quota.
        admit_annotation_append(data.payload,data.objects.size(),data.work);
        AnnotationPluginImportResult result;result.receipt=data.receipt;result.preview_sha256=data.sha;result.objects.reserve(data.objects.size());
        for(const auto& object:data.objects){workflow_checkpoint(c);doc.validate_object_plane(object.plane);if(!object.class_name.empty() && doc.classes().find(object.class_name)==doc.classes().end())throw WorkflowInputChanged("Mapped annotation class is unavailable");result.objects.push_back({imported_source_id(object),0});}
        input_guard.verify();data.input->verify(false,c);target_guards.verify(c);workflow_checkpoint(c);
        const auto assigned=doc.append_objects(data.objects,{},"Import plugin annotations");
        // append_objects has completed its one atomic transaction. No allocations,
        // cancellation or fallible source checks are permitted after publication.
        for(std::size_t i=0;i<assigned.size();++i)result.objects[i].object_id=assigned[i];data.consumed=true;return result;
    }
};
AnnotationPluginPreview::AnnotationPluginPreview(std::unique_ptr<Data> value):data_(std::move(value)){}
AnnotationPluginPreview::AnnotationPluginPreview(AnnotationPluginPreview&&) noexcept=default;
AnnotationPluginPreview& AnnotationPluginPreview::operator=(AnnotationPluginPreview&&) noexcept=default;
AnnotationPluginPreview::~AnnotationPluginPreview()=default;
const FormatPluginReceipt& AnnotationPluginPreview::receipt() const {if(!data_)throw std::logic_error("Moved annotation preview");return data_->receipt;}
const CoordinateFrame& AnnotationPluginPreview::frame() const {if(!data_)throw std::logic_error("Moved annotation preview");return data_->frame;}
const std::vector<Annotation>& AnnotationPluginPreview::objects() const {if(!data_)throw std::logic_error("Moved annotation preview");return data_->objects;}
const std::string& AnnotationPluginPreview::sha256() const {if(!data_)throw std::logic_error("Moved annotation preview");return data_->sha;}
std::size_t AnnotationPluginPreview::payload_bytes() const {if(!data_)throw std::logic_error("Moved annotation preview");return data_->payload;}
bool AnnotationPluginPreview::consumed() const noexcept {return data_ && data_->consumed;}
AnnotationPluginPreview preview_annotation_plugin(const Document& doc,const std::string& provider,const std::string& input,const AnnotationPluginImportOptions& options,const std::optional<std::string>& plugin_options,const std::atomic<bool>* c){return FormatImportKernel::capture(doc,provider,input,options,plugin_options,c);}
AnnotationPluginPreview preview_ome_tiff_annotations(const Document& doc,const std::string& xml,const AnnotationPluginImportOptions& options,const std::atomic<bool>* c){return FormatImportKernel::capture(doc,ome_roi_provider,xml,options,std::nullopt,c,true);}
AnnotationPluginImportResult apply_annotation_plugin(Document& doc,AnnotationPluginPreview& preview,const std::atomic<bool>* c){return FormatImportKernel::apply(doc,preview,c);}

namespace {
struct AnnotationMetadataInput {
    detail::WorkflowInput input;
    detail::ReaderFileGuard guard;

    AnnotationMetadataInput(const std::string& path,const std::atomic<bool>* c)
        :input(path,16u*1024,false,c),guard(input.path()) {input.verify(true,c);}

    nlohmann::json read(const std::atomic<bool>* c) const {
        const auto bytes=detail::read_workflow_input(input,c);
        detail::StrictJson strict("annotation metadata JSON");
        (void)nlohmann::json::sax_parse(bytes,&strict);
        auto value=nlohmann::json::parse(bytes);
        if(!value.is_object())throw std::invalid_argument("Annotation metadata must be a JSON object");
        return value;
    }

    void protect(const std::string& output,const std::atomic<bool>* c) const {
        guard.verify();input.verify(false,c);
        detail::protect_spatial_path(input.path(),guard.version()->identity,output);
    }
};
}

ProjectAnnotationImportResult import_project_annotations(const std::string& project_path,
    std::uint64_t image,const std::string& provider,const std::string& input,const std::string& destination,
    const ProjectAnnotationImportOptions& options,const std::atomic<bool>* c) {
    using json=nlohmann::json;
    const bool spatialdata=provider==polygon_source_provider;
    const auto& metadata_path=options.metadata_path;
    const auto& raster_path=options.spatialdata_image_metadata_path;
    auto provider_options=options.provider_options;
    if(raster_path && !spatialdata)throw std::invalid_argument("SpatialData raster metadata requires the SpatialData shapes provider");
    if(options.ome_tiff_stored_coordinates && (provider!=ome_roi_provider || provider_options || metadata_path))
        throw std::invalid_argument("Stored-coordinate OME-TIFF import selects ROIs from the saved image series");
    options.interpretation.validate();
    auto output=detail::export_path(destination);
    if(std::filesystem::exists(std::filesystem::u8path(output)))throw WorkflowOutputExists("Project output already exists");
    detail::WorkflowInput primary(project_path,1024ull*1024*1024,true,c),points(input,options.interpretation.file_bytes,false,c);
    detail::ReaderFileGuard project_file(primary.path()),point_file(points.path());
    primary.verify(true,c);points.verify(true,c);
    std::optional<AnnotationMetadataInput> metadata_input,raster_input,level_input;
    const auto project=Project::open_without_journal_recovery(primary.path());
    const auto document=project->document(image);
    if(metadata_path || spatialdata) {
        const auto annotation_file=std::filesystem::u8path(points.path());
        const auto sibling=annotation_file.parent_path()/"zarr.json";
        metadata_input.emplace(metadata_path?*metadata_path:sibling.u8string(),c);
        const auto metadata_file=std::filesystem::u8path(metadata_input->input.path());
        if(!metadata_path && metadata_file!=sibling)
            throw std::invalid_argument("SpatialData shapes require an ordinary sibling zarr.json descriptor");
        if(metadata_file.parent_path()!=annotation_file.parent_path())
            throw std::invalid_argument("Annotation metadata must be a sibling of the annotation data file");
        if(metadata_input->guard.version()->identity==point_file.version()->identity)
            throw std::invalid_argument("Annotation metadata and data must be separate files");
        const auto normalized=provider_options?detail::normalize_reader_plugin_options(*provider_options):std::string{};
        auto bound=normalized.empty()?json::object():json::parse(normalized);
        for(const auto* key:{"companion_metadata","companion_sha256","companion_name","image_raster"})
            if(bound.contains(key))throw std::invalid_argument("Annotation companion fields require a guarded metadata input");
        bound["companion_metadata"]=metadata_input->read(c);
        bound["companion_sha256"]=metadata_input->input.sha256();
        bound["companion_name"]=metadata_file.filename().u8string();
        if(raster_path) {
            if(bound.contains("image_to_coordinate_system"))
                throw std::invalid_argument("Select the SpatialData raster metadata or an explicit image affine");
            raster_input.emplace(*raster_path,c);
            const auto group=std::filesystem::u8path(raster_input->input.path());
            const auto raster_parent=group.parent_path().parent_path();
            const auto shapes_parent=metadata_file.parent_path().parent_path();
            const bool label=raster_parent.filename()=="labels";
            if(group.filename()!="zarr.json" || (!label && raster_parent.filename()!="images") ||
               shapes_parent.filename()!="shapes" || raster_parent.parent_path()!=shapes_parent.parent_path())
                throw std::invalid_argument("SpatialData shape and raster groups must belong to the same local store");
            const auto array=group.parent_path()/"s0"/"zarr.json";
            level_input.emplace(array.u8string(),c);
            if(std::filesystem::u8path(level_input->input.path())!=array)
                throw std::invalid_argument("SpatialData level-zero metadata must belong to the selected image group");
            auto group_metadata=raster_input->read(c);
            if(label!=group_metadata.contains(json::json_pointer("/attributes/ome/image-label")))
                throw std::invalid_argument("SpatialData raster label metadata differs from its store element family");
            const auto& target=document->metadata();
            bound["image_raster"]={{"group",std::move(group_metadata)},{"level_zero",level_input->read(c)},
                {"group_sha256",raster_input->input.sha256()},{"level_zero_sha256",level_input->input.sha256()},
                {"target_width",target.width},{"target_height",target.height}};
        }
        provider_options=detail::normalize_reader_plugin_options(bound.dump());
    }
    const auto verified_source=project->source_verification(image);
    detail::FormatImportImageGuard image_files(document->server(),c,verified_source.get());
    const auto images=project->images();
    const auto frame=annotation_plugin_target_frame(*document,c);
    std::uint64_t applied_revision=0;
    const auto protect=[&]{
        workflow_checkpoint(c);project_file.verify();point_file.verify();primary.verify(false,c);points.verify(false,c);image_files.verify(c);
        detail::protect_spatial_path(primary.path(),project_file.version()->identity,output);
        detail::protect_spatial_path(points.path(),point_file.version()->identity,output);
        image_files.protect(output);
        if(metadata_input)metadata_input->protect(output,c);
        if(raster_input)raster_input->protect(output,c);
        if(level_input)level_input->protect(output,c);
        for(const auto* suffix:{"-journal","-wal","-shm"})detail::protect_spatial_path(primary.path()+suffix,"",output);
        detail::guard_project_inputs_output(*project,images,output,c);
        if(applied_revision && (document->revision()!=applied_revision || annotation_plugin_target_frame(*document,c).sha256()!=frame.sha256()))
            throw WorkflowInputChanged("Applied annotation document/frame changed before project save");
    };
    protect();
    auto preview=options.ome_tiff_stored_coordinates?preview_ome_tiff_annotations(*document,points.path(),options.interpretation,c):
        preview_annotation_plugin(*document,provider,points.path(),options.interpretation,provider_options,c);
    auto result=apply_annotation_plugin(*document,preview,c);
    applied_revision=document->revision();protect();
    project->save_new(output,512ull*1024*1024,1024ull*1024*1024,c,protect);
    return {std::move(output),std::move(result)};
}
} // namespace qpx
