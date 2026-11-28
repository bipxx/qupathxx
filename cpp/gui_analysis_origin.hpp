#pragma once

#include "gui_tool_scope.hpp"
#include "gui_workflow.hpp"
#include "gui_workflow_ui.hpp"
#include "qupathxx/analysis.hpp"
#include "qupathxx/cells.hpp"
#include "qupathxx/tissue.hpp"

#include <optional>
#include <string_view>

namespace qpx::detail {

struct AnalysisOriginContext {
    std::uint64_t workspace=0,image=0;
    std::string_view image_name;
};

// Session link. The native job still owns its input snapshot and determines
// whether the preview or kept record is current.
struct AnalysisJobOrigin {
    ui::WorkflowTask task;
    std::uint64_t workspace,image,annotation;
    std::weak_ptr<const char> document;
    std::string image_name,annotation_name;
    std::uint64_t kept=0;

    bool matches(const Document& candidate,std::uint64_t epoch) const {
        const auto owner=document.lock();
        return workspace==epoch && owner && owner==tool_document_identity(candidate).lock();
    }
};

inline AnalysisJobOrigin analysis_job_origin(ui::WorkflowTask task,const Document& document,std::uint64_t annotation,
        AnalysisOriginContext context,std::uint64_t kept=0) {
    const auto object=document.objects().find(annotation);
    return {task,context.workspace,context.image,annotation,tool_document_identity(document),
        std::string(context.image_name),object!=document.objects().end()?object->second.name:std::string{},kept};
}

struct AnalysisJobNavigation {
    AnalysisJobOrigin origin;
    bool show_kept=false;
};

inline bool analysis_origin_selectable(const Document& document,const AnalysisJobOrigin& origin) {
    try {return document.object_visible(origin.annotation);}
    catch(const std::out_of_range&) {return false;}
}

inline std::optional<std::string> analysis_kept_status(const Document& document,ui::WorkflowTask task,std::uint64_t kept) {
    if(!kept)return {};
    try {
        switch(task) {
        case ui::WorkflowTask::Region:return document.analysis_status(kept);
        case ui::WorkflowTask::Tissue:return document.tissue_status(kept);
        case ui::WorkflowTask::Cells:return document.cell_status(kept);
        default:return {};
        }
    } catch(const std::out_of_range&) {return {};}
}

inline std::optional<std::string> analysis_kept_status(const Document& document,const AnalysisJobOrigin& origin) {
    return analysis_kept_status(document,origin.task,origin.kept);
}

inline const char* analysis_navigation_error(const Document* owner,const AnalysisJobOrigin& origin,bool kept) {
    if(!owner)return "The original image is unavailable.";
    if(kept)return analysis_kept_status(*owner,origin)?nullptr:"This kept result is unavailable.";
    if(owner->server()->closed())return "The original image is unavailable.";
    return analysis_origin_selectable(*owner,origin)?nullptr:"The original annotation is missing or hidden on this image plane.";
}

inline void draw_analysis_origin(const AnalysisJobOrigin& origin) {
    const auto* image=origin.image_name.empty()?ui::i18n::text("Image"):origin.image_name.c_str();
    const auto* annotation=origin.annotation_name.empty()?ui::i18n::text("Annotation"):origin.annotation_name.c_str();
    if(origin.image)ui::DataTextWrapped("%s (#%llu)  /  %s (#%llu)",image,static_cast<unsigned long long>(origin.image),
        annotation,static_cast<unsigned long long>(origin.annotation));
    else ui::DataTextWrapped("%s  /  %s (#%llu)",image,annotation,static_cast<unsigned long long>(origin.annotation));
    if(origin.kept)ui::Text("Result ID: %llu",static_cast<unsigned long long>(origin.kept));
}

inline void draw_linked_analysis_result(const Document& document,const AnalysisJobOrigin& origin) {
    switch(origin.task) {
    case ui::WorkflowTask::Region: {
        const auto record=document.analysis_record(origin.kept);
        ui::WorkflowMeans("linked","Kept result",record.result.kind,record.result.means,record.id,record.result.nucleus,false);
        ui::Text("Samples: %llu",static_cast<unsigned long long>(record.result.samples));
        break;
    }
    case ui::WorkflowTask::Tissue:
        ui::Text("Kept components: %zu",document.tissue_record(origin.kept)->result->components().size());break;
    case ui::WorkflowTask::Cells:
        ui::Text("Kept cells: %zu",document.cell_record(origin.kept)->result->features().size());break;
    default:break;
    }
}

}
