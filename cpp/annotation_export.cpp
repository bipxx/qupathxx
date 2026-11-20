// SPDX-License-Identifier: AGPL-3.0-only
#include "qupathxx/annotation_export.hpp"
#include "qupathxx/object_properties.hpp"
#include "qupathxx/project.hpp"
#include "export_output.hpp"
#include "format_plugin_loader.hpp"
#include "project_export_guard.hpp"
#include "workflow_input.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <set>
#include <thread>

namespace qpx {
namespace {
constexpr std::size_t max_rows = 100000, max_points = 1000000;
constexpr std::size_t max_output = 64u * 1024 * 1024;

struct Projection {
    std::vector<std::vector<double>> coordinates;
    std::vector<qpx_annotation_writer_shape_v1> rows;
    std::size_t points = 0, hierarchy = 0, classes = 0, facts = 0, kinds = 0;

    void add(const Document& doc,const Annotation& object) {
        if (rows.size() == max_rows)
            throw std::length_error("Annotation writer selection exceeds its object limit");
        doc.validate_object_plane(object.plane);
        if (object.name.size() > 4096)
            throw std::length_error("Annotation writer name exceeds 4096 bytes");
        const auto bounds = object.bounds();
        if (!std::isfinite(bounds.x+bounds.width) || !std::isfinite(bounds.y+bounds.height) ||
            bounds.width < 0 || bounds.height < 0 || bounds.x < 0 || bounds.y < 0 ||
            bounds.x + bounds.width > doc.metadata().width ||
            bounds.y + bounds.height > doc.metadata().height)
            throw std::invalid_argument("Annotation writer geometry lies outside the image");
        if (object.geometry.payload_bytes() > max_points * sizeof(Point))
            throw std::length_error("Annotation writer geometry exceeds its point limit");
        std::uint32_t kind;
        std::vector<double> xy;
        switch (object.geometry.kind()) {
            case RoiKind::Rectangle:
                kind = QPX_WRITER_RECTANGLE;
                xy = {bounds.x,bounds.y,bounds.width,bounds.height};
                break;
            case RoiKind::Ellipse: {
                kind = QPX_WRITER_ELLIPSE;
                const auto rx=bounds.width/2, ry=bounds.height/2;
                const auto cx=bounds.x+rx, cy=bounds.y+ry;
                if (cx-rx != bounds.x || cy-ry != bounds.y ||
                    2*rx != bounds.width || 2*ry != bounds.height)
                    throw std::invalid_argument("Annotation writer cannot represent the ellipse exactly");
                xy = {cx,cy,rx,ry};
                break;
            }
            case RoiKind::Polygon: {
                auto parts=object.geometry.polygon_parts();
                if (parts.size()!=1 || !parts.front().holes.empty())
                    throw std::invalid_argument("Annotation writer requires a polygon without holes");
                kind=QPX_WRITER_POLYGON;
                auto& shell=parts.front().shell;
                if (shell.size()>1 && shell.front().x==shell.back().x && shell.front().y==shell.back().y)
                    shell.pop_back();
                xy=copy_points(shell);
                break;
            }
            case RoiKind::Points:
            case RoiKind::Polyline: {
                const auto paths=object.geometry.paths();
                if(paths.size()!=1 || paths.front().empty())
                    throw std::invalid_argument("Annotation writer requires one vector path");
                const auto& path=paths.front();
                if(object.geometry.kind()==RoiKind::Points) {
                    if(path.size()!=1)
                        throw std::invalid_argument("Annotation writer cannot represent a multipoint object");
                    kind=QPX_WRITER_POINT;
                } else {
                    kind=path.size()==2?QPX_WRITER_LINE:QPX_WRITER_POLYLINE;
                }
                xy=copy_points(path);
                break;
            }
            default:
                throw std::invalid_argument("Annotation writer cannot represent a multipart polygon");
        }
        if (xy.size()/2 > max_points-points)
            throw std::length_error("Annotation writer selection exceeds its point limit");
        points+=xy.size()/2;
        hierarchy+=object.parent_id!=0;
        classes+=!object.class_name.empty();
        kinds+=object.kind!=ObjectKind::Annotation;
        facts+=bool(object.nucleus || object.tma_core || object.cell_feature_link ||
            (object.properties && (!object.properties->metadata().empty() ||
                !object.properties->measurements().empty() || object.class_probability())));
        const auto rgb=object.color_rgb();
        const std::uint32_t flags=(rgb?QPX_ANNOTATION_OBJECT_COLOR_RGB:0) |
            (object.locked()?QPX_ANNOTATION_OBJECT_LOCKED:0);
        coordinates.push_back(std::move(xy));
        const auto& coords=coordinates.back();
        rows.push_back({sizeof(qpx_annotation_writer_shape_v1),kind,flags,rgb.value_or(0),
            object.id,object.plane.c,static_cast<std::int32_t>(object.plane.z),static_cast<std::int32_t>(object.plane.t),
            0,{object.name.data(),object.name.size()},coords.data(),coords.size()/2});
    }

    static std::vector<double> copy_points(const Ring& ring) {
        if(ring.size()>max_points)
            throw std::length_error("Annotation writer path exceeds its point limit");
        std::vector<double> result;
        result.reserve(2*ring.size());
        for(const auto& point:ring) {result.push_back(point.x);result.push_back(point.y);}
        return result;
    }

    std::vector<InterchangeIssue> issues() const {
        std::vector<InterchangeIssue> result;
        if(hierarchy) result.push_back({"hierarchy_flattened","The writer omits native parent relationships",hierarchy});
        if(classes) result.push_back({"classes_omitted","The writer omits native classes",classes});
        if(kinds) result.push_back({"object_kinds_omitted","The writer represents objects as shapes",kinds});
        if(facts) result.push_back({"object_facts_omitted","The writer omits native metadata, measurements and compartments",facts});
        return result;
    }
};

struct OutputSink {
    detail::AtomicExportFile& file;
    const std::thread::id thread=std::this_thread::get_id();
    std::atomic<bool> wrong_thread{false};
    std::exception_ptr error;
    static qpx_reader_status_v1 QPX_FORMAT_CALL write(void* context,const char* bytes,std::uint64_t count) noexcept {
        auto& sink=*static_cast<OutputSink*>(context);
        if (std::this_thread::get_id()!=sink.thread) {
            sink.wrong_thread.store(true);
            return QPX_READER_INVALID_REQUEST;
        }
        if (sink.error) return QPX_READER_IO_ERROR;
        try {
            if (!bytes || !count || count>max_output)
                throw std::invalid_argument("Annotation writer supplied an invalid byte range");
            sink.file.write(bytes,static_cast<std::size_t>(count));
            return QPX_READER_OK;
        } catch(...) {
            sink.error=std::current_exception();
            return QPX_READER_IO_ERROR;
        }
    }
};

std::int32_t QPX_FORMAT_CALL cancel_writer(void* context) {
    return static_cast<const std::atomic<bool>*>(context)->load(std::memory_order_relaxed);
}
}

AnnotationPluginExportReport save_project_annotations_with_plugin(
    const std::string& project_path,std::uint64_t image,const std::string& provider_id,
    const std::string& destination,const std::vector<std::uint64_t>& ids,
    bool allow_losses,const std::atomic<bool>* cancelled) {
    using namespace detail;
    const auto& catalog=format_plugin_catalog();
    const auto provider=std::find_if(catalog.providers.begin(),catalog.providers.end(),[&](const auto& entry) {
        return entry->info.provider_id==provider_id && entry->info.domain==FormatPluginDomain::AnnotationWriter;
    });
    if(provider==catalog.providers.end())
        throw std::invalid_argument("Annotation writer is unavailable: "+provider_id);
    const auto& plugin=**provider;
    const auto output=export_path(destination);
    const WorkflowInput input(project_path,1024ull*1024*1024,true,cancelled);
    const auto project=Project::open_without_journal_recovery(input.path());
    const auto document=project->document(image);
    const auto images=project->images();
    const auto protect=[&] {
        input.verify(false,cancelled);
        for(const auto* suffix:{"","-journal","-wal","-shm"})
            guard_file_output(input.path()+suffix,"",output);
        guard_project_export_output(*project,images,output,cancelled);
    };
    protect();
    require_new_export(output);

    Projection projection;
    const auto append=[&](const auto& object) {
        workflow_checkpoint(cancelled);
        projection.add(*document,object);
    };
    if(ids.empty()) {
        for(const auto& entry:document->objects()) append(entry.second);
    } else {
        std::set<std::uint64_t> selected;
        for(const auto id:ids) {
            if(!selected.insert(id).second) throw std::invalid_argument("Duplicate annotation writer object ID");
            const auto found=document->objects().find(id);
            if(found==document->objects().end()) throw std::out_of_range("Annotation writer object does not exist");
            append(found->second);
        }
    }
    if(projection.rows.empty()) throw std::invalid_argument("Select objects before exporting annotations");
    auto issues=projection.issues();
    if(!issues.empty() && !allow_losses)
        throw std::invalid_argument("Annotation export would lose native object facts ("
            +issues.front().code+"); enable allow_losses to proceed");

    AtomicExportFile file(output,max_output,cancelled);
    OutputSink sink{file};
    qpx_reader_cancel_v1 cancel{cancelled?cancel_writer:nullptr,const_cast<std::atomic<bool>*>(cancelled)};
    const qpx_annotation_writer_request_v1 request{sizeof(request),0,projection.rows.data(),
        projection.rows.size(),max_output,cancel,OutputSink::write,&sink};
    const auto& metadata=document->metadata();
    const auto canvas_abi=plugin.info.abi==QPX_ANNOTATION_WRITER_ABI_V2;
    if(canvas_abi && (metadata.width<=0 || metadata.height<=0))
        throw std::invalid_argument("Annotation export requires positive image dimensions");
    std::array<char,4096> message{};
    qpx_reader_text_v1 error{message.data(),message.size(),0};
    qpx_reader_status_v1 status;
    {
        std::lock_guard<std::mutex> lock(plugin.calls);
        workflow_checkpoint(cancelled);
        try {
            if(canvas_abi) {
                const qpx_annotation_writer_request_v2 frame{sizeof(frame),0,
                    std::uint64_t(metadata.width),std::uint64_t(metadata.height),request};
                status=plugin.annotation_canvas_writer.encode(&frame,&error);
            } else {
                status=plugin.annotation_writer.encode(&request,&error);
            }
        }
        catch(...) {throw std::runtime_error("Annotation writer threw across C ABI");}
    }
    workflow_checkpoint(cancelled);
    if(sink.error) std::rethrow_exception(sink.error);
    if(sink.wrong_thread.load() || error.data!=message.data() || error.capacity!=message.size() || error.size>message.size())
        throw std::runtime_error("Annotation writer violated the output ABI");
    if(status!=QPX_READER_OK)
        throw std::runtime_error("Annotation writer refused output: "+std::string(message.data(),std::size_t(error.size)));
    if(!file.bytes()) throw std::runtime_error("Annotation writer emitted an empty file");
    protect();
    AnnotationPluginExportReport report{output,plugin.info.implementation_sha256,
        projection.rows.size(),file.bytes(),std::move(issues)};
    commit_export_output(file,output,ExportWritePolicy::CreateNew);
    return report;
}
}
