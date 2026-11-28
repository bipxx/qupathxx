#pragma once

#include "../gui_analysis_inputs.hpp"
#include "qupathxx/measurement_tables.hpp"

namespace results_browser_checks {

inline std::string row_control(std::uint64_t id) {
    constexpr auto mount=ui::BottomPanel::results;
    return rmlui_visual::collection_control_id(mount,std::to_string(id),mount);
}

struct VisibleRows {
    ui::LayoutTrace layout;
    ui::LayoutTrace* old_layout=std::exchange(ui::layout_trace,&layout);
    bool names=std::exchange(ui::i18n::observe_surface_names,true);
    ~VisibleRows(){ui::layout_trace=old_layout;ui::i18n::observe_surface_names=names;}

    const ui::LayoutItem* control(std::string_view id) const {
        const auto found=std::find_if(layout.items.begin(),layout.items.end(),[&](const auto& value) {
            return value.command==id;
        });
        return found==layout.items.end()?nullptr:&*found;
    }
};

inline void move_and_reopen(const std::shared_ptr<Project>& project,GuiOptions settings,std::uint64_t selected,
        const std::filesystem::path& destination) {
    const auto source=std::filesystem::u8path(project->path());
    const auto saved=read(source);
    const auto image=project->active_image();
    const auto archived=Project::open_without_journal_recovery(source.u8string())->document(image);
    const auto expected=measurements_csv(MeasurementTableRequest(*archived,MeasurementTableKind::Roi,{selected}));
    const auto latest=archived->latest_analysis(1);
    check(latest && latest->id!=selected &&
        expected!=measurements_csv(MeasurementTableRequest(*archived,MeasurementTableKind::Roi,{latest->id})),
        "The move fixture must distinguish the original kept result from the newer run");
    settings.measurement_table_path=destination.u8string();
    settings.settle_tiles=false;
    const auto layout_path=std::filesystem::u8path(settings.layout_path);

    const auto replay=[&](const std::shared_ptr<Project>& owner,const GuiOptions& options,bool moving,bool foreign=false) {
        dispatch_checks::TraceScope observed;
        VisibleRows visible;
        ui::NotificationsTrace notices;
        struct RestoreTrace {
            ui::NotificationsTrace* old=ui::notifications_trace;
            ~RestoreTrace(){ui::notifications_trace=old;}
        } restore;
        ui::notifications_trace=&notices;
        detail::AnalysisInputsTrace raster;
        struct RestoreRasterTrace {
            detail::AnalysisInputsTrace* old=detail::analysis_inputs_trace;
            ~RestoreRasterTrace(){detail::analysis_inputs_trace=old;}
        } restore_raster;
        detail::analysis_inputs_trace=&raster;
        std::optional<ImRect> panel_row;
        raster.after_render=[&] {
            if(!panel_row)return;
            const auto box=*std::exchange(panel_row,std::nullopt);
            const auto scale=ImGui::GetIO().DisplayFramebufferScale;
            GLint viewport[4];
            glGetIntegerv(GL_VIEWPORT,viewport);
            const int left=std::max(0,static_cast<int>((box.Min.x+10)*scale.x));
            const int top=std::max(0,static_cast<int>((box.Min.y+6)*scale.y));
            const int right=std::min(viewport[2],static_cast<int>((box.Max.x-10)*scale.x));
            const int bottom=std::min(viewport[3],static_cast<int>((box.Max.y-6)*scale.y));
            check(right>left && bottom>top,"The Panel result row has no visible text area");
            std::vector<std::uint8_t> pixels(static_cast<std::size_t>(right-left)*(bottom-top)*4);
            glReadPixels(left,viewport[3]-bottom,right-left,bottom-top,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            int light_pixels=0;
            for(std::size_t i=0;i<pixels.size();i+=4)
                if(pixels[i]>125 && pixels[i+1]>125 && pixels[i+2]>125)++light_pixels;
            check(light_pixels>20,"The native Panel body covered the retained Results row");
        };
        const auto comparison=source.parent_path()/"Archive comparison.csv";
        std::string notice_control;
        int frame=0;
        notices.before_frame=[&](ui::Notifications& history) {
            if(moving && frame==2) {
                history.post({ui::Severity::Info,"Results","Archive comparison",comparison.u8string()});
                notice_control=rmlui_visual::collection_control_id(ui::BottomPanel::activity,
                    std::to_string(history.posted()));
                history.post({ui::Severity::Info,"Results","Newer notification",{}});
            }
        };
        std::optional<ImVec2> click,wheel;
        struct Drag {ImVec2 from,to;};
        std::optional<Drag> drag;
        int pointer_frame=0;
        bool done=false;
        int stage=0;
        const auto start=std::chrono::steady_clock::now();
        observed.workflow.trace.before_frame=[&](int number) {
            frame=number;
            const std::string scene=foreign?"unrelated Results selection":moving?"move Results":"reopen Results";
            refusal_checks::limit(start,scene+" at step "+std::to_string(stage));
            if(!frame) {glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
            if(wheel) {
                auto& io=ImGui::GetIO();
                io.AddMousePosEvent(wheel->x,wheel->y);
                if(++pointer_frame==2) {
                    io.AddMouseWheelEvent(0,-12);
                    wheel.reset();
                    pointer_frame=0;
                }
            }
            if(click) {
                auto& io=ImGui::GetIO();
                io.AddMousePosEvent(click->x,click->y);
                if(++pointer_frame>1)io.AddMouseButtonEvent(0,pointer_frame==2);
                if(pointer_frame==3) {click.reset();pointer_frame=0;}
            }
            if(drag) {
                auto& io=ImGui::GetIO();
                const auto point=++pointer_frame<3?drag->from:drag->to;
                io.AddMousePosEvent(point.x,point.y);
                if(pointer_frame==2)io.AddMouseButtonEvent(0,true);
                if(pointer_frame==4) {
                    io.AddMouseButtonEvent(0,false);
                    drag.reset();pointer_frame=0;
                }
            }
        };
        observed.trace.before_context=[](int){refusal_checks::log_begin();};
        observed.trace.after_frame=[&](const auto&,const auto&) {
            const auto log=refusal_checks::log_end();
            if(click || wheel || drag || ImGui::GetFrameCount()<5)return;
            const auto* action=simplification_checks::action(observed.workflow.trace,"Export linked kept result");
            const auto item=[&](std::string_view surface,std::string_view caption) -> const ui::LayoutItem* {
                const auto& items=visible.layout.items;
                const auto found=std::find_if(items.begin(),items.end(),[&](const auto& value){
                    return value.surface==surface && value.caption==caption;
                });
                return found==items.end()?nullptr:&*found;
            };
            if(moving && stage==0) {
                const auto* row=visible.control(row_control(latest->id));
                check(!action && row,
                    "The initial Results list is missing its newest run");
                panel_row=row->rect;
                wheel=row->rect.GetCenter();
                stage=1;
                return;
            }
            if(moving && stage==1) {
                const auto* row=visible.control(row_control(selected));
                if(!row || visible.control(row_control(latest->id)))return;
                check(!action,"Scrolling Results selected a row");
                click=row->rect.GetCenter();
                stage=2;
                return;
            }
            if(moving && stage==2) {
                if(!action)return;
                const auto tab=rmlui_visual::view_header_id(rmlui_visual::ViewHeaderAction::View,ui::BottomPanel::results);
                const auto* control=visible.control(tab);
                const auto* project_pane=ImGui::FindWindowByName(GuiWorkspace::project_pane);
                check(control && project_pane && project_pane->DockTabIsVisible,
                    "The Results tab or its primary sidebar drop target is missing");
                drag=Drag{control->rect.GetCenter(),{project_pane->InnerRect.Min.x+16,
                    project_pane->InnerRect.Min.y+ImGui::GetFrameHeight()}};
                stage=3;
                return;
            }
            const auto* sidebar=ImGui::FindWindowByName(GuiWorkspace::primary_views_pane);
            if(!sidebar || !sidebar->Active || !sidebar->DockNode || !sidebar->DockTabIsVisible)return;
            const auto* slide=ImGui::FindWindowByName("Slide");
            check(slide && sidebar->Pos.x<slide->Pos.x && !item("panel/Results","Result ID: %llu"),
                "Results did not mount once in the declared primary sidebar");
            if(foreign) {
                check(!action,"The layout rebound a kept result to a different project file");
                done=observed.trace.end_session=true;
                return;
            }
            if(!moving && stage==1) {
                if(read(destination)==expected)done=observed.trace.end_session=true;
                return;
            }
            const auto* scope=item("sidebar/Results","Result ID: %llu");
            check(action && action->enabled && action->window==sidebar->ID && scope &&
                sidebar->ClipRect.Contains(scope->rect) &&
                log.find("Result ID: "+std::to_string(selected))!=std::string::npos,
                "Moving or reopening Results lost the original archived selection and export action");
            if(!moving) {
                click=ImVec2{float(action->bounds.x+action->bounds.width/2),float(action->bounds.y+action->bounds.height/2)};
                stage=1;
                return;
            }
            if(stage==3) {
                dispatch_checks::physical(ImGuiMod_Ctrl|ImGuiKey_F6,true);
                stage=4;
                return;
            }
            if(stage==4) {
                dispatch_checks::physical(ImGuiMod_Ctrl|ImGuiKey_F6,false);
                stage=5;
                return;
            }
            if(stage==5) {
                check(observed.trace.retained_focus==ui::CommandId::Shell_Select,
                    "Focus Next Region from moved Results did not reach the slide toolbar (focused command " +
                    std::to_string(static_cast<int>(observed.trace.retained_focus))+")");
                const auto* activity=item("status/Workbench","Activity");
                check(activity,"The workbench has no Activity action");
                click=activity->rect.GetCenter();
                stage=6;
                return;
            }
            if(stage==6) {
                const auto* notice=visible.control(notice_control);
                if(!notice)return;
                check(visible.control(row_control(selected)),"Notifications covered or unmounted the live Results list");
                click=notice->rect.GetCenter();
                stage=7;
                return;
            }
            if(log.find(comparison.u8string())==std::string::npos)return;
            check(visible.control(row_control(selected)) &&
                visible.control(notice_control),"Selecting a notice disrupted the Results list");
            done=observed.trace.end_session=true;
        };
        const auto capture=moving ? (source.parent_path()/"concurrent-collections.ppm").u8string() : std::string{};
        const auto report=run_project_gui(owner,100000,capture,options);
        check(done && report.layout_saved && report.active_image==image,"Results placement replay did not settle");
    };
    replay(project,settings,true);
    check(read(layout_path).find("; qupathxx kept-result=")!=std::string::npos,"The exact selected result was not saved in layout preferences");
    replay(Project::open(source.u8string()),settings,false);
    check(read(destination)==expected && read(source)==saved,
        "The reopened Results export differs from the archived run, or the source project changed");

    const auto copied=source.parent_path()/"copied-study.qpxproj";
    write(copied,saved);
    auto other=settings;
    other.layout_path=(source.parent_path()/"other-layout.ini").u8string();
    write(std::filesystem::u8path(other.layout_path),read(layout_path));
    replay(Project::open(copied.u8string()),other,false,true);
    std::cout<<"Results rows painted in the Panel at 200%. Results dragged into the primary sidebar, transferred focus, kept its original run during notice selection, restored on reopen, exported byte-exact CSV and refused selection restore for a copied project file\n";
}

inline void run(const std::filesystem::path& directory,bool movable=false) {
    using Kind=GuiInputKind;
    const char* families[]={"roi","tissue","cells"};
    for(int family=0;family<(movable?1:3);++family) {
        const std::string stem=std::string("browse-")+families[family];
        const auto project_path=directory/(stem+".qpxproj");
        const auto csv=directory/(stem+"-"+families[family]+".csv");
        auto project=std::make_shared<Project>();
        const auto make_slide=[&](std::uint8_t background) {
            std::vector<std::uint8_t> pixels(80*64*3,background);
            for(int y=0;y<64;++y)for(int x=0;x<80;++x)
                if((x-24)*(x-24)+(y-32)*(y-32)<100 || (x-42)*(x-42)+(y-32)*(y-32)<100)
                    std::fill_n(pixels.begin()+(y*80+x)*3,3,0);
            auto document=std::make_shared<Document>(Image(80,64,std::move(pixels)));
            const auto annotation=document->add_rectangle({0,0,80,64},"Source ROI");
            const StainTransform stains({{1,0,0},{0,1,0}});
            const AnalysisRequest roi(*document,annotation,stains,AnalysisKind::OpticalDensityMeans);
            const auto roi_id=document->keep_analysis(roi,analyze(roi));
            const TissueRequest tissue(*document,annotation,stains);
            const auto tissue_id=document->keep_tissue(tissue,detect_tissue(tissue));
            const CellRequest cells(*document,annotation,stains);
            const std::array ids={roi_id,tissue_id,document->keep_cells(cells,detect_cells(cells))};
            return std::pair{std::move(document),ids};
        };
        const auto [first,first_runs]=make_slide(255);
        const auto [second,second_runs]=make_slide(186);
        check(first_runs==second_runs,"Fixture must repeat record IDs across images");
        const auto first_image=project->add_document(first,"Same slide");
        const auto second_image=project->add_document(second,"Same slide");
        project->set_active_image(first_image);
        if(movable) {
            const StainTransform alternate({{1,0,0},{0,1,0}},ColorVector{210,220,230});
            const AnalysisRequest newer(*first,1,alternate,AnalysisKind::OpticalDensityMeans);
            first->keep_analysis(newer,analyze(newer));
        }
        project->save_new(project_path.u8string());
        const auto saved=read(project_path);
        const auto selected=first_runs[family];
        auto o=options(directory,stem,"project","region",2);
        if(family!=0)o.measurement_table_path=o.cell_table_path=csv.u8string();
        o.cell_table_published_objects=true;
        const auto layout_path=std::filesystem::u8path(o.layout_path);
        write(layout_path,read(layout_path)+"; qupathxx panel-open=1\n; qupathxx panel-view=results\n");
        if(movable) {move_and_reopen(project,o,selected,csv);return;}

        dispatch_checks::TraceScope observed;
        VisibleRows visible;
        std::optional<ImVec2> click;
        bool down=false;
        const auto queue_row=[&] {
            const auto* row=visible.control(row_control(selected));
            if(!row)return false;
            click=row->rect.GetCenter();
            return true;
        };
        observed.workflow.trace.before_frame=[&](int frame) {
            if(!frame)ImGui::GetIO().ConfigInputTrickleEventQueue=false;
            if(!click)return;
            auto& io=ImGui::GetIO();
            io.AddMousePosEvent(click->x,click->y);
            io.AddMouseButtonEvent(0,!down);
            down=!down;
            if(!down)click.reset();
        };
        observed.trace.before_context=[&](int){refusal_checks::log_begin();};
        enum class Step {Initial,Selected,Switch,OtherSelected,Picker,Written,Removed,Done};
        auto step=Step::Initial;
        bool switch_image=false;
        std::string expected;
        const auto native_csv=[&](const Document& doc,std::uint64_t id) {
            return family==2?cell_measurements_csv(CellTableRequest(doc,{id})):
                measurements_csv(MeasurementTableRequest(doc,family==0?MeasurementTableKind::Roi:MeasurementTableKind::Tissue,{id}));
        };
        observed.trace.replay_input=[&](const auto& emit) {
            if(std::exchange(switch_image,false))emit(key(0,Kind::NextImageKey));
        };
        observed.trace.after_frame=[&](const auto&,const auto&) {
            const auto log=refusal_checks::log_end();
            if(click || ImGui::GetFrameCount()<4)return;
            const auto* action=simplification_checks::action(observed.workflow.trace,"Export linked kept result");
            const auto caption=[&](std::string_view label) {
                return std::find_if(visible.layout.items.begin(),visible.layout.items.end(),
                    [&](const auto& item){return item.caption==label;});
            };
            const auto export_run=[&](std::uint64_t image) {
                check(action && action->enabled && action->primary,"Selected run has no visible primary export");
                const auto* body=ImGui::FindWindowByID(action->window);
                const auto source=caption("%s (#%llu)  /  %s (#%llu)");
                const auto scope=caption("Result ID: %llu");
                check(body && source!=visible.layout.items.end() && scope!=visible.layout.items.end() &&
                    body->ClipRect.Contains(source->rect) && body->ClipRect.Contains(scope->rect) &&
                    action->bounds.y+action->bounds.height<=body->ClipRect.Max.y &&
                    log.find("Same slide (#"+std::to_string(image)+")  /  Source ROI (#1)")!=std::string::npos &&
                    log.find("Result ID: "+std::to_string(selected))!=std::string::npos,
                    "Source, exact run scope and primary action must be visible together at 200%");
                click=ImVec2{float(action->bounds.x+action->bounds.width/2),float(action->bounds.y+action->bounds.height/2)};
            };
            switch(step) {
            case Step::Initial:
                check(!action && caption("Table")==visible.layout.items.end(),"Results opened on an export form");
                {
                    const char* labels[]={"ROI channel means","Tissue components","Cells"};
                    for(std::size_t i=0;i<first_runs.size();++i) {
                        const auto* row=visible.control(row_control(first_runs[i]));
                        check(row && row->caption.find(labels[i])!=std::string::npos,
                            "Results did not show the ID and family of each native record");
                    }
                }
                if(queue_row())step=Step::Selected;
                break;
            case Step::Selected:
                if(!action)break;
                if(family==0) {
                    switch_image=true;
                    step=Step::Switch;
                } else {
                    expected=native_csv(*first,selected);
                    export_run(first_image);
                    step=Step::Written;
                }
                break;
            case Step::Switch:
                if(project->active_image()!=second_image)break;
                check(!action,"Selecting a same-named slide reused the other slide's selected run");
                if(queue_row())step=Step::OtherSelected;
                break;
            case Step::OtherSelected:
                if(!action)break;
                {
                    const StainTransform alternate({{1,0,0},{0,1,0}},ColorVector{210,220,230});
                    const AnalysisRequest roi(*second,1,alternate,AnalysisKind::OpticalDensityMeans);
                    const auto newer=second->keep_analysis(roi,analyze(roi));
                    expected=native_csv(*second,selected);
                    check(expected!=native_csv(*second,newer) && expected!=native_csv(*first,selected),
                        "Fixture does not distinguish the selected run from a newer run and the other image");
                    export_run(second_image);
                    step=Step::Picker;
                }
                break;
            case Step::Picker:
                if(const auto choice=caption("Choose new output");choice!=visible.layout.items.end()) {
                    check(log.find("Choose output file")!=std::string::npos && log.find("Choose import file")==std::string::npos,
                        "Save picker used the import title");
                    auto* picker=ImGui::GetTopMostPopupModal();
                    check(picker && std::string_view(picker->Name)==ui::dialog_definition(ui::DialogKind::ImportFile).name,
                        "Save picker lost its stable modal identity");
                    ImGui::ActivateItemByID(picker->GetID("Choose new output"));
                    step=Step::Written;
                }
                break;
            case Step::Written:
                if(!std::filesystem::is_regular_file(csv))break;
                if(family==1) {
                    check(first->remove_tissue(selected),"Fixture failed to remove the selected run");
                    step=Step::Removed;
                } else step=Step::Done;
                break;
            case Step::Removed:
                check(action && action->disabled && action->reason=="This kept result is unavailable.",
                    "Removing a selected run silently retargeted the export");
                step=Step::Done;
                break;
            case Step::Done:observed.trace.end_session=true;break;
            }
        };
        const auto report=run_project_gui(project,190,(directory/(stem+".ppm")).u8string(),o);
        check(step==Step::Done && report.replay_complete &&
            (family==2?report.cell_table_state:report.measurement_table_state)=="succeeded",
            stem+" stopped at step "+std::to_string(int(step)));
        check(read(csv)==expected && read(project_path)==saved,"Results changed the native CSV or saved project bytes");
        std::cout<<stem<<" exact retained CSV, owner and 200% visible source/scope/action passed\n";
    }
}

}
