#pragma once

#include "../gui_analysis_origin.hpp"
#include "qupathxx/measurement_tables.hpp"

namespace job_origin_checks {

inline void run(const std::filesystem::path& directory) {
    using Task=ui::WorkflowTask;
    using Kind=GuiInputKind;
    struct Case {const char* name;Task task;Kind run,keep;bool preview_only=false;};
    const Case cases[]={
        {"region",Task::Region,Kind::AnalyzeKey,Kind::KeepAnalysisKey},
        {"tissue",Task::Tissue,Kind::DetectTissueKey,Kind::KeepTissueKey},
        {"cells",Task::Cells,Kind::DetectCellsKey,Kind::KeepCellRunKey},
        {"stale-preview",Task::Region,Kind::AnalyzeKey,Kind::KeepAnalysisKey,true}
    };
    for(const auto& scenario:cases) {
        const auto path=directory/(std::string(scenario.name)+".qpxproj");
        const auto csv=directory/(std::string(scenario.name)+".csv");
        auto project=std::make_shared<Project>();
        std::vector<std::uint8_t> rgb(128*96*3,255);
        for(int y=0;y<96;++y)for(int x=0;x<128;++x) {
            if((x-25)*(x-25)+(y-32)*(y-32)<=100 || (x-39)*(x-39)+(y-32)*(y-32)<=100)
                std::fill_n(rgb.begin()+(y*128+x)*3,3,0);
        }
        const auto doc=std::make_shared<Document>(Image(128,96,std::move(rgb)));
        const auto target=doc->add_rectangle({8,8,44,60},"Same annotation");
        const auto competing=doc->add_rectangle({72,10,36,60},"Competing annotation");
        const auto image=project->add_document(doc,"Same image");
        const auto other=std::make_shared<Document>(Image(128,96,std::vector<std::uint8_t>(128*96*3,180)));
        check(other->add_rectangle({8,8,44,60},"Same annotation")==target,"Fixture needs overlapping annotation IDs");
        const auto other_image=project->add_document(other,"Same image");
        project->set_active_image(image);project->set_view(image,{{64,48},3,{}});
        project->save_new(path.u8string());
        const auto saved=read(path);

        auto click_on_image=[](int frame,Kind kind,double x) {
            auto event=key(frame,kind);event.target=GuiInputTarget::Image;event.x=x;event.y=38;return event;
        };
        auto o=options(directory,scenario.name,"workflow","measurements");
        o.width=1440;o.height=1000;o.settle_tiles=true;
        o.inputs={click_on_image(3,Kind::LeftDown,30),click_on_image(4,Kind::LeftUp,30),key(5,scenario.run)};
        o.cell_table_path=o.measurement_table_path=csv.u8string();
        o.measurement_table_kind=scenario.task==Task::Tissue?1:0;
        if(scenario.task==Task::Cells)o.cell_table_published_objects=true;
        const auto layout_path=std::filesystem::u8path(o.layout_path);
        write(layout_path,read(layout_path)+"; qupathxx panel-open=1\n; qupathxx panel-view=jobs\n; qupathxx panel-height=450\n");
        const int job_index=int(scenario.task)-int(Task::Region);
        const bool cells=scenario.task==Task::Cells;
        const auto table_kind=scenario.task==Task::Tissue?MeasurementTableKind::Tissue:MeasurementTableKind::Roi;
        const auto latest=[&]()->std::uint64_t {
            if(cells) {const auto row=doc->latest_cells(target);return row?row->id:0;}
            if(scenario.task==Task::Tissue) {const auto row=doc->latest_tissue(target);return row?row->id:0;}
            const auto row=doc->latest_analysis(target);return row?row->id:0;
        };
        const auto native_csv=[&](std::uint64_t id) {
            return cells?cell_measurements_csv(CellTableRequest(*doc,{id})):measurements_csv(MeasurementTableRequest(*doc,table_kind,{id}));
        };
        const auto insert_new_run=[&] {
            const StainTransform alternate({{1,0,0},{0,1,0}},ColorVector{210,220,230});
            if(cells) {const CellRequest req(*doc,target,alternate);doc->keep_cells(req,detect_cells(req));}
            else if(scenario.task==Task::Tissue) {const TissueRequest req(*doc,target,alternate);doc->keep_tissue(req,detect_tissue(req));}
            else {const AnalysisRequest req(*doc,target,alternate,AnalysisKind::OpticalDensityMeans);doc->keep_analysis(req,analyze(req));}
        };

        dispatch_checks::TraceScope observed;
        struct LayoutScope {
            ui::LayoutTrace trace;
            ui::LayoutTrace* previous=std::exchange(ui::layout_trace,&trace);
            bool names=std::exchange(ui::i18n::observe_surface_names,true);
            ~LayoutScope(){ui::layout_trace=previous;ui::i18n::observe_surface_names=names;}
        } layout;
        std::optional<ImVec2> click;
        bool mouse_down=false;
        observed.workflow.trace.before_frame=[&](int frame) {
            auto& io=ImGui::GetIO();
            if(!frame)io.ConfigInputTrickleEventQueue=false;
            if(!click)return;
            io.AddMousePosEvent(click->x,click->y);io.AddMouseButtonEvent(0,!mouse_down);
            mouse_down=!mouse_down;if(!mouse_down)click.reset();
        };
        const auto job_button=[&](std::string_view caption) {
            const auto hit=std::find_if(layout.trace.items.begin(),layout.trace.items.end(),[&](const auto& item) {
                return item.surface=="panel/Jobs" && item.caption==caption;
            });
            if(hit==layout.trace.items.end())return false;
            click=hit->rect.GetCenter();return true;
        };
        enum class Step {Preview,Keep,SelectOther,Release,Leave,OpenTask,Restored,OpenResult,Export,Done};
        auto step=Step::Preview;
        std::uint64_t kept=0;
        std::string expected;
        observed.trace.observe_task_jobs=true;
        observed.trace.replay_input=[&](const auto& emit) {
            if(click)return;
            const auto& job=observed.trace.task_jobs[job_index];
            switch(step) {
            case Step::Preview:
                if(job.state=="ready" && !job.busy) {
                    if(scenario.preview_only)step=Step::SelectOther;
                    else {emit(key(0,scenario.keep));step=Step::Keep;}
                }
                break;
            case Step::Keep:
                if((kept=latest())) {
                    insert_new_run();
                    check(latest()!=kept && native_csv(latest())!=native_csv(kept),"Fixture needs a distinct later kept run");
                    step=Step::SelectOther;
                }
                break;
            case Step::SelectOther:
                emit(click_on_image(0,Kind::LeftDown,87));step=Step::Release;break;
            case Step::Release:
                emit(click_on_image(0,Kind::LeftUp,87));step=Step::Leave;break;
            case Step::Leave:
                if(job.state=="stale") {emit(key(0,Kind::NextImageKey));step=Step::OpenTask;}
                break;
            case Step::OpenTask:
                if(project->active_image()==other_image && job_button("Open task"))step=Step::Restored;
                break;
            case Step::Restored:
                if(project->active_image()==image && observed.trace.task==int(scenario.task)) {
                    check(job.state=="stale","Reopening the origin made a stale preview current");
                    if(scenario.preview_only)step=Step::Done;
                    else {emit(key(0,Kind::NextImageKey));step=Step::OpenResult;}
                }
                break;
            case Step::OpenResult:
                if(project->active_image()==other_image && job_button("Open kept result"))step=Step::Export;
                break;
            case Step::Export:
                if(project->active_image()==image) {
                    if(const auto* button=simplification_checks::action(observed.workflow.trace,"Export linked kept result");button && button->enabled) {
                        if(scenario.task==Task::Region) {
                            const auto shown=observed.workflow.trace.results.find("linked");
                            check(shown!=observed.workflow.trace.results.end() && shown->second.record_id==kept,
                                "Results showed another run for the same annotation");
                        }
                        expected=native_csv(kept);
                        click=ImVec2{float(button->bounds.x+button->bounds.width/2),float(button->bounds.y+button->bounds.height/2)};
                        step=Step::Done;
                    }
                }
                break;
            case Step::Done:break;
            }
        };
        observed.trace.after_frame=[&](const auto&,const auto&) {
            if(step==Step::Done && !click && (scenario.preview_only || std::filesystem::is_regular_file(csv)))
                observed.trace.end_session=true;
        };
        const auto report=run_project_gui(project,175,"",o);
        check(step==Step::Done && project->active_image()==image && report.primary_selection==target &&
            report.image_switches==(scenario.preview_only?2:4) && read(path)==saved,
            std::string("Job links did not restore the exact image and annotation: ")+scenario.name);
        if(scenario.preview_only)check(!latest(),"A stale preview was kept implicitly");
        else check(read(csv)==expected,"Linked Results export did not contain the exact original run");
        check(!other->analysis_record_count() && !other->tissue_record_count() && !other->cell_record_count(),
            "The same-named image acquired a kept run");
        auto origin=detail::analysis_job_origin(scenario.task,*doc,target,{1,image,"Same image"});
        origin.kept=kept;
        check(origin.matches(*doc,1) && !origin.matches(*doc,2) && !origin.matches(*other,1),"Job origin survived an owner replacement");
        doc->remove_annotation(target);
        check(detail::analysis_navigation_error(doc.get(),origin,false) && doc->objects().count(competing),
            "Missing original annotation can still open a task");
        if(kept) {
            check(!detail::analysis_navigation_error(doc.get(),origin,true),"Archived result was lost when its annotation was removed");
            if(cells)doc->remove_cells(kept);
            else if(scenario.task==Task::Tissue)doc->remove_tissue(kept);
            else doc->remove_analysis(kept);
            check(detail::analysis_navigation_error(doc.get(),origin,true),"Removed run link now resolves to another result");
        }
        std::cout<<scenario.name<<" Jobs origin restored the original annotation; stale preview and exact kept export passed\n";
    }
}

}
