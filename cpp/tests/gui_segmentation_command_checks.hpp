#pragma once

#include "../gui_workbench_actions.hpp"
#include "qupathxx/cells.hpp"
#include "qupathxx/stain_estimation.hpp"
#include "qupathxx/tissue.hpp"

namespace segmentation_command_checks {
using namespace qpx;

inline void run(const std::filesystem::path& directory) {
    struct SurfaceNames {
        bool previous=std::exchange(ui::i18n::observe_surface_names,true);
        ~SurfaceNames(){ui::i18n::observe_surface_names=previous;}
    } surface_names;
    std::filesystem::create_directories(directory);
    const auto path=directory/"segmentation-commands.qpxproj";
    Project seed;
    auto slide=std::make_shared<Document>(Image(128,96,std::vector<std::uint8_t>(128*96*3,80)));
    const auto target=slide->add_rectangle({8,8,44,60},"Target");
    const auto other_roi=slide->add_rectangle({72,12,34,40},"Other annotation");
    const auto image=seed.add_document(slide,"Target slide");
    auto other=std::make_shared<Document>(Image(128,96,std::vector<std::uint8_t>(128*96*3,200)));
    other->add_rectangle({8,8,44,60},"Same location on another slide");
    const auto other_image=seed.add_document(other,"Other slide");
    seed.set_active_image(image);seed.set_view(image,{{64,48},1.5,{}});
    seed.save_new(path.u8string());
    const auto saved_bytes=read(path);
    const ColorVector white{201,212,223};
    const StainTransform transform({{1,0,0},{0,1,0}},white);

    for(const auto* commands:ui::analysis_tasks) {
        const bool region=commands==&ui::region_commands;
        const bool tissue=commands==&ui::tissue_commands;
        const std::string family=region?"region":tissue?"tissue":"cells";
        auto project=Project::open(path.u8string());
        const auto doc=project->document(image);
        const auto latest=[&](std::uint64_t roi)->std::uint64_t {
            if(region) {const auto r=doc->latest_analysis(roi);return r?r->id:0;}
            if(tissue) {const auto r=doc->latest_tissue(roi);return r?r->id:0;}
            const auto r=doc->latest_cells(roi);return r?r->id:0;
        };
        GuiOptions options;options.width=1440;options.height=960;options.docked_workspace=true;
        options.settle_tiles=true;options.autosave_interval_seconds=0;
        options.analysis_white.assign(white.begin(),white.end());
        options.layout_path=(directory/(family+".ini")).u8string();
        write(std::filesystem::u8path(options.layout_path),"; qupathxx workspace layout v1\n; qupathxx language=en\n"
            "; qupathxx sidebar=project\n; qupathxx workflow=measurements\n");
        auto select=workbench_action_checks::key(3,GuiInputKind::LeftDown);
        select.target=GuiInputTarget::Image;select.x=30;select.y=40;
        options.inputs.push_back(select);
        select.frame=4;select.kind=GuiInputKind::LeftUp;options.inputs.push_back(select);

        workbench_action_checks::TraceScope observed;
        observed.commands.observe_task_jobs=true;
        const int job_index=region?0:tissue?1:2;
        std::uint64_t kept=0,first_generation=0;
        bool kept_background_preview=false,switched_before_recheck=false;
        ImVec2 pointer{};
        int frame=0;
        const auto run_id=ui::action_id(commands->run);
        const std::string keep_query=std::string(commands->title)+" Keep result";
        const std::string recheck_query=std::string(commands->title)+" Recheck result";
        observed.workflow.before_frame=[&](int f) {
            frame=f;
            auto& io=ImGui::GetIO();
            if(f==0)io.ConfigInputTrickleEventQueue=false;
            const auto menu_click=[&](int start,std::string_view item) {
                if(f==start) {
                    const auto hit=std::find_if(observed.layout.items.rbegin(),observed.layout.items.rend(),[&](const auto& row) {
                        return row.surface=="header menus" && (row.caption==item || row.command==item);
                    });
                    check(hit!=observed.layout.items.rend(),"Missing segmentation menu control "+std::string(item));
                    pointer=hit->rect.GetCenter();
                }
                if(f>=start && f<=start+2)io.AddMousePosEvent(pointer.x,pointer.y);
                if(f==start+1 || f==start+2)io.AddMouseButtonEvent(0,f==start+1);
            };
            const auto palette=[&](int start,const char* query) {
                if(f==start || f==start+1)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,f==start);
                if(f==start+4)io.AddInputCharactersUTF8(query);
                if(f==start+8 || f==start+9)io.AddKeyEvent(ImGuiKey_Enter,f==start+8);
            };
            if(tissue){menu_click(6,"Analyze");menu_click(11,"Tissue");menu_click(16,run_id);}
            else palette(8,region?"Run analysis":"Detect cells");
            palette(24,"workflow.measurements");
            palette(37,keep_query.c_str());
            palette(50,"workflow.measurements");
            palette(63,recheck_query.c_str());
            // Try the normal Keep shortcut again after the recheck.
            if(f==79 || f==80)workbench_action_checks::physical(ui::command(commands->keep).chord,f==79);
        };
        observed.commands.after_frame=[&](const auto&,const auto&) {
            const auto& job=observed.commands.task_jobs[job_index];
            if(frame>=33 && frame<37 && observed.commands.task==static_cast<int>(ui::WorkflowTask::Measurements) &&
                    job.state=="ready" && !job.busy && !latest(target)) {
                kept_background_preview=true;first_generation=job.generation;
            }
            if(frame>=46 && frame<50 && !kept)kept=latest(target);
            if(frame>=60 && frame<63 && kept && observed.commands.task==static_cast<int>(ui::WorkflowTask::Measurements))
                switched_before_recheck=true;
        };
        const auto report=run_project_gui(project,90,"",options);
        check(report.replay_complete && kept_background_preview && switched_before_recheck && kept &&
            observed.commands.task_jobs[job_index].generation==first_generation+1 &&
            observed.commands.task_jobs[job_index].state=="ready",
            "Run, background Keep or archived Recheck did not use the selected task: "+family);
        check(latest(target)==kept && !latest(other_roi) && project->active_image()==image &&
            report.primary_selection==target && read(path)==saved_bytes,"Analysis changed its selection or project owner: "+family);
        const auto other_doc=project->document(other_image);
        check(!other_doc->analysis_record_count() && !other_doc->tissue_record_count() && !other_doc->cell_record_count(),
            "Analysis retained a result on another slide");
        if(region) {
            const auto actual=doc->analysis_record(kept).result;
            const auto expected=analyze(AnalysisRequest(*doc,target,transform,AnalysisKind::OpticalDensityMeans));
            check(doc->analysis_record_count()==1 && doc->analysis_status(kept)=="current" &&
                actual.input_sha256==expected.input_sha256 && actual.means==expected.means && actual.samples==expected.samples,
                "Region Recheck duplicated the record or changed the exact samples");
        } else if(tissue) {
            const auto actual=doc->tissue_record(kept)->result;
            const auto expected=detect_tissue(TissueRequest(*doc,target,transform));
            check(doc->tissue_record_count()==1 && doc->tissue_status(kept)=="current" &&
                actual->input_sha256()==expected->input_sha256() && actual->labels()==expected->labels(),
                "Tissue Recheck duplicated the record or changed the exact input or labels");
        } else {
            const auto actual=doc->cell_record(kept)->result;
            const auto expected=detect_cells(CellRequest(*doc,target,transform));
            check(doc->cell_record_count()==1 && doc->cell_status(kept)=="current" &&
                actual->nuclei()->input_sha256()==expected->nuclei()->input_sha256() &&
                actual->nuclei()->labels()==expected->nuclei()->labels() && actual->cells()->labels()==expected->cells()->labels(),
                "Cells Recheck duplicated the record or changed the exact input or labels");
        }
        std::cout<<family<<" run, background Keep and Recheck preserved the native record and exact result\n";
    }
}

inline void publication_and_stains(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    const StainTransform transform({{1,0,0},{0,1,0}});
    const StainTransform stains({{.65,.70,.29},{.07,.99,.11}});

    for(const std::string route:{"stains","tissue-contours","preview-cells","kept-cells"}) {
        const bool stain=route=="stains",tissue=route=="tissue-contours",saved=route=="kept-cells";
        if(!stain && !has_geos())continue;
        const auto path=directory/(route+".qpxproj");
        std::vector<std::uint8_t> rgb(128*96*3,255);
        for(int y=0;y<96;++y)for(int x=0;x<128;++x) {
            const bool dark=(x-25)*(x-25)+(y-32)*(y-32)<=100 || (x-39)*(x-39)+(y-32)*(y-32)<=100;
            for(int c=0;c<3;++c) {
                if(stain) {
                    const double a=x%8==0?0.:.1+.6*x/127,b=x%8==1?0.:.1+.7*y/95;
                    rgb[(y*128+x)*3+c]=std::uint8_t(std::round(255*std::pow(10.,-a*stains.stains()[0][c]-b*stains.stains()[1][c])));
                } else if(dark)rgb[(y*128+x)*3+c]=0;
            }
        }
        Project seed;
        auto slide=std::make_shared<Document>(Image(128,96,std::move(rgb)));
        const auto target=slide->add_rectangle({8,8,44,60},"Target");
        const auto competing=slide->add_rectangle({72,12,34,40},"Other annotation");
        const auto image=seed.add_document(slide,"Selected image");
        seed.set_view(image,{{64,48},1.5,{}});
        seed.save_new(path.u8string());
        const auto saved_bytes=read(path);

        auto project=Project::open(path.u8string());
        auto doc=project->document(image);
        std::uint64_t archived=0;
        if(saved) {
            const CellRequest request(*doc,target,transform);
            archived=doc->keep_cells(request,detect_cells(request));
        }
        GuiOptions options;options.width=1440;options.height=960;options.docked_workspace=true;
        options.settle_tiles=true;options.autosave_interval_seconds=0;
        options.layout_path=(directory/(route+".ini")).u8string();
        write(std::filesystem::u8path(options.layout_path),"; qupathxx workspace layout v1\n; qupathxx language=en\n"
            "; qupathxx sidebar=workflow\n; qupathxx workflow=measurements\n");
        auto select=workbench_action_checks::key(3,GuiInputKind::LeftDown);
        select.target=GuiInputTarget::Image;select.x=30;select.y=40;
        options.inputs.push_back(select);
        select.frame=4;select.kind=GuiInputKind::LeftUp;options.inputs.push_back(select);

        struct Pick {const char* query;std::uint64_t ready_generation=0;};
        const std::vector<Pick> picks=stain?std::vector<Pick>{{"Estimate stains"},{"workflow.measurements"},{"Use estimate",1}}:
            tissue?std::vector<Pick>{{"Detect tissue"},{"workflow.measurements"},{"Trace contours",1},
                {"workflow.measurements"},{"Add annotations",2}}:
            saved?std::vector<Pick>{{"Add kept cells"}}:
                std::vector<Pick>{{"Detect cells"},{"workflow.measurements"},{"Cells Add cells",1}};
        workbench_action_checks::TraceScope observed;
        observed.commands.observe_task_jobs=true;
        const int job_index=stain?3:tissue?1:2;
        std::size_t step=0;
        int start=-1,available_at=8;
        observed.workflow.before_frame=[&](int frame) {
            auto& io=ImGui::GetIO();
            if(frame==0)io.ConfigInputTrickleEventQueue=false;
            if(step==picks.size() || frame<available_at)return;
            const auto& pick=picks[step];
            if(start<0) {
                const auto& job=observed.commands.task_jobs[job_index];
                if(pick.ready_generation && (job.generation!=pick.ready_generation || job.busy || job.state!="ready"))return;
                if(std::string_view(pick.query)!="workflow.measurements")
                    check(observed.commands.task==int(ui::WorkflowTask::Measurements),"Palette action should start outside its task");
                start=frame;
            }
            const int phase=frame-start;
            if(phase==0 || phase==1)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,phase==0);
            if(phase==4)io.AddInputCharactersUTF8(pick.query);
            if(phase==8 || phase==9)io.AddKeyEvent(ImGuiKey_Enter,phase==8);
            if(phase==9) {++step;start=-1;available_at=frame+3;}
        };
        const auto report=run_project_gui(project,135,"",options);
        const auto task=stain?ui::WorkflowTask::Region:tissue?ui::WorkflowTask::Tissue:ui::WorkflowTask::Cells;
        check(report.replay_complete && step==picks.size() && observed.commands.task==int(task) &&
            report.primary_selection==target && read(path)==saved_bytes,
            "Palette action did not preserve its selection and source: "+route);
        if(stain) {
            const auto expected=estimate_stains(StainEstimateRequest(*doc,target));
            check(report.stain_estimate_applied && report.stain_estimate_result &&
                report.stain_estimate_result->input_sha256==expected.input_sha256 &&
                report.stain_estimate_result->model_sha256==expected.model_sha256,
                "Applying the palette estimate did not use the exact selected ROI");
        } else {
            const auto record=doc->latest_cells(target);
            std::size_t published=0;
            if(tissue) {
                const auto expected=trace_tissue(*detect_tissue(TissueRequest(*doc,target,transform)));
                published=expected->components().size();
                check(published && report.tissue_annotations_added==published,"Contour publication lost native components");
                for(const auto& component:expected->components())
                    check(std::any_of(doc->objects().begin(),doc->objects().end(),[&](const auto& item) {
                        return item.first!=target && item.first!=competing && item.second.geometry.equals(component.geometry);
                    }),"Published contour geometry differs from the native contour");
            } else {
                check(record && doc->cell_record_count()==1 && !doc->latest_cells(competing) &&
                    (!saved || record->id==archived),"Cells publication used the wrong kept run");
                published=record->result->features().size();
                for(const auto& [id,object]:doc->objects())if(id!=target && id!=competing)
                    check(object.parent_id==target && object.cell_feature_link && object.cell_feature_link->record_id==record->id,
                        "Published cell lost its native parent or run provenance");
            }
            check(published && doc->object_count()==published+2 && doc->can_undo(),"Publication did not create one undoable group");
            doc->undo();
            check(doc->object_count()==2 && doc->objects().count(target) && doc->objects().count(competing) &&
                (tissue || doc->latest_cells(target)->id==record->id),"Undo changed the original annotations or kept run");
        }
        std::cout<<route<<" palette action from Measurements preserved native identity and result\n";
    }
}
}
