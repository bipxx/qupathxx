#pragma once

#include "../gui_workbench_actions.hpp"
#include "gui_layout_scene_driver.hpp"
#include "qupathxx/cell_tables.hpp"
#include "qupathxx/tissue.hpp"

namespace contextual_analysis_checks {
using namespace qpx;

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    ui::DesktopApplicationScope desktop(std::nullopt);
    for(const auto* commands:ui::analysis_tasks) {
        const bool region=commands==&ui::region_commands,tissue=commands==&ui::tissue_commands;
        const char* name=region?"region":tissue?"tissue":"cells";
        const auto folder=directory/name;
        std::filesystem::create_directories(folder);
        const auto path=folder/"selected.qpxproj",csv=folder/"result.csv",layout=folder/"layout.ini";
        const auto make_slide=[](std::uint8_t background,bool features) {
            std::vector<std::uint8_t> pixels(384*256*3,background);
            if(features)for(int y=76;y<156;++y)for(int x=90;x<290;++x) {
                const auto disk=[&](int cx){return (x-cx)*(x-cx)+(y-116)*(y-116)<100;};
                if(x<160 || disk(240) || disk(266))
                    std::fill_n(pixels.begin()+(y*384+x)*3,3,x<160?155:0);
            }
            auto doc=std::make_shared<Document>(Image(384,256,std::move(pixels)));
            doc->add_rectangle({90,76,70,80},"Same annotation");
            doc->add_rectangle({220,76,70,80},"Same annotation");
            return doc;
        };
        constexpr std::uint64_t competitor=1,target=2;
        auto project=std::make_shared<Project>();
        const auto wrong=make_slide(180,false),doc=make_slide(255,true);
        const auto first=project->add_document(wrong,"Same slide"),image=project->add_document(doc,"Same slide");
        project->set_active_image(first);
        project->set_image_details(image,std::nullopt,{"right-scan"});
        project->set_view(image,{{212,128},2.5,{}});
        const StainTransform transform({{1,0,0},{0,1,0}});
        const AnalysisRequest wrong_request(*wrong,target,transform);
        const auto wrong_kept=wrong->keep_analysis(wrong_request,analyze(wrong_request));
        project->save_new(path.u8string());
        const auto saved=read(path);
        auto options=collection_controls_checks::options(layout,"project");
        write(layout,read(layout)+"; qupathxx pane-hidden=workflow\n; qupathxx sidebar-collapsed=secondary\n"
            "; qupathxx panel-open=1\n; qupathxx panel-view=results\n; qupathxx panel-height=475\n");
        options.measurement_table_path=options.cell_table_path=csv.u8string();
        const auto expected_region=analyze(AnalysisRequest(*doc,target,transform));
        const auto record=[&](const Document& document,std::uint64_t id) {
            if(region) {const auto row=document.latest_analysis(id);return row?row->id:0;}
            if(tissue) {const auto row=document.latest_tissue(id);return row?row->id:0;}
            const auto row=document.latest_cells(id);return row?row->id:0;
        };
        const auto record_csv=[&](const Document& document,std::uint64_t id) {
            if(!region && !tissue)return cell_measurements_csv(CellTableRequest(document,{id}));
            const auto kind=region?MeasurementTableKind::Roi:MeasurementTableKind::Tissue;
            return measurements_csv(MeasurementTableRequest(document,kind,{id}));
        };
        const auto retained_row=rmlui_visual::collection_control_id(ui::annotation_tree_mount,
            std::to_string(target),ui::annotation_tree_mount);
        collection_controls_checks::Replay replay;
        auto& trace=replay.trace.commands;
        trace.observe_task_jobs=true;
        const auto keep_action=std::string(ui::action_id(commands->keep));
        const auto export_action=std::string(ui::action_id(ui::CommandId::Action_Export_linked_result));
        enum class Step {OpenAnnotations,Select,OpenMenu,Run,Keep,Export,Save,Done};
        auto step=Step::OpenAnnotations;
        const auto capture=folder/"kept.ppm";
        detail::AnalysisInputsTrace raster;
        struct RestoreRaster {
            detail::AnalysisInputsTrace* previous;
            ~RestoreRaster() {detail::analysis_inputs_trace=previous;}
        } restore{std::exchange(detail::analysis_inputs_trace,&raster)};
        raster.after_render=[&] {if(step==Step::Done)layout_scenes::capture(capture);};
        std::optional<ImVec2> click;
        int press=0,save_frame=0;
        std::uint64_t kept=0;
        std::string expected_csv;
        const auto started=std::chrono::steady_clock::now();
        replay.trace.workflow.before_frame=[&](int frame) {
            replay.begin(frame);
            check(std::chrono::steady_clock::now()-started<std::chrono::seconds(25),
                "Contextual analysis did not settle for "+std::string(name)+" at step "+
                std::to_string(static_cast<int>(step))+" with region "+trace.task_jobs[0].state+
                ", tissue "+trace.task_jobs[1].state+", cells "+trace.task_jobs[2].state);
            replay.key(6,ImGuiMod_Ctrl|ImGuiKey_P);
            replay.type(12,"right-scan");
            replay.key(18,ImGuiKey_Enter);
            if(save_frame)replay.key(save_frame,ImGuiMod_Ctrl|ImGuiKey_S);
            if(click) {
                auto& io=ImGui::GetIO();
                io.AddMousePosEvent(click->x,click->y);
                if(++press>1)io.AddMouseButtonEvent(0,press==2);
                if(press==3) {press=0;click.reset();}
            }
        };
        trace.after_frame=[&](const auto&,const auto&) {
            const auto* workflow=ImGui::FindWindowByName("Workflow###Measurements and jobs");
            check(!workflow || !workflow->Active || workflow->SkipItems ||
                (workflow->DockNode && !workflow->DockTabIsVisible),"A contextual action opened the Workflow sidebar");
            if(click || raster.active_image!=image)return;
            const auto click_item=[&](std::string_view surface,std::string_view control) {
                const auto* item=replay.find(surface,control);
                if(!item)return false;
                if(surface=="Selection analysis") {
                    const auto* menu=ImGui::FindWindowByName(item->window.c_str());
                    if(!menu || menu->Hidden || !menu->ClipRect.Contains(item->rect.GetCenter()))return false;
                }
                click=item->rect.GetCenter();
                return true;
            };
            const auto click_action=[&](const std::string& action) {
                const auto found=replay.trace.workflow.actions.find(action);
                if(found==replay.trace.workflow.actions.end() || !found->second.enabled)return false;
                const auto& r=found->second.bounds;
                click=ImVec2{float(r.x+r.width/2),float(r.y+r.height/2)};
                return true;
            };
            switch(step) {
            case Step::OpenAnnotations:
                if(click_item("panel/Results","Open annotations"))step=Step::Select;
                break;
            case Step::Select:
                if(click_item("pane/Annotations",retained_row))step=Step::OpenMenu;
                break;
            case Step::OpenMenu:
                if(click_item(tissue?"panel/Results":"pane/Annotations","Analyze selection"))step=Step::Run;
                break;
            case Step::Run:
                if(click_item("Selection analysis",ui::action_id(commands->run))) {
                    for(const auto* row:ui::analysis_tasks)
                        check(replay.find("Selection analysis",ui::action_id(row->run)),"Missing analysis choice");
                    check(read(path)==saved && !project->dirty(),"Opening a slide, selecting and browsing changed the project");
                    step=Step::Keep;
                }
                break;
            case Step::Keep:
                if(click_action(keep_action)) {
                    check(!record(*doc,target) && !record(*doc,competitor) && !project->dirty() && read(path)==saved,
                        "Running a preview produced a kept result or saved the project");
                    if(region) {
                        const auto& preview=replay.trace.workflow.results.at("selection-preview");
                        check(preview.means==expected_region.means && !preview.record_id,"Results showed the wrong live region values");
                    }
                    step=Step::Export;
                }
                break;
            case Step::Export:
                if(click_action(export_action)) {
                    kept=record(*doc,target);
                    check(kept && !record(*doc,competitor) && wrong->analysis_record_count()==1 &&
                        wrong->latest_analysis(target)->id==wrong_kept && read(path)==saved && project->dirty(),
                        "Keep targeted a different slide or annotation, or saved without a request");
                    expected_csv=record_csv(*doc,kept);
                    step=Step::Save;
                }
                break;
            case Step::Save:
                if(!save_frame && !expected_csv.empty() && std::filesystem::is_regular_file(csv)) {
                    std::ifstream opened(csv,std::ios::binary);
                    if(!opened)break;
                    const std::string actual{std::istreambuf_iterator<char>(opened),{}};
                    check(actual==expected_csv,"The exported CSV differs from the exact kept run");
                    check(read(path)==saved,"CSV export saved the project");
                    save_frame=replay.frame+1;
                }
                if(save_frame && !project->dirty() && read(path)!=saved) {
                    step=Step::Done;trace.end_session=true;
                }
                break;
            case Step::Done:break;
            }
        };
        const auto report=run_project_gui(project,100000,"",options);
        check(step==Step::Done && report.saves_completed==1 && report.active_image==image && report.primary_selection==target &&
            report.final_zoom==2.5 && report.final_center.x==212 && report.final_center.y==128,
            "Contextual analysis changed slide, selection or camera");
        const auto reopened=Project::open_without_journal_recovery(path.u8string());
        const auto restored=reopened->document(image);
        check(record(*restored,target)==kept && !record(*restored,competitor),"The exact kept run did not reopen");
        // Verification state is session-local. Reverify before comparing the CSV's status column.
        if(region) {
            const auto run=restored->analysis_record(kept);
            check(run.result.object_id==target && run.result.input_sha256==expected_region.input_sha256 &&
                run.result.means==expected_region.means && run.result.samples==expected_region.samples,
                "Kept region values or scientific input identity changed");
            const auto request=AnalysisRequest::replay(*restored,kept);
            check(restored->verify_analysis(kept,request,analyze(request)),"The saved region failed native replay");
        } else if(tissue) {
            check(report.tissue_preview_ready && report.saved_tissue_id==kept && report.tissue_gpu_bytes>0,
                "The kept tissue mask lost its native preview");
            const auto request=TissueRequest::replay(*restored,kept);
            check(restored->verify_tissue(kept,request,*detect_tissue(request)),"The saved tissue mask failed native replay");
        } else {
            check(report.cell_preview_ready && report.saved_cell_id==kept && report.cell_gpu_bytes>0,
                "The kept cell run lost its native preview");
            const auto request=CellRequest::replay(*restored,kept);
            check(restored->verify_cells(kept,request,*detect_cells(request)),"The saved cell run failed native replay");
        }
        check(read(csv)==record_csv(*restored,kept),"The reopened and reverified run differs from the exported CSV");
        std::ifstream pixels(capture,std::ios::binary);
        std::string magic;int width=0,height=0,maximum=0;
        pixels>>magic>>width>>height>>maximum;pixels.get();
        check(magic=="P6" && maximum==255,"Missing contextual analysis capture");
        const auto offset=pixels.tellg();
        const auto sample=[&](double screen_x,double screen_y) {
            const int x=int(screen_x*report.framebuffer_scale),y=int(screen_y*report.framebuffer_scale);
            check(x>=0 && x<width && y>=0 && y<height,"The contextual analysis sample is outside the capture");
            pixels.seekg(offset+std::streamoff(3ull*(width*y+x)));
            std::array<std::uint8_t,3> rgb{};
            pixels.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
            check(bool(pixels),"Cannot read the contextual analysis sample");
            return rgb;
        };
        const auto canvas=report.canvas_content_bounds;
        check(sample(canvas.x+canvas.width*.5,canvas.y+canvas.height*.5)==std::array<std::uint8_t,3>{255,255,255},
            "Contextual analysis changed the slide RGB outside the selected ROI");
        if(!region) {
            const auto location=Viewport{report.final_origin,report.final_zoom}.image_to_screen({240.5,116.5});
            const auto rgb=sample(canvas.x+location.x,canvas.y+location.y);
            check(rgb[0]>rgb[1] && rgb[1]>rgb[2] && rgb[2]>0,"The mask did not register on the selected disk");
        }
        std::cout<<"Contextual "<<name<<" passed from empty Results to exact annotation, preview, Keep, CSV and project Save with Workflow closed\n";
    }
}
}
