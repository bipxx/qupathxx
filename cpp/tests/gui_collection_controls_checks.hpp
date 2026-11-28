#pragma once

#include "../gui_desktop_context.hpp"

namespace collection_controls_checks {
using namespace qpx;
using workbench_action_checks::physical;

struct Replay {
    workbench_action_checks::TraceScope trace;
    bool old_names=std::exchange(ui::i18n::observe_surface_names,true);
    std::optional<ImVec2> pointer;
    int frame=0;

    ~Replay() {ui::i18n::observe_surface_names=old_names;}

    const ui::LayoutItem* find(std::string_view surface,std::string_view command) const {
        for(const auto& item:trace.layout.items)
            if(item.surface==surface && item.command==command)return &item;
        return nullptr;
    }

    void begin(int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(pointer)io.AddMousePosEvent(pointer->x,pointer->y);
    }

    void click(int start,std::string_view surface,std::string_view command,int button=0) {
        if(frame==start) {
            const auto* item=find(surface,command);
            check(item!=nullptr,"Missing browser control "+std::string(command)+" at frame "+std::to_string(frame));
            pointer=item->rect.GetCenter();
            ImGui::GetIO().AddMousePosEvent(pointer->x,pointer->y);
        }
        if(frame==start+1 || frame==start+2)ImGui::GetIO().AddMouseButtonEvent(button,frame==start+1);
    }

    void key(int start,ImGuiKeyChord chord) {
        if(frame==start || frame==start+1)physical(chord,frame==start);
    }

    void type(int at,const char* text) {
        if(frame==at)ImGui::GetIO().AddInputCharactersUTF8(text);
    }
};

inline GuiOptions options(const std::filesystem::path& layout,const char* view) {
    GuiOptions result;
    result.width=1440;result.height=1100;result.ui_scale=2;
    result.docked_workspace=true;result.settle_tiles=true;result.autosave_interval_seconds=0;
    result.layout_path=layout.u8string();
    write(layout,std::string("; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx sidebar=")+view+'\n');
    return result;
}

inline void project_rows(const std::filesystem::path& directory) {
    const auto path=directory/"project-browsers.qpxproj";
    Project source;
    const auto slide=[] {return std::make_shared<Document>(Image(640,480,std::vector<std::uint8_t>(640*480*3,100)));};
    const auto left=source.add_document(slide(),"Same slide");
    const auto right=source.add_document(slide(),"Same slide");
    source.set_active_image(left);
    source.set_image_details(right,std::nullopt,{u8"Série droite"});
    source.set_view(right,{{360,220},1.5,{}});
    source.save_new(path.u8string());
    const auto bytes=read(path);
    const auto first="project.image/"+std::to_string(left),second="project.image/"+std::to_string(right);
    for(const bool keyboard:{false,true}) {
        auto project=Project::open(path.u8string());
        Replay replay;
        replay.trace.workflow.before_frame=[&](int number) {
            replay.begin(number);
            if(keyboard) {
                replay.click(5,"pane/Project","##Image filter");
                replay.type(11,u8"SE\u0301RIE DROITE");
                replay.key(15,ImGuiKey_Enter);
                replay.key(21,ImGuiMod_Shift|ImGuiKey_F10);
                replay.click(28,"Image actions","Open image");
                replay.click(40,"pane/Project","Clear");
            } else {
                replay.click(5,"pane/Project",second,ImGuiMouseButton_Right);
                replay.click(12,"Image actions","Open image");
            }
        };
        replay.trace.commands.after_frame=[&](const auto&,const auto&) {
            if(keyboard && replay.frame==13)
                check(replay.find("pane/Project",second) && !replay.find("pane/Project",first),"Project filter missed the tagged duplicate");
            if(keyboard && replay.frame==46)
                check(replay.find("pane/Project",first) && replay.find("pane/Project",second),"Project Clear did not restore both images");
        };
        const auto name=keyboard?"project-keyboard":"project-pointer";
        const auto report=run_project_gui(project,keyboard?49:23,(directory/(std::string(name)+".ppm")).u8string(),
            options(directory/(std::string(name)+".ini"),"project"));
        check(report.active_image==right && std::abs(report.final_center.x-360)<1e-8 &&
            report.final_zoom==1.5 && read(path)==bytes && !project->dirty(),
            "Project row menu opened the wrong duplicate or changed saved data");
    }
}

inline void annotation_rows(const std::filesystem::path& directory) {
    auto doc=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,125)));
    const auto left=doc->add_rectangle({180,200,40,40},"Duplicate");
    const auto right=doc->add_rectangle({540,360,40,40},"Duplicate");
    const auto removed=doc->add_rectangle({780,300,28,28},"Duplicate");
    doc->set_class(u8"Marqué B",0x5797ed);
    doc->classify_annotation(right,u8"Marqué B");
    auto project=std::make_shared<Project>();
    const auto image=project->add_document(doc,"Annotation actions");
    project->set_view(image,{{512,384},1.5,{}});
    const auto path=directory/"annotation-browsers.qpxproj";
    project->save_new(path.u8string());
    const auto bytes=read(path);
    const auto row=[](std::uint64_t id) {
        constexpr auto mount=ui::annotation_tree_mount;
        return rmlui_visual::collection_control_id(mount,std::to_string(id),mount);
    };
    Replay replay;
    replay.trace.workflow.before_frame=[&](int number) {
        replay.begin(number);
        replay.click(5,"pane/Annotations",row(right),ImGuiMouseButton_Right);
        replay.click(13,"Annotation actions","Center on object");
        replay.click(22,"pane/Annotations",row(removed),ImGuiMouseButton_Right);
        replay.key(37,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(42,"MoveView");replay.key(46,ImGuiKey_Enter);
        replay.type(51,"Annotations");replay.key(55,ImGuiKey_Enter);
        replay.type(60,"Float panel");replay.key(64,ImGuiKey_Enter);
        replay.click(73,"pane/Annotations","##Object filter");
        replay.type(79,u8"MARQUE\u0301 B");replay.key(84,ImGuiKey_Enter);
        replay.key(91,ImGuiMod_Shift|ImGuiKey_F10);
        replay.click(98,"Annotation actions","Rename object");
        replay.key(108,ImGuiMod_Ctrl|ImGuiKey_A);
        replay.type(112,"New annotation name");replay.key(116,ImGuiKey_Enter);
        replay.key(122,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(127,"ResetViewLocation");replay.key(131,ImGuiKey_Enter);
        replay.type(136,"Annotations");replay.key(140,ImGuiKey_Enter);
    };
    replay.trace.commands.after_frame=[&](const auto&,const auto&) {
        if(replay.frame==28) {
            check(replay.find("Annotation actions","Rename object")!=nullptr,"The removable row did not open its menu");
            doc->remove_annotation(removed);
        }
        if(replay.frame==32)check(ImGui::GetCurrentContext()->OpenPopupStack.empty() &&
            !replay.find("Annotation actions","Rename object"),"The removed object's menu remained active");
        if(replay.frame==81 || replay.frame==148) {
            const auto* pane=ImGui::FindWindowByID(ImHashStr("Annotations###Annotations"));
            check(pane && bool(pane->DockNode)==(replay.frame==148) && replay.find("pane/Annotations",row(right)) &&
                !replay.find("pane/Annotations",row(left)),"Floating or redocked tree lost the filter or showed the wrong duplicate");
        }
    };
    const auto report=run_project_gui(project,152,(directory/"annotations-redocked.ppm").u8string(),
        options(directory/"annotation-browsers.ini","annotations"));
    check(report.primary_selection==right && report.selected_ids==std::vector<std::uint64_t>{right} &&
        std::abs(report.final_center.x-560)<1e-8 && std::abs(report.final_center.y-380)<1e-8 && report.final_zoom==1.5,
        "Annotation actions selected or centered the wrong object");
    check(doc->annotation(left).name=="Duplicate" && doc->annotation(right).name=="New annotation name" &&
        !doc->objects().count(removed) && report.active_image==image && read(path)==bytes,
        "Annotation menu renamed another object or wrote the saved project");
}

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    ui::DesktopApplicationScope desktop(std::nullopt);
    project_rows(directory);
    annotation_rows(directory);
    std::cout<<"Shared browser filter, mouse and keyboard row menus, exact duplicate IDs, removed-row refusal, float/redock and saved project identity passed\n";
}

}
