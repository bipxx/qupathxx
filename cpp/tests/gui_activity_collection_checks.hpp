#pragma once

#include "../gui_activity_collection.hpp"

namespace activity_collection_checks {
using namespace qpx;
using Panel=ui::BottomPanel;

inline void run(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,GuiOptions options) {
    const auto layout=directory/"activity.ini";
    options.layout_path=layout.u8string();
    options.width=1440;
    options.height=1000;
    options.ui_scale=2;
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=fr\n"
        "; qupathxx sidebar=project\n; qupathxx panel-height=600\n");
    const auto first=std::filesystem::absolute(directory/"ROI report % & summary.csv").lexically_normal();
    const auto second=std::filesystem::absolute(directory/"Other report.csv").lexically_normal();
    write(first,"id,area\n17,36\n");
    write(second,"id,area\n23,81\n");
    const auto saved=read(std::filesystem::u8path(project->path()));
    const auto generation=project->generation();
    const auto row=[](std::string_view id={}) {
        return rmlui_visual::collection_control_id(Panel::activity,id);
    };
    const auto focus_content=rmlui_visual::view_header_id(rmlui_visual::ViewHeaderAction::Command,Panel::focus_content_command);
    const auto panel_menu=rmlui_visual::view_header_id(rmlui_visual::ViewHeaderAction::Menu,Panel::activity);
    workbench_action_checks::TraceScope observed;
    ui::NotificationsTrace notices;
    struct Restore {
        ui::NotificationsTrace* trace=ui::notifications_trace;
        bool names=std::exchange(ui::i18n::observe_surface_names,true);
        decltype(ui::shell_open_override) open=ui::shell_open_override;
        ~Restore(){ui::notifications_trace=trace;ui::i18n::observe_surface_names=names;ui::shell_open_override=open;}
    } restore;
    ui::notifications_trace=&notices;
    std::string clipboard,opened;
    ui::shell_open_override=[&](const std::string& path){opened=path;};

    const auto item=[&](std::string_view command,std::string_view surface={}) {
        return std::find_if(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& entry) {
            return entry.command==command && (surface.empty() || entry.surface==surface);
        });
    };
    const auto visible=[&](std::string_view command) {return item(command)!=observed.layout.items.end();};
    const auto details=[&](std::string_view text) {
        return std::any_of(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& entry) {
            return entry.surface=="panel/Notifications" && entry.kind==ui::LayoutKind::Caption &&
                entry.caption.find(text)!=std::string::npos;
        });
    };
    struct Click {int start;std::string command,surface;};
    const std::array clicks={Click{7,"Activity",{}},Click{17,row("2"),{}},
        Click{40,"Open folder","panel/Notifications"},Click{47,panel_menu,"panel/header"},
        Click{52,focus_content,"view menu"}};
    int frame=0;
    ImVec2 point;
    ImRect selected_row;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0) {
            glfwSwapInterval(0);
            io.ConfigInputTrickleEventQueue=false;
            auto& platform=ImGui::GetPlatformIO();
            platform.Platform_ClipboardUserData=&clipboard;
            platform.Platform_SetClipboardTextFn=[](ImGuiContext* ctx,const char* text) {
                *static_cast<std::string*>(ctx->PlatformIO.Platform_ClipboardUserData)=text;
            };
        }
        for(const auto& click:clicks) {
            const int moment=frame-click.start;
            if(moment<0 || moment>2)continue;
            if(moment==0) {
                const auto hit=item(click.command,click.surface);
                check(hit!=observed.layout.items.end(),"Activity control not rendered: "+click.command);
                point=hit->rect.GetCenter();
            }
            io.AddMousePosEvent(point.x,point.y);
            if(moment>0)io.AddMouseButtonEvent(0,moment==1);
        }
        switch(frame) {
        case 25:case 26:io.AddKeyEvent(ImGuiKey_DownArrow,frame==25);break;
        case 28:case 29:io.AddKeyEvent(ImGuiKey_Enter,frame==28);break;
        case 32:case 33:io.AddKeyEvent(ImGuiKey_Tab,frame==32);break;
        case 36:case 37:io.AddKeyEvent(ImGuiKey_Enter,frame==36);break;
        case 58:case 59:io.AddKeyEvent(ImGuiKey_End,frame==58);break;
        case 61:case 62:io.AddKeyEvent(ImGuiKey_Enter,frame==61);break;
        }
    };
    notices.before_frame=[&](ui::Notifications& history) {
        if(frame==14) {
            history.post({ui::Severity::Warning,"Tables","Stored <ROI> & %s",first.u8string()});
            history.post({ui::Severity::Success,"Tables","Other result",second.u8string()});
            history.post({ui::Severity::Info,"Project","Newest before refresh",{}});
        }
        if(frame==22)history.post({ui::Severity::Info,"Project","New notice while inspecting",{}});
        if(frame==45) {
            history.post({ui::Severity::Warning,"Tables","Retained <ROI> & %s",first.u8string()});
            for(int i=6;i<=54;++i)history.post({ui::Severity::Info,"Project","Notice "+std::to_string(i),{}});
        }
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==11)check(visible(row()) && details("Aucune notification dans cette session."),
            "The docked Activity did not show its localized shared empty state");
        if(frame==15)check(visible(row("3")) && details("Newest before refresh"),"The newest notice did not become selected");
        if(frame==21 || frame==27)check(details(second.u8string()),"Selecting or focusing a row changed the wrong detail");
        if(frame==23)check(visible(row("4")) && details(second.u8string()),"Inserting a notice lost the selected row");
        if(frame==30)check(details("Stored <ROI> & %s") && details(first.u8string()),
            "Keyboard selection lost the original notice ID or unformatted native text");
        if(frame==35) {
            const auto& context=*ImGui::GetCurrentContext();
            check(context.NavWindow && std::strstr(context.NavWindow->Name,"Notification details") &&
                context.NavId && context.NavCursorVisible,"Tab did not give visible keyboard focus to the notice actions");
        }
        if(frame==38)check(clipboard==first.u8string(),"Tab and Enter did not copy the selected notice's exact path");
        if(frame==43)check(!opened.empty() && std::filesystem::equivalent(std::filesystem::u8path(opened),first.parent_path()),
            "Open folder did not use the selected notice's native path");
        if(frame==46)check(!visible(row("1")) && !visible(row("5")) && details("Notice 54"),
            "Eviction left a stale selection or exposed an offscreen row");
        if(frame==64) {
            const auto oldest=item(row("5"));
            check(oldest!=observed.layout.items.end() && details("Retained <ROI> & %s") && details(first.u8string()),
                "Focus panel content and End did not reach the oldest retained notice");
            selected_row=oldest->rect;
        }
    };
    const auto capture=directory/"activity.ppm";
    const auto report=run_project_gui(project,67,capture.u8string(),options);
    check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
        std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5,"Activity changed the slide camera");
    check(project->generation()==generation && read(std::filesystem::u8path(project->path()))==saved,
        "Activity modified the project");
    std::ifstream pixels(capture,std::ios::binary);
    std::string magic;
    int width,height,range;
    pixels>>magic>>width>>height>>range;
    pixels.get();
    const auto pixel_start=pixels.tellg();
    const auto x=static_cast<int>(report.canvas_content_bounds.x+40);
    const auto y=static_cast<int>(report.canvas_content_bounds.y+40);
    check(magic=="P6" && range==255 && x>=0 && x<width && y>=0 && y<height,"Activity replay did not capture the slide");
    pixels.seekg(static_cast<std::streamoff>(3*(y*width+x)),std::ios::cur);
    std::array<unsigned char,3> pixel{};
    pixels.read(reinterpret_cast<char*>(pixel.data()),pixel.size());
    check(pixel==std::array<unsigned char,3>{30,120,210},"Activity compositing changed the exact slide RGB");
    int text_pixels=0;
    const int left=std::max(0,static_cast<int>(selected_row.Min.x+8));
    const int right=std::min(width,static_cast<int>(selected_row.Max.x-24));
    std::vector<unsigned char> scanline(static_cast<std::size_t>(std::max(0,right-left))*3);
    for(int line=std::max(0,static_cast<int>(selected_row.Min.y+5));
        line<std::min(height,static_cast<int>(selected_row.Max.y-5));++line) {
        pixels.seekg(pixel_start+static_cast<std::streamoff>(3*(line*width+left)));
        pixels.read(reinterpret_cast<char*>(scanline.data()),scanline.size());
        for(std::size_t i=0;i<scanline.size();i+=3)
            if(scanline[i]>140 && scanline[i+1]>140 && scanline[i+2]>140)++text_pixels;
    }
    check(text_pixels>20,"The Activity row has rendered bounds but its text is covered");
    bool reopened=false;
    observed.workflow.before_frame={};
    notices.before_frame={};
    observed.commands.after_frame=[&](const auto&,const auto&){reopened|=visible(row());};
    run_project_gui(project,8,{},options);
    check(reopened && read(std::filesystem::u8path(project->path()))==saved,
        "Reopening a saved Activity Panel lost its empty session state or changed the project");
    std::cout<<"Activity empty state, stable selection, keyboard scroll, history eviction, exact path actions and reopen passed. Camera, RGB and project unchanged\n";
}
}
