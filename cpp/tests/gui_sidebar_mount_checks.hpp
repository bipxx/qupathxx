#pragma once

#include "../gui_preferences.hpp"

namespace sidebar_mount_checks {
using namespace qpx;

inline void run(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,GuiOptions options) {
    using rmlui_visual::ViewHeaderAction;
    const auto id=[](std::string_view mount,std::string_view view) {
        return rmlui_visual::view_mount_control_id(mount,rmlui_visual::view_header_id(ViewHeaderAction::View,view));
    };
    const auto source=std::filesystem::u8path(project->path());
    const auto bytes=read(source);
    const auto generation=project->generation();
    const auto object=project->document(project->active_image())->objects().begin()->first;
    const auto layout=directory/"sidebar-mounts.ini";
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n");
    options.layout_path=layout.u8string();
    options.inputs.clear();
    workbench_action_checks::TraceScope observed;
    const auto tab=[&](std::string_view mount,std::string_view view) -> const ui::LayoutItem* {
        const std::string command=id(mount,view);
        for(const auto& item:observed.layout.items)
            if(item.surface=="sidebar/header" && item.command==command)return &item;
        return nullptr;
    };
    const auto window=[](const char* name) {return ImGui::FindWindowByID(ImHashStr(name));};
    const auto selected=[&](const char* name) {
        const auto* body=window(name);
        return body && body->Active && !body->SkipItems;
    };
    constexpr auto project_pane="Project###Project and objects";
    constexpr auto image_pane="Image###Image and display";
    constexpr auto annotations_pane="Annotations###Annotations";
    constexpr auto workflow_pane="Workflow###Measurements and jobs";
    int frame=0;
    ImVec2 pointer;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==5) {
            const auto* image=tab("project","image");
            check(image!=nullptr,"The active primary dock lost its Image tab");
            pointer=image->rect.GetCenter();
        }
        if(frame==44) {
            const auto* annotation=tab("annotations","annotations");
            check(annotation!=nullptr,"The moved view must mount as a secondary tab");
            const auto close=std::find_if(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& item) {
                return item.caption=="Close panel" && item.window==window(annotations_pane)->RootWindow->Name &&
                    item.rect.Min.x>=annotation->rect.Max.x;
            });
            check(close!=observed.layout.items.end(),"The mounted inspector lost the close action");
            pointer=close->rect.GetCenter();
        }
        if(frame==51) {
            const float row=ui::design::metrics.activity_row*ui::design::scale();
            pointer={row*.5f,ImGui::GetFrameHeight()+row*3.5f};
        }
        for(const int start:{5,44,51}) {
            if(frame<start || frame>start+2)continue;
            io.AddMousePosEvent(pointer.x,pointer.y);
            if(frame>start)io.AddMouseButtonEvent(0,frame==start+1);
        }
        switch(frame) {
        case 10:case 11:case 16:case 17:io.AddKeyEvent(ImGuiKey_Tab,frame==10 || frame==16);break;
        case 13:case 14:case 18:case 19:io.AddKeyEvent(ImGuiKey_Enter,frame==13 || frame==18);break;
        case 21:case 22:workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==21);break;
        case 24:io.AddInputCharactersUTF8("MoveView");break;
        case 30:io.AddInputCharactersUTF8("Annotations");break;
        case 36:io.AddInputCharactersUTF8("Dock on right");break;
        case 27:case 33:case 39:io.AddKeyEvent(ImGuiKey_Enter,true);break;
        case 28:case 34:case 40:io.AddKeyEvent(ImGuiKey_Enter,false);break;
        }
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==4) {
            const auto* left=tab("project","project");
            const auto* right=tab("workflow","workflow");
            check(left && right && left->rect.Max.x<right->rect.Min.x && selected(project_pane) && selected(workflow_pane),
                "Primary and secondary inspectors must mount together");
        }
        if(frame==9)check(selected(image_pane) && selected(workflow_pane),
            "Pointer selection failed to switch only the primary dock group");
        if(frame==15)check(selected(annotations_pane) && selected(workflow_pane),
            "Tab and Enter failed to switch only the primary dock group");
        if(frame==43)check(tab("annotations","workflow") && !tab("project","annotations") &&
            selected(annotations_pane) && window(annotations_pane)->DockId==window(workflow_pane)->DockId,
            "Move View failed to mount Annotations beside Workflow");
        if(frame==49)check(!tab("annotations","annotations") && selected(workflow_pane),
            "Closing the selected sidebar tab failed to reveal Workflow");
        if(frame>=55)check(tab("annotations","annotations") && selected(annotations_pane),
            "The reordered Activity destination failed to reopen Annotations");
    };
    const auto camera=[&](const GuiReport& report) {
        check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
            std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5,
            "Sidebar interaction changed the slide camera");
        check(project->generation()==generation && read(source)==bytes,"Sidebar interaction changed saved project data");
    };
    const auto keyboard=run_project_gui(project,60,{},options);
    check(keyboard.selected_ids==std::vector<std::uint64_t>{object} && keyboard.primary_selection==object,
        "Tab from the last sidebar tab and Enter did not select the exact annotation in the view body");
    camera(keyboard);
    auto portable=read(layout);
    const auto native=portable.find("\n[");
    check(native!=std::string::npos,"Sidebar replay saved native geometry with its portable layout");
    portable.resize(native+1);
    ui::GuiPreferences preferences;
    preferences.read_workspace(portable);
    const auto old_settings=preferences.workspace_header();
    const auto settings_pos=portable.find(old_settings);
    check(settings_pos!=std::string::npos && preferences.language()=="en",
        "Sidebar replay saved its typed settings alongside the portable layout");
    check(preferences.change(ui::SettingScope::Workspace,false,ui::language_setting,std::string("fr")),
        "Could not set French in the portable layout settings");
    portable.replace(settings_pos,old_settings.size(),preferences.workspace_header());
    write(layout,portable);
    options.width=1440;options.height=940;options.ui_scale=2;
    std::array<ImRect,2> boxes{};
    const auto overflow=rmlui_visual::view_mount_control_id("annotations",rmlui_visual::view_header_id(ViewHeaderAction::Overflow,{}));
    const auto at=[&](std::string_view surface,std::string_view command) -> const ui::LayoutItem* {
        for(const auto& item:observed.layout.items)
            if(item.surface==surface && item.command==command)return &item;
        return nullptr;
    };
    const auto menu=[&](std::string_view view) {
        return at("view menu",rmlui_visual::view_header_id(ViewHeaderAction::View,view));
    };
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==5) {
            const auto* annotation=tab("annotations","annotations");
            check(annotation!=nullptr,"The restored group must keep its selected tab reachable");
            pointer=annotation->rect.GetCenter();
        }
        if(frame>=5 && frame<=7) {
            io.AddMousePosEvent(pointer.x,pointer.y);
            if(frame>5)io.AddMouseButtonEvent(0,frame==6);
        }
        if(frame>=10)io.AddMousePosEvent(3,ImGui::GetIO().DisplaySize.y-4);
        switch(frame) {
        case 10:case 11:case 30:case 31:io.AddKeyEvent(ImGuiKey_Tab,frame==10 || frame==30);break;
        case 13:case 20:case 24:case 33:case 37:io.AddKeyEvent(ImGuiKey_Enter,true);break;
        case 14:case 21:case 25:case 34:case 38:io.AddKeyEvent(ImGuiKey_Enter,false);break;
        case 16:case 17:io.AddKeyEvent(ImGuiKey_Escape,frame==16);break;
        }
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        const auto* left=tab("project","project");
        const auto* more=at("sidebar/header",overflow);
        if(frame==4 || frame==44) {
            const auto* right=tab("annotations","annotations");
            check(left && right && more && !tab("project","annotations") && !tab("annotations","workflow") &&
                left->rect.Max.x<right->rect.Min.x && right->rect.Max.x<=more->rect.Min.x &&
                selected(project_pane) && selected(annotations_pane),
                "The reopened secondary group lost its selected tab or local overflow");
            boxes={left->rect,right->rect};
        }
        if(frame==15 || frame==22) {
            const auto* workflow=menu("workflow");
            check(workflow && more && workflow->caption=="Flux de travail" &&
                workflow->rect.Min.y>=more->rect.Max.y && workflow->rect.Min.y-more->rect.Max.y<44 &&
                std::abs(workflow->rect.Max.x-more->rect.Max.x)<64 && selected(annotations_pane),
                "Keyboard overflow did not show the full Workflow title beside its button");
        }
        if(frame==18)check(!menu("workflow") && selected(annotations_pane),"Escape changed the mounted view");
        if(frame==28)check(selected(workflow_pane) && selected(project_pane) &&
            window(annotations_pane)->DockId==window(workflow_pane)->DockId,"Overflow selected the wrong view or changed its dock");
        if(frame==35)check(menu("annotations") && selected(workflow_pane),
            "Switching by overflow did not restore keyboard focus to the newly selected tab");
    };
    const auto capture=directory/"mounted-sidebars.ppm";
    const auto report=run_project_gui(project,47,capture.u8string(),options);
    camera(report);
    std::ifstream stream(capture,std::ios::binary);
    std::string magic;int width,height,range;
    stream>>magic>>width>>height>>range;stream.get();
    const std::vector<unsigned char> rgb{std::istreambuf_iterator<char>(stream),{}};
    check(magic=="P6" && range==255 && rgb.size()==static_cast<std::size_t>(width)*height*3,
        "Valid framebuffer capture for the restored sidebars");
    const auto canvas=report.canvas_content_bounds;
    const auto x=static_cast<int>(canvas.x+45),y=static_cast<int>(canvas.y+85);
    check(x>0 && x<width && y>0 && y<height,"Slide sample fits the restored editor");
    const auto* pixel=rgb.data()+3*(y*width+x);
    check(pixel[0]==30 && pixel[1]==120 && pixel[2]==210,"Sidebar rendering altered scientific RGB");
    for(const auto& box:boxes) {
        check(box.GetWidth()>60 && box.GetHeight()>40 && box.Min.x>=0 && box.Min.y>=0 &&
            box.Max.x<=width && box.Max.y<=height,"A restored tab clipped its control at 200% scale");
        std::size_t ink=0;
        for(int yy=static_cast<int>(box.Min.y)+4;yy<static_cast<int>(box.Max.y)-4;++yy)
            for(int xx=static_cast<int>(box.Min.x)+4;xx<static_cast<int>(box.Max.x)-4;++xx) {
                const auto* p=rgb.data()+3*(yy*width+xx);
                if(p[0]>145 && p[1]>145 && p[2]>145)++ink;
            }
        check(ink>40,"A retained sidebar label did not reach the native framebuffer");
    }
    std::cout<<"Native sidebar mounts, French 200% portable restore and local overflow, Escape and selected-view focus, exact camera, project and RGB passed\n";
}
}
