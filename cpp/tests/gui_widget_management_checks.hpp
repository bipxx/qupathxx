#pragma once

#include "../sha256.hpp"
#include "../gui_notifications.hpp"
#include <rmlui_visual/context_keys.hpp>
#include <rmlui_visual/split_view.hpp>

namespace widget_management_checks {
using namespace qpx;
using rmlui_visual::ActivityBarPosition;
using rmlui_visual::PanelAlignment;
using rmlui_visual::PanelPosition;
using rmlui_visual::SideBarPosition;
using rmlui_visual::SplitDirection;

inline std::string digest_bytes(const std::string& bytes) {
    Sha256 h;
    h.update(bytes.data(),bytes.size());
    return h.finish();
}

inline void run(const std::filesystem::path& directory) {
    std::error_code ec;
    std::filesystem::remove_all(directory,ec);
    std::filesystem::create_directories(directory);
    ui::DesktopApplicationScope desktop(std::nullopt);

    // 1. ContextKeyService + WhenClause + ActionRegistry when evaluation & ViewLayout v4 persistence.
    rmlui_visual::ContextKeyService context;
    context.set(rmlui_visual::ctx_editor_group_count,2.0);
    context.set(rmlui_visual::ctx_panel_position,"bottom");
    context.set_string(rmlui_visual::ctx_panel_position,"bottom");
    context.set(rmlui_visual::ctx_editor_group_count,rmlui_visual::ContextValue{2.0});
    check(context.revision()==2 && !context.remove("missing"),"No-op context writes changed revision");
    const auto evaluates=[&](std::string_view expression) {
        const auto clause=rmlui_visual::WhenClause::parse(expression);
        check(clause.has_value(),"Invalid test when clause");
        return clause->evaluate(context);
    };
    check(evaluates("editorGroupCount > 1 && editorGroupCount >= 2 && editorGroupCount < 3 && editorGroupCount <= 2"),
        "Numeric conditions did not compare typed values");
    check(evaluates("panelPosition not in 'left, right' && missing not in 'bottom'") &&
        !evaluates("panelPosition not in 'bottom, right'"),"Negated membership did not invert membership");
    check(context.remove(rmlui_visual::ctx_panel_position) && context.revision()==3,
        "Removing an existing context value did not advance revision");
    context.clear();
    context.clear();
    check(context.revision()==4,"Clearing the context did not record exactly one revision");
    const auto layout_path=directory/"widget-layout.ini";
    {
        struct ImGuiScope {
            ImGuiContext* ctx=ImGui::CreateContext();
            ImGuiScope() {ImGui::GetIO().IniFilename=nullptr;}
            ~ImGuiScope() {ImGui::DestroyContext(ctx);}
        } imgui_host;
        GuiOptions options;
        options.docked_workspace=true;
        options.layout_path=layout_path.u8string();
        GuiWorkspace ws(options);
        ws.sync_context_keys(nullptr,2,true,false);

        check(ws.view_layout().serialize().rfind("rmlui-visual-layout/2 ",0)==0 ||
            ws.view_layout().serialize().rfind("rmlui-visual-layout/1 ",0)==0,
            "Default workspace chrome did not keep compact layout header");

        const auto align_left=ws.actions().status("workbench.panel.align.left");
        check(align_left.visible,"Panel alignment action was hidden while panelPosition == 'bottom'");
        check(ws.actions().invoke("workbench.panel.position.left"),"Failed to invoke workbench.panel.position.left");
        check(ws.view_layout().panel_position()==PanelPosition::Left,"PanelPosition did not switch to Left");
        check(!ws.actions().status("workbench.panel.align.left").visible &&
            !ws.actions().status(ui::BottomPanel::editor_width_command).visible &&
            !ws.actions().status(ui::BottomPanel::full_width_command).visible,
            "when clause 'panelPosition == bottom' did not hide panel alignment after moving panel to left");

        check(ws.actions().invoke("workbench.activityBar.top"),"Failed to invoke workbench.activityBar.top");
        check(ws.view_layout().activity_bar_position()==ActivityBarPosition::Top,"ActivityBarPosition did not switch to Top");
        check(ws.actions().invoke("workbench.sideBar.position.right"),"Failed to invoke workbench.sideBar.position.right");
        check(ws.view_layout().sidebar_position()==SideBarPosition::Right,"SideBarPosition did not switch to Right");
        check(ws.actions().invoke("workbench.panel.position.right"),"Failed to invoke workbench.panel.position.right");
        check(ws.view_layout().panel_position()==PanelPosition::Right,"PanelPosition did not switch to Right");
        check(ws.view_layout().serialize().rfind("rmlui-visual-layout/4 ",0)==0,
            "Customized VS Code chrome did not serialize rmlui-visual-layout/4");

        // Reopen into fresh GuiWorkspace to verify persistence.
        const auto saved_ini="; qupathxx workspace layout v1\n; qupathxx view-layout="+ws.view_layout().serialize()+"\n";
        write(layout_path,saved_ini);
        GuiWorkspace reopened(options);
        check(reopened.view_layout().activity_bar_position()==ActivityBarPosition::Top,
            "Reopened workspace lost ActivityBarPosition::Top");
        check(reopened.view_layout().sidebar_position()==SideBarPosition::Right,
            "Reopened workspace lost SideBarPosition::Right");
        check(reopened.view_layout().panel_position()==PanelPosition::Right,
            "Reopened workspace lost PanelPosition::Right");

        check(ws.actions().invoke("workbench.activityBar.hidden"),"Failed to invoke workbench.activityBar.hidden");
        check(ws.view_layout().activity_bar_position()==ActivityBarPosition::Hidden,"ActivityBarPosition did not switch to Hidden");
        check(ws.actions().invoke("workbench.activityBar.side"),"Failed to invoke workbench.activityBar.side");
        check(ws.view_layout().activity_bar_position()==ActivityBarPosition::Side,"ActivityBarPosition did not switch to Side");
        check(ws.actions().invoke("workbench.sideBar.position.left"),"Failed to invoke workbench.sideBar.position.left");
        check(ws.actions().invoke("workbench.panel.position.bottom"),"Failed to invoke workbench.panel.position.bottom");
        check(ws.actions().status("workbench.panel.align.left").visible &&
            ws.actions().status(ui::BottomPanel::editor_width_command).visible &&
            ws.actions().status(ui::BottomPanel::full_width_command).visible,
            "when clause 'panelPosition == bottom' did not re-enable panel alignment when restored to bottom");
    }

    // 2. N-way EditorGroups + SplitView/Grid + Sash resize + SlideSession editor-groups/2 round-trip.
    const auto project_path=directory/"nway-slides.qpxproj";
    auto make_doc=[](std::uint8_t r,std::uint8_t g,std::uint8_t b) {
        std::vector<std::uint8_t> rgb(512*512*3);
        for(std::size_t i=0;i<rgb.size();i+=3) {rgb[i]=r;rgb[i+1]=g;rgb[i+2]=b;}
        return std::make_shared<Document>(Image(512,512,std::move(rgb)));
    };
    Project source;
    const auto s1=source.add_document(make_doc(90,40,20),"Slide One");
    const auto s2=source.add_document(make_doc(30,110,50),"Slide Two");
    const auto s3=source.add_document(make_doc(25,45,130),"Slide Three");
    source.set_active_image(s1);
    source.set_view(s1,{{256,256},1.0,{}});
    source.set_view(s2,{{256,256},1.0,{}});
    source.set_view(s3,{{256,256},1.0,{}});
    source.save_new(project_path.u8string());
    const auto project_sha256=digest_bytes(read(project_path));

    {
        ui::SlideSession::EditorLayout canonical;
        check(canonical.is_canonical_two_column(),"Empty editor should use compact layout");
        check(canonical.open(s1) && canonical.open(s2) &&
            canonical.split_with_tab(s2,0,SplitDirection::Right) && canonical.is_canonical_two_column(),
            "Equal horizontal editor groups should use compact layout");
        std::vector<rmlui_visual::SashDescriptor> column_sashes;
        canonical.layout_groups({0,0,900,600},1.f,&column_sashes);
        check(column_sashes.size()==1 && canonical.resize_sash(column_sashes.front().id,36.f,{0,0,900,600},1.f) &&
            !canonical.is_canonical_two_column(),"Resized editor columns must retain their split weights");

        ui::SlideSession session;
        session.open(s1);
        session.open(s2);
        session.open(s3);
        auto eds=session.editors();
        check(eds.split_with_tab(s2,0,SplitDirection::Down),"Failed vertical split with second slide");
        const auto down_group=eds.focused();
        check(!eds.is_canonical_two_column(),"A vertical editor split should retain its grid");
        check(eds.split_with_tab(s3,0,SplitDirection::Right),"Failed horizontal N-way split with third slide");
        const auto right_group=eds.focused();
        check(down_group!=right_group && eds.active_groups().size()==3,"Expected 3 active editor groups after N-way splits");

        session.apply_editor_layout(std::move(eds));
        auto eds_close=session.editors();
        ui::SlideSession close_check;
        close_check.open(s1);
        close_check.apply_editor_layout(std::move(eds_close));
        auto eds_after=close_check.editors();
        check(eds_after.close(s3),"Failed to close slide in 3rd group");
        close_check.apply_editor_layout(std::move(eds_after));
        check(std::find(close_check.closed().begin(),close_check.closed().end(),s3)!=close_check.closed().end(),
            "SlideSession::apply_editor_layout dropped closed tab history for group >= 2");
        std::vector<rmlui_visual::SashDescriptor> sashes;
        const auto before_rects=session.editors().layout_groups({0,0,900,600},1.f,&sashes);
        check(before_rects.size()==3 && !sashes.empty(),"Expected 3 layout rects and interactive editor sashes");
        check(session.resize_editor_sash(sashes.front().id,48.f,{0,0,900,600},1.f),
            "Failed to resize N-way editor grid sash");
        const auto after_rects=session.editors().layout_groups({0,0,900,600},1.f);
        check(after_rects[0].second.width!=before_rects[0].second.width ||
            after_rects[0].second.height!=before_rects[0].second.height,
            "Resizing editor grid sash did not update leaf bounds");

        std::vector<std::string> records;
        session.remember(records,source,s3);
        check(records.size()==1 && records.front().find("editor-groups/2")!=std::string::npos,
            "N-way split session did not serialize editor-groups/2");
        ui::SlideSession reopened;
        const auto restored_id=reopened.restore(records,source,true);
        check(restored_id!=0 && reopened.editors().active_groups().size()==3,
            "Reopened SlideSession did not restore 3-way editor grid");
        const auto reopened_rects=reopened.editors().layout_groups({0,0,900,600},1.f);
        check(std::abs(reopened_rects[0].second.width-after_rects[0].second.width)<0.5f &&
            std::abs(reopened_rects[0].second.height-after_rects[0].second.height)<0.5f,
            "Reopened SlideSession lost resized editor sash proportions");
    }

    // 3. Live GUI check: split editor via tab menu ("Split Down"), drag editor sash, click breadcrumb,
    //    and verify exact RGB, camera state, and saved project SHA-256 unchanged.
    const auto layout_ini=directory/"live-widgets.ini";
    write(layout_ini,"; qupathxx workspace layout v1\n; qupathxx language=en\n"
        "; qupathxx sidebar-collapsed=primary\n; qupathxx sidebar-collapsed=secondary\n");
    auto project=Project::open(project_path.u8string());
    auto options=collection_controls_checks::options(layout_ini,"project");
    workbench_action_checks::TraceScope trace;
    int frame=0;
    ImVec2 pointer{};
    ImRect initial_cmp_rect{},resized_cmp_rect{};
    std::string sash_id;
    bool project_crumb_seen=false;
    const auto row=[&](std::string_view surface,std::string_view id) {
        return std::find_if(trace.layout.items.begin(),trace.layout.items.end(),[&](const auto& item) {
            return item.surface==surface && item.command==id;
        });
    };
    const auto tab_two=ui::GuiSlideNavigation::tab_command(0,s2);
    const auto click_at=[&](int begin,ImVec2 pos,int button=0) {
        if(frame<begin || frame>begin+2)return;
        auto& io=ImGui::GetIO();
        io.AddMousePosEvent(pos.x,pos.y);
        if(frame>begin)io.AddMouseButtonEvent(button,frame==begin+1);
    };
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        if(!frame) {glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
        auto& io=ImGui::GetIO();
        // Open Slide Two via Quick Open (Ctrl+P -> Enter) so both tabs exist in Group 0.
        if(frame==4 || frame==5)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiKey_P,frame==4);
        if(frame==7)io.AddInputCharactersUTF8("Slide Two");
        if(frame==10 || frame==11)io.AddKeyEvent(ImGuiKey_Enter,frame==10);

        // Right-click Slide Two tab -> Split Down.
        if(frame==15) {
            const auto hit=row(ui::slide_tab_mount,tab_two);
            check(hit!=trace.layout.items.end(),"Missing Slide Two tab in live workbench");
            pointer=hit->rect.GetCenter();
        }
        click_at(15,pointer,1);
        if(frame==20) {
            const auto hit=row("view menu","split-down");
            check(hit!=trace.layout.items.end(),"Missing Split Down action in tab context menu");
            pointer=hit->rect.GetCenter();
        }
        click_at(20,pointer,0);

        // Keep the rectangle tool armed while dragging the editor grid sash.
        if(frame==24 || frame==25)workbench_action_checks::physical(ImGuiKey_R,frame==24);

        // Drag the editor-grid sash down while sending canvas input.
        if(frame==27) {
            const auto hit=std::find_if(trace.layout.items.begin(),trace.layout.items.end(),[](const auto& item) {
                return item.surface=="slide/sashes" && !item.command.empty();
            });
            check(hit!=trace.layout.items.end(),"Missing editor-grid sash after Split Down");
            sash_id=hit->command;
            pointer=hit->rect.GetCenter();
            io.AddMousePosEvent(pointer.x,pointer.y);
        }
        if(frame==28) {io.AddMousePosEvent(pointer.x,pointer.y);io.AddMouseButtonEvent(0,true);}
        if(frame==29) {
            io.AddMousePosEvent(pointer.x,pointer.y+36.f);
            io.AddMouseButtonEvent(1,true);
            io.AddMouseWheelEvent(0,1.f);
        }
        if(frame==30) {
            io.AddMousePosEvent(pointer.x,pointer.y+46.f);
            io.AddMouseButtonEvent(1,false);
            io.AddMouseButtonEvent(0,false);
        }

        // Click "annotations" breadcrumb then "project" breadcrumb.
        if(frame==35) {
            const auto hit=row("slide/breadcrumbs","annotations");
            check(hit!=trace.layout.items.end(),"Missing annotations segment in slide breadcrumbs");
            pointer=hit->rect.GetCenter();
        }
        click_at(35,pointer,0);
        if(frame==41) {
            const auto hit=row("slide/breadcrumbs","project");
            check(hit!=trace.layout.items.end(),"Missing project segment in slide breadcrumbs");
            pointer=hit->rect.GetCenter();
        }
        click_at(41,pointer,0);
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==25) {
            check(trace.commands.tool==1,"Rectangle tool was not selected before dragging the sash");
            const auto cmp=row("slide/comparison",std::to_string(s1));
            check(cmp!=trace.layout.items.end(),"Split Down did not render Slide One comparison group");
            initial_cmp_rect=cmp->rect;
        }
        if(frame==33) {
            const auto cmp=row("slide/comparison",std::to_string(s1));
            check(cmp!=trace.layout.items.end(),"Resized comparison group vanished");
            resized_cmp_rect=cmp->rect;
            check(std::abs(resized_cmp_rect.GetHeight()-initial_cmp_rect.GetHeight())>10.f,
                "Dragging editor-grid sash did not resize vertical split height");
        }
        if(frame==39) {
            const auto* win=ImGui::FindWindowByName(GuiWorkspace::objects_pane);
            check(win && win->WasActive,"Clicking annotations breadcrumb did not open Annotations pane");
        }
        if(frame==45) {
            const auto* win=ImGui::FindWindowByName(GuiWorkspace::project_pane);
            if(win && win->WasActive && (!win->DockNode || win->DockTabIsVisible))project_crumb_seen=true;
        }
    };
    const auto capture_path=directory/"widget-live.ppm";
    const auto report=run_project_gui(project,54,capture_path.u8string(),options);
    check(project_crumb_seen,"Clicking project breadcrumb did not reveal Project pane");
    check(report.canvas_visible && report.tiles_settled && report.active_image==s2,
        "Live widget management run did not settle cleanly on Slide Two");
    check(report.final_center.x==256.0 && report.final_center.y==256.0 && report.final_zoom==1.0,
        "Widget management operations mutated active slide camera");
    check(digest_bytes(read(project_path))==project_sha256,
        "Widget management operations mutated saved project SHA-256");

    check(project->document(s1)->objects().empty() && project->document(s2)->objects().empty(),
        "Dragging the editor-grid sash drew an annotation on a slide");

    // Verify exact rendered RGB in both focused Slide Two (bottom) and comparison Slide One (top).
    std::ifstream ppm(capture_path,std::ios::binary);
    std::string fmt;int pw=0,ph=0,pr=0;
    ppm>>fmt>>pw>>ph>>pr;ppm.get();
    const auto pstart=ppm.tellg();
    check(fmt=="P6" && pr==255 && pw>0 && ph>0,"Invalid widget-live capture");
    auto sample=[&](double sx,double sy) {
        const auto x=static_cast<int>(std::lround(sx)),y=static_cast<int>(std::lround(sy));
        std::array<unsigned char,3> rgb{};
        ppm.seekg(pstart+static_cast<std::streamoff>(3ull*(pw*y+x)));
        ppm.read(reinterpret_cast<char*>(rgb.data()),3);
        return rgb;
    };
    const auto& cb=report.canvas_content_bounds;
    check(sample(cb.x+cb.width*0.5,cb.y+cb.height*0.5)==std::array<unsigned char,3>{30,110,50},
        "Focused Slide Two rendered wrong RGB after Split Down + sash resize");
    check(sample(resized_cmp_rect.GetCenter().x,resized_cmp_rect.GetCenter().y)==std::array<unsigned char,3>{90,40,20},
        "Comparison Slide One rendered wrong RGB after Split Down + sash resize");
    const auto dock_ini=directory/"live-docks.ini";
    auto dock_options=collection_controls_checks::options(dock_ini,"project");
    dock_options.width=2240;
    write(dock_ini,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx panel-open=1\n");
    bool panel_left_aligned_verified=false,activity_cycle_verified=false;
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        const auto invoke_palette=[&](int start,const char* action) {
            if(frame==start || frame==start+1)
                workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==start);
            if(frame==start+4)io.AddInputCharactersUTF8(action);
            if(frame==start+8 || frame==start+9)io.AddKeyEvent(ImGuiKey_Enter,frame==start+8);
        };
        invoke_palette(5,"workbench.sideBar.position.right");
        invoke_palette(20,"workbench.sideBar.position.left");
        invoke_palette(35,"workbench.panel.position.left");
        invoke_palette(50,"workbench.panel.position.bottom");
        invoke_palette(65,"workbench.panel.align.left");
        invoke_palette(82,"workbench.activityBar.top");
        invoke_palette(98,"workbench.activityBar.hidden");
        invoke_palette(114,"workbench.activityBar.side");
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame!=17 && frame!=32 && frame!=47 && frame!=79 && frame!=128)return;
        const auto* slide=ImGui::FindWindowByName("Slide");
        const auto* sidebar=ImGui::FindWindowByName(GuiWorkspace::project_pane);
        check(slide && slide->DockNode && sidebar && sidebar->DockNode,"Slide and Project must remain docked");
        if(frame==17)check(sidebar->Pos.x>slide->Pos.x,"Primary Side Bar did not move Project to the right");
        if(frame==32)check(sidebar->Pos.x<slide->Pos.x,"Primary Side Bar did not move Project back to the left");
        if(frame==47 || frame==79) {
            const auto* imgui=ImGui::GetCurrentContext();
            const auto panel=std::find_if(imgui->Windows.begin(),imgui->Windows.end(),[&](const auto* window) {
                return window->LastFrameActive==imgui->FrameCount && window->ParentWindow &&
                    window->ParentWindow->ID==ImHashStr("Workspace") &&
                    std::strstr(window->Name,"###Workbench Bottom Panel");
            });
            check(panel!=imgui->Windows.end(),"The Workbench Panel did not render");
            const auto* dock=ImGui::DockNodeGetRootNode(slide->DockNode);
            if(frame==47) {
                const float panel_right=(*panel)->Pos.x+(*panel)->Size.x+6.f*ui::design::scale();
                check((*panel)->Pos.x<slide->Pos.x && panel_right<=slide->Pos.x+1.f &&
                    panel_right<=dock->Pos.x+1.f,"Left Panel overlapped the Slide or its root dock");
            } else {
                const auto* workflow=ImGui::FindWindowByName(GuiWorkspace::workflow_pane);
                check(workflow && workflow->DockNode,"Workflow must remain docked on the right");
                check((*panel)->Pos.x+(*panel)->Size.x<=workflow->Pos.x+1.f &&
                    workflow->Size.y>slide->Size.y+10.f,
                    "Left-aligned bottom Panel shortened the opposite right sidebar");
                panel_left_aligned_verified=true;
            }
        }
        if(frame==128) {
            check(slide->Size.x>100.f && sidebar->Pos.x<slide->Pos.x,
                "Returning Activity Bar from Top/Hidden to Side collapsed the Slide dock");
            activity_cycle_verified=true;
        }
    };
    const auto dock_report=run_project_gui(Project::open(project_path.u8string()),129,{},dock_options);
    check(panel_left_aligned_verified && activity_cycle_verified,
        "Live dock replay missed panel alignment or activity bar cycle verification");
    check(dock_report.canvas_visible && dock_report.final_center.x==256.0 && dock_report.final_center.y==256.0 &&
        dock_report.final_zoom==1.0 && digest_bytes(read(project_path))==project_sha256,
        "Changing live dock positions modified the slide camera or the saved project");

    // 4. Live regression checks: clean tab switching (sync fast path), clickable slide
    //    breadcrumb switcher menu, and interactive toast overlay over right docked sidebar.
    {
        const auto cycle2_ini=directory/"cycle2-live.ini";
        write(cycle2_ini,"; qupathxx workspace layout v1\n; qupathxx language=en\n");
        auto cycle2_options=collection_controls_checks::options(cycle2_ini,"project");
        cycle2_options.width=1100;cycle2_options.height=800;
        auto cycle2_project=Project::open(project_path.u8string());
        const auto tab_one=ui::GuiSlideNavigation::tab_command(0,s1);
        const auto close_one=ui::GuiSlideNavigation::close_command(0,s1);
        const auto close_two=ui::GuiSlideNavigation::close_command(0,s2);
        const auto crumb_pick=std::string("slide/")+std::to_string(s2);
        bool switched_to_s1=false,toast_dismissed=false;
        bool post_error_once=false,posted_error=false;
        bool latest_is_error=false;
        ui::NotificationsTrace ntrace;
        struct NRestore {ui::NotificationsTrace* before=ui::notifications_trace;~NRestore(){ui::notifications_trace=before;}} nrestore;
        ui::notifications_trace=&ntrace;
        ntrace.before_frame=[&](ui::Notifications& notices) {
            if(post_error_once && !posted_error) {
                notices.post({ui::Severity::Error,"Annotations","Cycle 2 toast overlay regression"});
                posted_error=true;
            }
        };
        ntrace.after_frame=[&](ui::Notifications& notices) {
            const auto* cur=notices.current();
            latest_is_error=cur && cur->notice.severity==ui::Severity::Error;
        };
        trace.workflow.before_frame=[&](int number) {
            frame=number;
            if(!frame) {glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
            auto& io=ImGui::GetIO();
            if(frame==4 || frame==5)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiKey_P,frame==4);
            if(frame==7)io.AddInputCharactersUTF8("Slide Two");
            if(frame==10 || frame==11)io.AddKeyEvent(ImGuiKey_Enter,frame==10);

            if(frame==15) {
                const auto hit=row(ui::slide_tab_mount,tab_one);
                check(hit!=trace.layout.items.end(),"Missing Slide One tab before clean tab switch");
                pointer=hit->rect.GetCenter();
            }
            click_at(15,pointer,0);

            if(frame==22) {
                const auto c1=row(ui::slide_tab_mount,close_one);
                const auto c2=row(ui::slide_tab_mount,close_two);
                check(c1!=trace.layout.items.end() && c2!=trace.layout.items.end(),
                    "Clean tab close buttons vanished after HeaderMount::sync selection switch");
                const auto crumb=row("slide/breadcrumbs","slide");
                check(crumb!=trace.layout.items.end(),"Missing slide segment in breadcrumbs");
                pointer=crumb->rect.GetCenter();
            }
            click_at(22,pointer,0);

            if(frame==27) {
                const auto item=row("view menu",crumb_pick);
                check(item!=trace.layout.items.end(),"Breadcrumb slide switcher menu did not list Slide Two");
                pointer=item->rect.GetCenter();
            }
            click_at(27,pointer,0);

            if(frame==33)post_error_once=true;
            if(frame==35) {
                const auto btn=row("workbench/overlay",rmlui_visual::overlay_control_id("workbench-notice","dismiss-error"));
                check(btn!=trace.layout.items.end(),"Notice toast overlay Dismiss error button was not presented");
                check(btn->rect.Min.x>650.f && btn->rect.Min.y>500.f,
                    "Notice toast overlay was not anchored in bottom-right workbench space");
                pointer=btn->rect.GetCenter();
            }
            click_at(35,pointer,0);
        };
        trace.commands.after_frame=[&](const auto&,const auto&) {
            if(frame==19 && cycle2_project->active_image()==s1)switched_to_s1=true;
            if(frame==39) {
                const auto btn=row("workbench/overlay",rmlui_visual::overlay_control_id("workbench-notice","dismiss-error"));
                if(!latest_is_error && btn==trace.layout.items.end())toast_dismissed=true;
            }
        };
        const auto cycle2_report=run_project_gui(cycle2_project,42,
            (directory/"cycle2-live.ppm").u8string(),cycle2_options);
        check(switched_to_s1,"Clicking clean inactive tab did not switch active slide cleanly");
        check(cycle2_report.active_image==s2,"Slide breadcrumb switcher menu did not switch back to Slide Two");
        check(toast_dismissed,"Clicking Dismiss error on bottom-right toast overlay over docked sidebar did not dismiss error");
        check(cycle2_report.canvas_visible && cycle2_report.tiles_settled &&
            digest_bytes(read(project_path))==project_sha256,
            "Cycle 2 live checks disturbed canvas or saved project SHA-256");
    }
    // 5. Slide annotation breadcrumb Quick Pick, Status Bar Zoom Quick Pick,
    //    and live cursor pixel/micrometer status readout.
    {
        struct SurfaceScope {
            bool prev=std::exchange(ui::i18n::observe_surface_names,true);
            ~SurfaceScope(){ui::i18n::observe_surface_names=prev;}
        } surface_scope;
        const auto ux_ini=directory/"ux-live.ini";
        write(ux_ini,"; qupathxx workspace layout v1\n; qupathxx language=en\n");
        auto ux_options=collection_controls_checks::options(ux_ini,"project");
        ux_options.width=1100;ux_options.height=800;
        const auto ux_path=directory/"ux-slides.qpxproj";
        Project ux_src;
        const auto u1=ux_src.add_document(make_doc(90,40,20),"Slide One");
        auto u2_doc=make_doc(30,110,50);
        u2_doc->set_calibration(0.5,0.5);
        const auto ann1=u2_doc->add_rectangle({40,60,80,40},"Tumor ROI");
        const auto ann2=u2_doc->add_rectangle({320,280,60,80},"Stroma ROI");
        const auto u2=ux_src.add_document(u2_doc,"Slide Two");
        ux_src.set_active_image(u2);
        ux_src.set_view(u1,{{256,256},1.0,{}});
        ux_src.set_view(u2,{{256,256},1.0,{}});
        ux_src.save_new(ux_path.u8string());
        const auto ux_sha256=digest_bytes(read(ux_path));
        auto ux_project=Project::open(ux_path.u8string());

        const auto ann_pick=std::string("annotation/")+std::to_string(ann2);
        bool cursor_seen=false;
        ImVec2 canvas_center{};
        trace.workflow.before_frame=[&](int number) {
            frame=number;
            if(!frame) {glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
            if(frame==4) {
                const auto hit=row("slide/breadcrumbs","annotations");
                check(hit!=trace.layout.items.end(),"Missing annotations segment in breadcrumbs");
                pointer=hit->rect.GetCenter();
            }
            click_at(4,pointer,0);
            if(frame==9) {
                const auto item=row("view menu",ann_pick);
                check(item!=trace.layout.items.end(),"Annotation breadcrumb Quick Pick did not list "+std::to_string(ann2)+" ("+std::to_string(ann1)+")");
                pointer=item->rect.GetCenter();
            }
            click_at(9,pointer,0);
            if(frame==14) {
                const auto zoom_btn=std::find_if(trace.layout.items.begin(),trace.layout.items.end(),[](const auto& item) {
                    return item.surface=="status/Workbench" && item.command=="zoom";
                });
                check(zoom_btn!=trace.layout.items.end(),"Missing zoom button in Status Bar");
                pointer=zoom_btn->rect.GetCenter();
            }
            click_at(14,pointer,0);
            if(frame==19) {
                const auto item=row("view menu","zoom/200");
                check(item!=trace.layout.items.end(),"Status Bar Zoom Quick Pick did not list 200%");
                pointer=item->rect.GetCenter();
            }
            click_at(19,pointer,0);
            if(frame>=25 && frame<=29 && canvas_center.x>0 && canvas_center.y>0)
                ImGui::GetIO().AddMousePosEvent(canvas_center.x,canvas_center.y);
        };
        trace.commands.after_frame=[&](const auto&,const auto&) {
            if(frame==24)if(const auto* slide=ImGui::FindWindowByName("Slide"))
                canvas_center=slide->WorkRect.GetCenter();
            if(frame==29) {
                for(const auto& item:trace.layout.items) {
                    if(item.surface=="status/Workbench" && item.caption.rfind("X ",0)==0 &&
                            item.caption.find("px")!=std::string::npos &&
                            item.caption.find(ui::unit::um)!=std::string::npos) {
                        cursor_seen=true;
                        break;
                    }
                }
            }
        };
        const auto ux_report=run_project_gui(ux_project,32,(directory/"ux-live.ppm").u8string(),ux_options);
        check(ux_report.primary_selection==ann2,
            "Annotation breadcrumb Quick Pick did not select target annotation");
        check(std::abs(ux_report.final_center.x-350.0)<=1.0 && std::abs(ux_report.final_center.y-320.0)<=1.0,
            "Annotation breadcrumb Quick Pick did not center camera on selected annotation");
        check(std::abs(ux_report.final_zoom-2.0)<1e-6,
            "Status Bar Zoom Quick Pick did not apply 200% zoom");
        check(cursor_seen,
            "Status Bar did not display live calibrated cursor coordinates over slide canvas");
        check(digest_bytes(read(ux_path))==ux_sha256,
            "Quick Pick or status bar controls mutated saved project SHA-256");
    }
    std::cout<<"Context keys/when, layout v4, swapped sidebars, side Panel, N-way editor grid, sash resize, breadcrumbs, clean tab sync, toast overlay, exact RGB, camera & SHA-256 passed\n";
}
}
