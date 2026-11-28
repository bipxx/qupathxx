#pragma once

namespace panel_alignment_checks {
using namespace qpx;
using Panel=ui::BottomPanel;

inline void run(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,GuiOptions options) {
    const auto layout_path=directory/"panel-alignment.ini";
    const auto project_path=std::filesystem::u8path(project->path());
    const auto saved=read(project_path);
    const auto generation=project->generation();
    options.inputs.clear();
    options.layout_path=layout_path.u8string();
    options.ui_scale=2;options.width=2240;options.height=1000;
    write(layout_path,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx panel-open=1\n");

    workbench_action_checks::TraceScope observed;
    const auto* project_window="Project###Project and objects";
    const auto* workflow_window="Workflow###Measurements and jobs";
    const auto panel_body=[](bool previous=false)->const ImGuiWindow* {
        const auto* context=ImGui::GetCurrentContext();
        for(auto* window:context->Windows)
            if(window->LastFrameActive>=context->FrameCount-(previous?1:0) && window->ParentWindow &&
                window->ParentWindow->ID==ImHashStr("Workspace") &&
                std::strstr(window->Name,"###Workbench Bottom Panel"))return window;
        return nullptr;
    };
    const auto matches_edge=[](float first,float second){return std::abs(first-second)<=4.f;};
    const auto bottom=[](const ImGuiWindow* window){return window->Pos.y+window->Size.y;};
    int frame=0;
    float full_sidebar_bottom=0,initial_editor_top=0,resized_top=0;
    ImVec2 pointer;
    const auto invoke_header=[&](int start,ui::CommandId command) {
        if(frame<start || frame>start+2)return;
        if(frame==start) {
            const auto id=rmlui_visual::view_header_id(rmlui_visual::ViewHeaderAction::Command,ui::action_id(command));
            const auto hit=std::find_if(observed.layout.items.begin(),observed.layout.items.end(),
                [&](const auto& row){return row.surface=="panel/header" && row.command==id;});
            check(hit!=observed.layout.items.end(),"Panel header control is missing after alignment");
            pointer=hit->rect.GetCenter();
        }
        auto& io=ImGui::GetIO();
        io.AddMousePosEvent(pointer.x,pointer.y);
        if(frame>start)io.AddMouseButtonEvent(0,frame==start+1);
    };
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        const auto invoke_palette=[&](int start,const char* action) {
            if(frame==start || frame==start+1)
                workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==start);
            if(frame==start+4)io.AddInputCharactersUTF8(action);
            if(frame==start+8 || frame==start+9)io.AddKeyEvent(ImGuiKey_Enter,frame==start+8);
        };
        invoke_palette(7,Panel::editor_width_command);
        invoke_palette(61,Panel::full_width_command);
        invoke_palette(76,Panel::editor_width_command);
        if(frame>=22 && frame<=25) {
            if(frame==22) {
                const auto* panel=panel_body(true);
                check(panel!=nullptr,"Panel is unavailable for resize");
                pointer={panel->Pos.x+panel->Size.x*.5f,panel->Pos.y-6};
            }
            io.AddMousePosEvent(pointer.x,pointer.y-(frame>=24?54.f:0.f));
            if(frame==23 || frame==25)io.AddMouseButtonEvent(0,frame==23);
        }
        invoke_header(30,ui::CommandId::Header_MaximizePanel);
        invoke_header(38,ui::CommandId::Header_MaximizePanel);
        invoke_header(46,ui::CommandId::Header_TogglePanel);
        if(frame==54 || frame==55) {
            io.AddKeyEvent(ImGuiMod_Ctrl,frame==54);
            io.AddKeyEvent(ImGuiMod_Alt,frame==54);
            io.AddKeyEvent(ImGuiKey_J,frame==54);
        }
    };

    const auto geometry=[&](bool editor_width,bool open=true) {
        const auto* slide=ImGui::FindWindowByName("Slide");
        const auto* primary=ImGui::FindWindowByName(project_window);
        const auto* secondary=ImGui::FindWindowByName(workflow_window);
        check(slide && primary && secondary && slide->DockNode && primary->DockNode && secondary->DockNode,
            "Panel alignment must keep both sidebars and the slide docked");
        const auto* body=panel_body();
        if(!open) {
            check(!body && matches_edge(bottom(primary),bottom(slide)) && matches_edge(bottom(secondary),bottom(slide)),
                "Closing the Panel did not return the reserved space to the editor");
            return 0.f;
        }
        check(body!=nullptr,"The aligned Panel did not draw its content");
        const auto left=editor_width?slide->Pos.x:primary->Pos.x;
        const auto right_edge=[](const ImGuiWindow* window){return window->Pos.x+window->Size.x;};
        const auto right=right_edge(editor_width?slide:secondary);
        check(matches_edge(body->Pos.x,left) && matches_edge(right_edge(body),right),
            "Panel edges at frame "+std::to_string(frame)+" were "+std::to_string(body->Pos.x)+" and "+
            std::to_string(right_edge(body))+". Expected "+std::to_string(left)+" and "+std::to_string(right));
        const auto side_bottom=editor_width?bottom(body):bottom(slide);
        const auto spacing=6*ui::design::scale()+(editor_width?ImGui::GetStyle().DockingSeparatorSize:0);
        check(matches_edge(bottom(primary),side_bottom) && matches_edge(bottom(secondary),side_bottom) &&
            bottom(slide)<=body->Pos.y && body->Pos.y-bottom(slide)<=spacing+1.f,
            "Dock heights at frame "+std::to_string(frame)+". Sidebars end at "+std::to_string(bottom(primary))+
            " and "+std::to_string(bottom(secondary))+" instead of "+std::to_string(side_bottom)+
            ". Slide ends at "+std::to_string(bottom(slide))+" and Panel starts at "+std::to_string(body->Pos.y));
        if(editor_width && full_sidebar_bottom)check(bottom(primary)>full_sidebar_bottom+40,
            "The editor-width Panel did not return vertical space to the sidebars");
        return body->Pos.y;
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==5) {
            geometry(false);
            full_sidebar_bottom=bottom(ImGui::FindWindowByName(project_window));
        }
        if(frame==19)initial_editor_top=geometry(true);
        if(frame==27) {
            resized_top=geometry(true);
            check(initial_editor_top-resized_top>=40,"The native Panel splitter did not resize the editor-width Panel");
        }
        if(frame==35)check(geometry(true)<resized_top-50,"Maximizing the editor-width Panel did not free space for its content");
        if(frame==43 || frame==58 || frame==89)
            check(matches_edge(geometry(true),resized_top),"Restoring the Panel lost its resized height");
        if(frame==51)geometry(true,false);
        if(frame==73)geometry(false);
    };
    const auto verify_camera=[&](const GuiReport& report) {
        check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
            std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5 &&
            project->generation()==generation && read(project_path)==saved,
            "Panel alignment changed the slide camera or saved project");
    };
    const auto capture=directory/"panel-alignment.ppm";
    const auto report=run_project_gui(project,91,capture.u8string(),options);
    verify_camera(report);
    std::ifstream stream(capture,std::ios::binary);
    std::string magic;int width=0,height=0,range=0;
    stream>>magic>>width>>height>>range;stream.get();
    const int x=static_cast<int>(report.canvas_content_bounds.x+40),y=static_cast<int>(report.canvas_content_bounds.y+40);
    check(magic=="P6" && range==255 && x>=0 && x<width && y>=0 && y<height,"No valid slide sample at editor width");
    stream.seekg(static_cast<std::streamoff>(3*(y*width+x)),std::ios::cur);
    std::array<unsigned char,3> rgb{};
    stream.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
    check(rgb==std::array<unsigned char,3>{30,120,210},"Panel alignment affected the composited slide RGB");

    auto portable=read(layout_path);
    check(portable.find("view-layout=rmlui-visual-layout/2 editor ")!=std::string::npos &&
        portable.find("Workbench Panel reservation")==std::string::npos,"The layout did not save the portable alignment");
    const auto native=portable.find("\n[");
    check(native!=std::string::npos,"The layout did not save native docking preferences");
    portable.resize(native+1);
    write(layout_path,portable);
    observed.workflow.before_frame=[&](int number){frame=number;if(!number)glfwSwapInterval(0);};
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==8)check(matches_edge(geometry(true),resized_top),"Portable reopen lost Panel alignment or its height");
    };
    verify_camera(run_project_gui(project,10,{},options));
    std::cout<<"Panel at 200%: palette alignment commands, both sidebars, resize, maximize, reopen, portable restore, exact RGB, camera and project passed\n";
}

}
