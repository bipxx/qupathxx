#pragma once

#include "gui_analysis_inputs.hpp"
#include "gui_analysis_origin.hpp"
#include "gui_notifications.hpp"
#include "gui_workbench_actions.hpp"
#include "qupathxx/analysis.hpp"
#include "qupathxx/cells.hpp"
#include "qupathxx/stain_estimation.hpp"
#include "qupathxx/tissue.hpp"
#include <type_traits>

namespace qpx::detail {

struct AnalysisRunRecords {
    std::uint64_t kept_generation=0,kept_id=0;
    std::uint64_t verifying=0,recheck_generation=0,recheck_id=0;
    std::optional<AnalysisJobOrigin> origin;
    bool preview_in_results=false;

    bool rechecked(std::uint64_t generation) const {return recheck_id && recheck_generation==generation;}
    bool retained(std::uint64_t generation) const {return kept_generation==generation || rechecked(generation);}
};

inline rmlui_visual::ActionStatus analysis_action_status(ui::Availability availability) {
    return {true,availability.enabled,false,availability.reason?availability.reason:""};
}

// One drawing-frame adapter. The native job owns its request and validates
// the document and ROI on completion, Keep and Recheck.
template<class Job,class Request>
struct AnalysisTaskActions {
    const ui::AnalysisTaskCommands& commands;
    Job& job;
    Document& document;
    const ObjectSelection& selection;
    const std::function<Request(std::uint64_t)>& make_request;
    ui::Notifications& notifications;
    AnalysisRunRecords& records;

    using Id=ui::CommandId;
    static constexpr bool region=std::is_same_v<Job,AnalysisJob>,tissue=std::is_same_v<Job,TissueJob>;

    auto latest(std::uint64_t target) const {
        if constexpr(region)return document.latest_analysis(target);
        else if constexpr(tissue)return document.latest_tissue(target);
        else return document.latest_cells(target);
    }
    std::string record_status(std::uint64_t record) const {
        if constexpr(region)return document.analysis_status(record);
        else if constexpr(tissue)return document.tissue_status(record);
        else return document.cell_status(record);
    }
    std::uint64_t keep(std::uint64_t target) {
        if constexpr(region || tissue)return job.keep_result(document,target);
        else return job.keep_record(document,target);
    }
    rmlui_visual::ActionStatus status(Id id,bool has_image,bool blocked) const {
        if(id==commands.stop) {
            if(!job.busy())return {false,false,false,{}};
            return analysis_action_status(blocked?ui::WorkflowBlocked():ui::Availability{});
        }
        return analysis_action_status(availability(id,has_image,blocked));
    }

    ui::Availability availability(Id id,bool has_image,bool blocked) const {
        if(blocked)return ui::WorkflowBlocked();
        if(!has_image)return {false,region?"Add or select an image to use this task.":"Open an image first."};
        const auto target=selection.primary();
        if(!target)return {false,"Select an annotation to use this task."};
        if(job.busy() || records.verifying)return {false,"Wait for the current work to finish."};
        if(id==commands.run)return {};
        if(id==commands.keep) {
            const auto run=job.poll(document,target);
            if(run.state!="ready" || !job.result())return {false,"Run a preview first."};
            if(records.retained(run.generation))return {false,"Run again for a new result."};
            return {};
        }
        const auto record=latest(target);
        if(!record)return {false,"Select a kept result first."};
        const auto state=record_status(record->id);
        if(state=="object_changed")return {false,"Restore the annotation before rechecking."};
        if(state=="source_closed")return {false,"The kept result's image source is unavailable."};
        return {};
    }

    bool invoke(Id id,AnalysisOriginContext context={}) {
        if(id==commands.stop){job.cancel();return true;}
        const auto target=selection.primary();
        const auto* source=ui::workflow_task_labels[static_cast<std::size_t>(commands.task)];
        try {
            if(id==commands.keep) {
                const auto generation=job.poll(document,target).generation;
                records.kept_id=keep(target);
                records.kept_generation=generation;
                if(records.origin)records.origin->kept=records.kept_id;
                notifications.resolve(source);
                return true;
            }
            auto origin=analysis_job_origin(commands.task,document,target,context);
            if(id==commands.recheck) {
                const auto record=latest(target);
                if(!record || !job.request(Request::replay(document,record->id)))return false;
                records.verifying=record->id;
                origin.kept=record->id;
            } else if(!job.request(make_request(target)))return false;
            records.origin=std::move(origin);
            notifications.post({ui::Severity::Info,source,"The operation started.",{},true});
            return true;
        } catch(const std::exception& e) {
            notifications.post(ui::exception_notice(source,e,{}));
            return false;
        }
    }
};

struct StainEstimateActions {
    StainEstimateJob& job;
    Document& document;
    const ObjectSelection& selection;
    const StainEstimateParameters& parameters;
    AnalysisInputs& inputs;
    AnalysisInputFeedback& feedback;
    ui::Notifications& notifications;
    bool& applied;
    std::string& error;

    using Id=ui::CommandId;
    static constexpr auto stop=Id::Action_Cancel_estimate_Ctrl_F3;

    ui::Availability availability(Id id,bool has_image,bool blocked) const {
        if(blocked)return ui::WorkflowBlocked();
        if(id==stop)return {};
        if(!has_image)return {false,"Add or select an image to use this task."};
        const auto target=selection.primary();
        if(!target)return {false,"Select an annotation to use this task."};
        if(job.busy())return {false,"Wait for the current work to finish."};
        if(id==Id::Action_Use_estimated_stains_Shift_F3 && job.poll(document,target).state!="ready")
            return {false,"Run a preview first."};
        return {};
    }

    rmlui_visual::ActionStatus status(Id id,bool has_image,bool blocked) const {
        if(id==stop && !job.busy())return {false,false,false,{}};
        return analysis_action_status(availability(id,has_image,blocked));
    }

    void invoke(Id id) {
        if(id==stop) {job.cancel();applied=false;return;}
        if(id==Id::Action_Use_estimated_stains_Shift_F3) {
            if(const auto estimate=job.result()) {
                feedback.next_editor=AnalysisInputFeedback::Editor::Region;
                inputs.use_stains(estimate->stains,estimate->white);
                applied=true;
            }
            return;
        }
        try {
            if(job.request(StainEstimateRequest(document,selection.primary(),parameters,
                    {inputs.white[0],inputs.white[1],inputs.white[2]},inputs.nucleus))) {
                applied=false;
                error.clear();
            }
        } catch(const std::exception& e) {
            error=e.what();
            if(!error.empty())notifications.post(ui::exception_notice("Stain estimation",e,{}));
        }
    }
};

struct AnalysisPublicationActions {
    Document& document;
    const ObjectSelection& selection;
    TissueJob& tissue;
    CellJob& cells;
    const AnalysisRunRecords& tissue_records;
    AnalysisRunRecords& cell_records;
    ui::Notifications& notifications;
    std::size_t& annotations_added;
    std::size_t& cells_added;

    using Id=ui::CommandId;

    ui::Availability availability(Id id,bool has_image,bool blocked) const {
        if(blocked)return ui::WorkflowBlocked();
        if(!has_image)return {false,"Add or select an image to use this task."};
        const auto target=selection.primary();
        if(!target)return {false,"Select an annotation to use this task."};
        if(id==Id::Action_Add_kept_cells) {
            const auto saved=document.latest_cells(target);
            if(!saved)return {false,"Select a kept result first."};
            if(!has_geos())return {false,"Use a build with this feature enabled."};
            if(document.cell_status(saved->id)!="current")return {false,"Recheck the kept result first."};
        } else if(ui::publication_task(id)==ui::WorkflowTask::Tissue) {
            if(tissue.busy() || tissue_records.verifying)return {false,"Wait for the current work to finish."};
            if(id==Id::Action_Trace_contours_Ctrl_J && !has_geos())return {false,"Use a build with this feature enabled."};
            if(tissue.poll(document,target).state!="ready" || !tissue.result())return {false,"Run a preview first."};
            if(id==Id::Action_Add_annotations_Ctrl_Shift_J) {
                const auto contours=tissue.contours();
                if(!contours)return {false,"Trace contours"};
                if(contours->components().empty() || tissue.contours_published())return {false,"Run again for a new result."};
            }
        } else {
            if(cells.busy() || cell_records.verifying)return {false,"Wait for the current work to finish."};
            if(!has_geos())return {false,"Use a build with this feature enabled."};
            if(cells.poll(document,target).state!="ready" || !cells.result() || cells.result()->features().empty())
                return {false,"Run a preview first."};
            if(cells.published())return {false,"Run again for a new result."};
        }
        return {};
    }

    void invoke(Id id) {
        const auto target=selection.primary();
        const auto* source=ui::workflow_task_labels[static_cast<std::size_t>(ui::publication_task(id))];
        try {
            switch(id) {
            case Id::Action_Trace_contours_Ctrl_J:
                if(tissue.request_contours()) {
                    annotations_added=0;
                    notifications.post({ui::Severity::Info,source,"The operation started.",{},true});
                }
                return;
            case Id::Action_Add_annotations_Ctrl_Shift_J:annotations_added=tissue.keep_contours(document,target).size();break;
            case Id::Action_Add_cells_Ctrl_Shift_G: {
                const auto ids=cells.keep_result(document,target);
                cells_added=ids.size();
                if(cell_records.origin && !ids.empty()) {
                    const auto& link=document.annotation(ids.front()).cell_feature_link;
                    if(link)cell_records.origin->kept=link->record_id;
                }
                break;
            }
            case Id::Action_Add_kept_cells:
                if(const auto saved=document.latest_cells(target))document.publish_cell_record(saved->id);
                break;
            default:return;
            }
            notifications.resolve(source);
        } catch(const std::exception& e) {
            notifications.post(ui::exception_notice(source,e,{}));
        }
    }
};

}
