#pragma once

#include "../gui_notifications.hpp"
#include "../gui_tool_catalog.hpp"
#include "qupathxx/analysis.hpp"
#include "qupathxx/interchange.hpp"
#include "qupathxx/measurement_tables.hpp"

namespace workbench_action_checks {
using namespace qpx;

inline GuiInput key(int frame,GuiInputKind kind) {
    GuiInput event;event.frame=frame;event.kind=kind;
    return event;
}

inline void physical(ImGuiKeyChord chord,bool down) {
    auto& io=ImGui::GetIO();
    for(auto modifier:{ImGuiMod_Ctrl,ImGuiMod_Shift})
        io.AddKeyEvent(modifier,down && (chord&modifier));
    io.AddKeyEvent(static_cast<ImGuiKey>(chord&~ImGuiMod_Mask_),down);
}

struct TraceScope {
    ui::CommandTrace commands;
    ui::WorkflowTrace workflow;
    ui::LayoutTrace layout;
    ui::CommandTrace* previous_commands=ui::command_trace;
    ui::WorkflowTrace* previous_workflow=ui::workflow_trace;
    ui::LayoutTrace* previous_layout=ui::layout_trace;
    TraceScope() {ui::command_trace=&commands;ui::workflow_trace=&workflow;ui::layout_trace=&layout;}
    ~TraceScope() {ui::command_trace=previous_commands;ui::workflow_trace=previous_workflow;ui::layout_trace=previous_layout;}
};

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    const auto path=(directory/"action-routes.qpxproj").u8string();
    Project seed;
    auto other=std::make_shared<Document>(Image(384,256,std::vector<std::uint8_t>(384*256*3,175)));
    other->add_rectangle({168,104,48,48},"Same ROI on another image");
    const auto other_image=seed.add_document(other,"Other slide");
    std::vector<std::uint8_t> rgb(384*256*3);
    for(int y=0;y<256;++y)for(int x=0;x<384;++x) {
        const auto at=(y*384+x)*3;
        rgb[at]=static_cast<std::uint8_t>(10+x/2);
        rgb[at+1]=static_cast<std::uint8_t>(20+y/2);
        rgb[at+2]=130;
    }
    auto slide=std::make_shared<Document>(Image(384,256,std::move(rgb)));
    const auto competing=slide->add_rectangle({70,60,48,48},"Other ROI on selected image");
    const auto target=slide->add_rectangle({168,104,48,48},"Selected ROI");
    const auto image=seed.add_document(slide,"Selected slide");
    seed.set_active_image(image);seed.set_view(image,{{192,128},1.5,{}});
    seed.save_new(path);
    const auto saved=read(std::filesystem::u8path(path));
    const ColorVector white{201,212,223};
    const StainTransform transform({{1,0,0},{0,1,0}},white);
    const auto* run_id=ui::command(ui::CommandId::Action_Analyze_region_Ctrl_M).legacy_id;

    for(const std::string route:{"menu","row","palette","key","unavailable","child"}) {
        auto project=Project::open(path);
        const auto doc=project->document(image);
        const auto expected=analyze(AnalysisRequest(*doc,target,transform,AnalysisKind::OpticalDensityMeans));
        const bool starts_analysis=route!="unavailable" && route!="child";
        GuiOptions o;o.width=1100;o.height=800;o.docked_workspace=true;o.settle_tiles=true;o.autosave_interval_seconds=0;
        o.layout_path=(directory/(route+".ini")).u8string();
        const char* task=route=="row"?"region":route=="unavailable"?"tools":"measurements";
        write(std::filesystem::u8path(o.layout_path),std::string("; qupathxx workspace layout v1\n; qupathxx language=en\n"
            "; qupathxx sidebar=workflow\n; qupathxx workflow=")+task+"\n");
        o.analysis_white.assign(white.begin(),white.end());
        if(starts_analysis) {
            auto click=key(3,GuiInputKind::LeftDown);click.target=GuiInputTarget::Image;click.x=192;click.y=128;
            o.inputs.push_back(click);click.frame=4;click.kind=GuiInputKind::LeftUp;o.inputs.push_back(click);
        }
        TraceScope observed;
        auto& commands=observed.commands;
        auto& layout=observed.layout;
        commands.observe_task_jobs=true;
        bool kept=false,can_keep=false,reason_seen=false,child_seen=false;
        int frame=0;const auto started=std::chrono::steady_clock::now();
        ImVec2 pointer;
        const auto point_to=[&](const char* command) {
            const auto hit=std::find_if(layout.items.rbegin(),layout.items.rend(),[&](const auto& item){return item.command==command;});
            check(hit!=layout.items.rend(),"Missing action geometry for "+route+" / "+command);
            pointer=hit->rect.GetCenter();
        };
        observed.workflow.before_frame=[&](int f) {
            frame=f;
            check(std::chrono::steady_clock::now()-started<std::chrono::seconds(18),
                "Workbench action did not settle: "+route+" / "+commands.task_jobs[0].state);
            auto& io=ImGui::GetIO();
            if(f==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
            if(route=="key") {
                if(f==9) {
                    auto* canvas=ImGui::FindWindowByName("Slide");
                    check(canvas!=nullptr,"Ctrl+M fixture has no slide window");
                    ImGui::FocusWindow(canvas);
                }
                if(f==9 || f==10)physical(ImGuiMod_Ctrl|ImGuiKey_M,f==9);
            } else if(route=="menu" || route=="row") {
                if(f==8) {
                    if(route=="menu")point_to("Analyze");
                    else {
                        const auto& action=observed.workflow.actions.at(run_id);
                        check(action.enabled,"Region row is unavailable with the selected ROI");
                        const auto r=action.bounds;
                        pointer={float(r.x+r.width/2),float(r.y+r.height/2)};
                    }
                }
                // The native replay holds its last image position between
                // events. Apply the current widget hit again during the click.
                if(f>=8 && f<=10)io.AddMousePosEvent(pointer.x,pointer.y);
                if(f==9 || f==10)io.AddMouseButtonEvent(0,f==9);
                if(route=="menu") {
                    if(f==13)point_to(run_id);
                    if(f>=13 && f<=15)io.AddMousePosEvent(pointer.x,pointer.y);
                    if(f==14 || f==15)io.AddMouseButtonEvent(0,f==14);
                }
            } else {
                if(f==8 || f==9)physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,f==8);
                if(f==13)io.AddInputCharactersUTF8(route=="child"?"Marker rules":"Run analysis");
                if(f==17 || f==18)io.AddKeyEvent(ImGuiKey_Enter,f==17);
            }
        };
        commands.replay_input=[&](const auto& emit) {
            if(starts_analysis && !kept && can_keep && commands.task_jobs[0].state=="ready" && !commands.task_jobs[0].busy) {
                emit(key(0,GuiInputKind::KeepAnalysisKey));kept=true;
            }
        };
        commands.after_frame=[&](const auto& context,const auto&) {
            // Give the dismissed palette's input ownership its full frame
            // before asking the existing Keep shortcut to publish the preview.
            can_keep=!context.dialog_open && !context.text_input;
            if(route=="unavailable" && frame==16)
                reason_seen=std::any_of(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& row) {
                    return row.surface=="quick pick" && row.kind==ui::LayoutKind::Caption &&
                        row.command==ui::action_id(ui::CommandId::Action_Analyze_region_Ctrl_M) &&
                        row.caption=="Select an annotation to use this task.";
                });
            if(route=="child" && frame>=17) {
                const auto* tool=ImGui::FindWindowByName(ui::tool_window_label(ui::ToolChild::MarkerRules));
                child_seen=child_seen || (tool && tool->Active);
            }
            if((kept && doc->analysis_record_count()==1) || (!starts_analysis && frame>=24))commands.end_session=true;
        };
        const auto report=run_project_gui(project,100000,"",o);
        check(project->active_image()==image && report.final_center.x==192 && report.final_center.y==128 &&
            report.final_zoom==1.5 && read(std::filesystem::u8path(path))==saved,"Action changed slide, camera or saved project: "+route);
        if(starts_analysis) {
            const auto record=doc->latest_analysis(target);
            check(kept && report.analysis_state=="ready" && report.primary_selection==target && record &&
                record->result.object_id==target && record->result.input_sha256==expected.input_sha256 &&
                record->result.samples==expected.samples && record->result.means==expected.means &&
                record->result.white==white && !doc->latest_analysis(competing) &&
                !project->document(other_image)->analysis_record_count(),"Region result changed context or inputs: "+route);
        } else {
            check(doc->analysis_record_count()==0 && !commands.task_jobs[0].generation,"An unrelated or unavailable action ran analysis: "+route);
            check(route=="unavailable"?reason_seen:child_seen,"Palette did not render the reason or open the child tool: "+route);
        }
        std::cout<<"Workbench action "<<route<<" passed\n";
    }
}

inline void exchange(const std::filesystem::path& directory) {
    struct SurfaceNames {
        bool previous=std::exchange(ui::i18n::observe_surface_names,true);
        ~SurfaceNames(){ui::i18n::observe_surface_names=previous;}
    } surface_names;
    std::filesystem::create_directories(directory);
    const auto path=directory/"exchange-actions.qpxproj";
    Project seed;
    const StainTransform transform({{1,0,0},{0,1,0}});
    const auto add_slide=[&](const char* title,std::uint8_t gray) {
        auto slide=std::make_shared<Document>(Image(128,96,std::vector<std::uint8_t>(128*96*3,gray)));
        const auto roi=slide->add_rectangle({20,16,48,56},title);
        const AnalysisRequest request(*slide,roi,transform);
        slide->keep_analysis(request,analyze(request));
        return seed.add_document(std::move(slide),title);
    };
    const auto image=add_slide("Active slide",90);
    const auto other=add_slide("Other slide",155);
    seed.set_active_image(image);
    seed.set_view(image,{{64,48},1.5,{}});
    seed.save_new(path.u8string());
    const auto saved=read(path);

    for(const std::string route:{"file-menu","palette-image","palette-project","annotation-button","import-palette","object-csv-palette"}) {
        auto project=Project::open(path.u8string());
        const auto doc=project->document(image);
        const bool table=route=="palette-image" || route=="palette-project";
        const bool importing=route=="import-palette";
        const bool object_csv=route=="object-csv-palette";
        const auto destination=directory/(route+(table || object_csv?".csv":".geojson"));
        const auto geojson=export_geojson(*doc).text;
        GuiOptions options;options.width=1440;options.height=1080;options.docked_workspace=true;
        options.settle_tiles=true;options.autosave_interval_seconds=0;
        options.layout_path=(directory/(route+".ini")).u8string();
        write(std::filesystem::u8path(options.layout_path),"; qupathxx workspace layout v1\n; qupathxx language=en\n"
            "; qupathxx sidebar=annotations\n; qupathxx workflow=measurements\n");
        if(table)options.measurement_table_path=destination.u8string();
        else options.interchange_path=destination.u8string();
        if(importing)write(destination,geojson);
        TraceScope observed;
        const auto export_id=ui::action_id(ui::CommandId::Action_Export_GeoJSON_F6);
        ui::NotificationsTrace notice_trace;
        struct RestoreNotices {
            ui::NotificationsTrace* previous;
            ~RestoreNotices(){ui::notifications_trace=previous;}
        } restore_notices{std::exchange(ui::notifications_trace,&notice_trace)};
        std::string last_notice;
        notice_trace.after_frame=[&](const ui::Notifications& notices) {
            if(const auto* entry=notices.current())last_notice=entry->text;
        };
        ImVec2 pointer{};
        const auto point_to=[&](std::string_view label) {
            const auto hit=std::find_if(observed.layout.items.rbegin(),observed.layout.items.rend(),[&](const auto& row) {
                return row.surface=="header menus" && (row.command==label || row.caption==label);
            });
            if(hit==observed.layout.items.rend()) {
                std::string shown;
                for(const auto& row:observed.layout.items)if(row.surface=="header menus")shown+=" / "+row.command;
                check(false,"Missing exchange action geometry: "+std::string(label)+" ("+shown+")");
            }
            pointer=hit->rect.GetCenter();
        };
        observed.workflow.before_frame=[&](int frame) {
            auto& io=ImGui::GetIO();
            if(frame==0)io.ConfigInputTrickleEventQueue=false;
            if(route=="file-menu") {
                if(frame==6)point_to("File");
                if(frame==11)point_to("Import / export");
                if(frame==16)point_to(export_id);
                // Keep GLFW's cursor polling from switching menus between clicks.
                if(frame>=6)io.AddMousePosEvent(pointer.x,pointer.y);
                if(frame==7 || frame==8 || frame==12 || frame==13 || frame==17 || frame==18)
                    io.AddMouseButtonEvent(0,frame==7 || frame==12 || frame==17);
            } else if(route=="annotation-button") {
                if(frame==8) {
                    const auto& row=observed.workflow.actions.at(std::string(export_id));
                    check(row.enabled,"Annotation export button is unavailable");
                    pointer={static_cast<float>(row.bounds.x+row.bounds.width/2),static_cast<float>(row.bounds.y+row.bounds.height/2)};
                }
                if(frame>=8 && frame<=10)io.AddMousePosEvent(pointer.x,pointer.y);
                if(frame==9 || frame==10)io.AddMouseButtonEvent(0,frame==9);
            } else {
                if(frame==8 || frame==9)physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==8);
                if(frame==13)io.AddInputCharactersUTF8(importing?"Import GeoJSON":object_csv?"Export measurements CSV":
                    route=="palette-project"?"Export measurements for project":"Export measurements for current image");
                if(frame==17 || frame==18)io.AddKeyEvent(ImGuiKey_Enter,frame==17);
            }
        };
        const auto result=run_project_gui(project,42,"",options);
        const bool project_scope=route=="palette-project";
        auto expected=geojson;
        if(project_scope)expected=measurements_csv(MeasurementTableRequest(*project,MeasurementTableKind::Roi));
        else if(table)expected=measurements_csv(MeasurementTableRequest(*doc,MeasurementTableKind::Roi));
        else if(object_csv)expected=measurements_csv(*doc);
        check(result.replay_complete && read(destination)==expected,"Exchange action wrote different bytes: "+route+" / "+result.measurement_table_error+" / "+last_notice);
        check(!table || (result.measurement_table_state=="succeeded" && result.measurement_table_rows==(project_scope?2u:1u)),
            "Table command did not settle on the requested scope: "+route);
        check(doc->object_count()==(importing?2u:1u) && project->document(other)->object_count()==1 &&
            project->active_image()==image && read(path)==saved,"Exchange action changed the wrong owner: "+route);
        if(importing) {
            doc->undo();
            check(export_geojson(*doc).text==geojson,"One Undo did not restore the imported slide");
        }
        std::cout<<"Exchange action "<<route<<" preserved exact output and owner\n";
    }
}

}
