#pragma once

#include "../gui_bottom_panel.hpp"
#include <set>

namespace view_header_checks {
using namespace qpx;
using Action=rmlui_visual::ViewHeaderAction;
using Panel=ui::BottomPanel;

inline void run(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,GuiOptions options) {
    constexpr const char* layout_name="contributed-panel.ini";
    options.layout_path=(directory/layout_name).u8string();
    options.inputs={workbench_action_checks::key(3,GuiInputKind::SelectAllKey)};
    options.ui_scale=2;options.width=1440;options.height=940;
    write(directory/layout_name,"; qupathxx workspace layout v1\n; qupathxx language=fr\n"
        "; qupathxx sidebar=project\n; qupathxx panel-open=1\n; qupathxx panel-view=results\n");
    const auto saved=read(std::filesystem::u8path(project->path()));
    const auto generation=project->generation();
    workbench_action_checks::TraceScope observed;
    struct SurfaceNames {
        bool previous=std::exchange(ui::i18n::observe_surface_names,true);
        ~SurfaceNames(){ui::i18n::observe_surface_names=previous;}
    } names;

    struct Step {Action action;const char* target;};
    constexpr std::array steps={
        Step{Action::View,Panel::selection},Step{Action::Menu,Panel::selection},
        Step{Action::Earlier,Panel::selection},Step{Action::Menu,Panel::selection},Step{Action::Collapse,Panel::selection},
        Step{Action::View,Panel::selection},Step{Action::Menu,Panel::selection},
        Step{Action::Move,Panel::activity_container},Step{Action::View,Panel::activity},
        Step{Action::View,Panel::selection},Step{Action::Menu,Panel::selection},Step{Action::Command,Panel::focus_content_command},
        Step{Action::Container,Panel::container},Step{Action::Container,Panel::activity_container}
    };
    const auto rows=[&](std::string_view surface) {
        return std::any_of(observed.layout.items.begin(),observed.layout.items.end(),
            [&](const auto& item){return item.surface==surface;});
    };
    const auto control=[&](Action action,const char* target) {
        const auto id=rmlui_visual::view_header_id(action,target);
        const auto* surface=action==Action::Earlier || action==Action::Collapse || action==Action::Move ||
            action==Action::Command?"view menu":"panel/header";
        return std::find_if(observed.layout.items.begin(),observed.layout.items.end(),
            [&](const auto& row){return row.surface==surface && row.command==id;});
    };
    int frame=0;
    ImVec2 point;
    float expanded=0;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        const int index=(frame-7)/5,moment=(frame-7)%5;
        auto& io=ImGui::GetIO();
        if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame<7 || index>=static_cast<int>(steps.size()) || moment>2)return;
        const auto& step=steps[index];
        if(moment==0) {
            const auto hit=control(step.action,step.target);
            if(hit==observed.layout.items.end()) {
                std::string rendered;
                for(const auto& item:observed.layout.items)if(item.surface=="panel/header")
                    rendered+=" / "+item.command+" "+std::to_string(item.rect.Min.x)+","+std::to_string(item.rect.Min.y)+
                        " "+std::to_string(item.rect.GetWidth())+"x"+std::to_string(item.rect.GetHeight());
                throw std::runtime_error("Contributed panel control unavailable: "+rmlui_visual::view_header_id(step.action,step.target)+rendered);
            }
            point=hit->rect.GetCenter();
        }
        io.AddMousePosEvent(point.x,point.y);
        if(moment==1 || moment==2)io.AddMouseButtonEvent(0,moment==1);
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame<10 || (frame-10)%5!=0)return;
        const int index=(frame-10)/5;
        const auto* slide=ImGui::FindWindowByName("Slide");
        check(slide!=nullptr,"Contributed panel replay lost the Slide editor");
        std::set<float> lines;
        for(const auto& item:observed.layout.items)
            if(item.surface=="panel/header")lines.insert(item.rect.GetCenter().y);
        check(lines.size()<=2,"Panel actions added another header row");
        if(index==0) {
            check(rows("panel/Selection"),"Contributed Selection has no mounted native body");
            const auto tab=control(Action::View,Panel::selection);
            check(tab!=observed.layout.items.end() &&
                tab->rect.GetWidth()>=ImGui::CalcTextSize(tab->caption.c_str()).x*.8f,
                "The rendered Selection label was clipped at 200% scale");
            expanded=slide->Size.y;
        }
        if(index==2) {
            const auto selection=control(Action::View,Panel::selection),jobs=control(Action::View,Panel::jobs);
            check(selection!=observed.layout.items.end() && jobs!=observed.layout.items.end() && selection<jobs,
                "The rendered selection tab did not reorder before Jobs");
        }
        if(index==1) {
            const auto menu=control(Action::Earlier,Panel::selection),anchor=control(Action::Menu,Panel::selection);
            check(menu!=observed.layout.items.end() && anchor!=observed.layout.items.end() && !rows("quick pick") &&
                std::abs(menu->rect.Max.x-anchor->rect.Max.x)<64 &&
                (menu->rect.Min.y>=anchor->rect.Max.y || menu->rect.Max.y<=anchor->rect.Min.y),
                "The Panel actions did not open in a local menu attached to the active view");
        }
        if(index==4)check(!rows("panel/Selection") && slide->Size.y>expanded+20,
            "Collapsing Selection must hide its body and return viewer space");
        if(index==5 || index==7 || index==13)check(rows("panel/Selection"),"Moving or revealing Selection lost its mounted body");
        if(index==7)check(control(Action::View,Panel::activity)!=observed.layout.items.end() &&
            control(Action::View,Panel::jobs)==observed.layout.items.end(),"Selection did not move into the Activity container");
        if(index==8)check(rows("panel/Notifications"),"The contributed Activity container did not mount Notifications");
        if(index==11) {
            const auto* focus=ImGui::GetCurrentContext()->NavWindow;
            check(focus && std::strstr(focus->Name,"Panel body"),"The shared header could not hand focus to native view content");
        }
        if(index==12)check(control(Action::View,Panel::jobs)!=observed.layout.items.end() &&
            control(Action::View,Panel::selection)==observed.layout.items.end(),"Changing containers lost the Analysis tabs or changed the moved view's owner");
    };
    const auto camera=[&](const GuiReport& report) {
        check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
            std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5,"Container interaction changed the slide camera");
        check(project->generation()==generation && read(std::filesystem::u8path(project->path()))==saved,
            "Container interaction changed saved project data");
    };
    const auto capture=directory/"contributed-panel.ppm";
    const auto report=run_project_gui(project,static_cast<int>(8+5*steps.size()),capture.u8string(),options);
    camera(report);
    std::ifstream stream(capture,std::ios::binary);
    std::string magic;int width,height,range;
    stream>>magic>>width>>height>>range;stream.get();
    const auto sample=report.canvas_content_bounds;
    const int x=static_cast<int>(sample.x+40), y=static_cast<int>(sample.y+40);
    check(magic=="P6" && range==255 && x>=0 && x<width && y>=0 && y<height,"No valid slide sample in the panel replay");
    stream.seekg(static_cast<std::streamoff>(3*(y*width+x)),std::ios::cur);
    std::array<unsigned char,3> pixel{};
    stream.read(reinterpret_cast<char*>(pixel.data()),pixel.size());
    check(pixel==std::array<unsigned char,3>{30,120,210},"Contributed header compositing altered the slide RGB");

    auto portable=read(directory/layout_name);
    const auto native=portable.find("\n[");
    check(native!=std::string::npos,"Panel replay did not save native geometry alongside the portable state");
    portable.resize(native+1);
    write(directory/layout_name,portable);
    observed.workflow.before_frame={};
    bool reopened=false;
    observed.commands.after_frame=[&](const auto&,const auto&) {
        reopened=rows("panel/Selection") && control(Action::View,Panel::activity)!=observed.layout.items.end() &&
            control(Action::View,Panel::jobs)==observed.layout.items.end();
    };
    options.width=1024;options.ui_scale=1.5;
    camera(run_project_gui(project,15,{},options));
    check(reopened,"The narrower portable reopen lost the selected moved view");
    std::cout<<"Shared Panel header at French 200%: contributed views and containers, reorder, collapse, move, native focus, portable reopen, RGB and camera passed\n";
}

}
