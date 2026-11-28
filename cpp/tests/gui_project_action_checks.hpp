#pragma once

namespace project_action_checks {
using namespace qpx;
using Id=ui::CommandId;

inline void run(const std::filesystem::path& dir,GuiOptions options) {
    const auto directory=std::filesystem::absolute(dir);
    std::filesystem::create_directories(directory);
    options.inputs.clear();
    options.autosave_interval_seconds=0;
    for(const std::string route:{"menu","palette","shortcut"}) {
        auto project=std::make_shared<Project>();
        auto image=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,118)));
        image->set_calibration(.5,.25);
        const auto object=image->add_rectangle({420,310,78,56},"Captured selection");
        const auto active=project->add_document(image,"Unsaved slide");
        project->set_view(active,{{440,330},1.5,{}});
        const auto destination=directory/(route+".qpxproj");
        const auto layout=directory/(route+".ini");
        options.layout_path=layout.u8string();
        write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx sidebar=annotations\n");
        workbench_action_checks::TraceScope trace;
        const auto find=[&](const auto& predicate,const char* error) {
            const auto row=std::find_if(trace.layout.items.rbegin(),trace.layout.items.rend(),predicate);
            check(row!=trace.layout.items.rend(),std::string(error)+" / "+route);
            return row->rect.GetCenter();
        };
        const auto save_as=ui::action_id(Id::Header_SaveProjectAs);
        const auto submit=ui::action_id(Id::Project_SubmitSaveAs);
        int frame=0;
        ImVec2 point;
        bool valid_destination=false;
        trace.workflow.before_frame=[&](int number) {
            frame=number;
            auto& io=ImGui::GetIO();
            if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
            if(route=="menu") {
                if(frame==4)point=find([](const auto& row){return row.caption=="File";},"File menu was not drawn");
                if(frame==10)point=find([&](const auto& row){return row.command==save_as;},"Save As menu action was not drawn");
                for(int start:{4,10})if(frame>=start && frame<=start+2) {
                    io.AddMousePosEvent(point.x,point.y);
                    if(frame>start)io.AddMouseButtonEvent(0,frame==start+1);
                }
            } else if(route=="palette") {
                if(frame==4 || frame==5)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==4);
                if(frame==8)io.AddInputCharactersUTF8("SaveProjectAs");
                if(frame==12 || frame==13)io.AddKeyEvent(ImGuiKey_Enter,frame==12);
            } else if(frame==4 || frame==5) {
                workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiKey_S,frame==4);
            }
            if(frame==23) {
                check(io.WantTextInput,"First-save path did not acquire input through "+route);
                io.AddInputCharactersUTF8(destination.u8string().c_str());
            }
            if(route=="menu") {
                if(frame==29)point=find([&](const auto& row){return row.command==submit;},"Save As form submit was not drawn");
                if(frame>=29 && frame<=31)io.AddMousePosEvent(point.x,point.y);
                if(frame==30 || frame==31)io.AddMouseButtonEvent(0,frame==30);
            } else if(route=="palette") {
                if(frame==29 || frame==30)io.AddKeyEvent(ImGuiKey_Enter,frame==29);
            } else if(frame==29 || frame==30) {
                workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiKey_S,frame==29);
            }
        };
        trace.commands.after_frame=[&](const auto&,const auto&) {
            if(frame==10 && route=="palette")find([&](const auto& row){return row.surface=="quick pick" && row.command==save_as;},
                "Palette search did not return Save As");
            if(frame==27) {
                check(project->path().empty() && !std::filesystem::exists(destination),"A reveal or type operation saved the project");
                valid_destination=std::any_of(trace.layout.items.begin(),trace.layout.items.end(),
                    [](const auto& row){return row.kind==ui::LayoutKind::Input && row.caption=="##Project path";});
            }
        };
        const auto report=run_project_gui(project,65,{},options);
        check(valid_destination && report.project_error.empty() && report.active_image==active && project->path()==destination.u8string() &&
            std::filesystem::is_regular_file(destination),"First save did not publish the entered destination through "+route+" / "+report.project_error);
        const auto reopened=Project::open(destination.u8string());
        const auto stored=reopened->document(active);
        const auto view=reopened->view(active);
        check(stored->pixel_width_um()==.5 && stored->pixel_height_um()==.25 &&
            stored->annotation(object).name=="Captured selection" && view && view->center.x==440 &&
            view->center.y==330 && view->zoom==1.5 && reopened->active_image()==active,
            "First save or reopen changed the scientific data, active image or camera");
        check(stored->server()->read_region({0,0,0,1,1}).bytes()==std::vector<std::uint8_t>({118,118,118,255}),
            "First save changed image RGB");
    }

    const auto baseline=directory/"menu.qpxproj",target=directory/"palette.qpxproj";
    const auto original=read(baseline),expected=read(target);
    auto start=Project::open(baseline.u8string());
    options.project_open_path=target.u8string();
    const auto layout=directory/"open-shortcut.ini";
    options.layout_path=layout.u8string();
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx sidebar=annotations\n");
    options.inputs={workbench_action_checks::key(6,GuiInputKind::OpenProjectKey)};
    const auto report=run_project_gui(start,40,{},options);
    check(report.replay_complete && report.project_replacements==1 && start->path()==target.u8string() &&
        read(baseline)==original && read(target)==expected && report.project_error.empty(),
        "Ctrl+O did not submit the staged project file from another sidebar");
    std::cout<<"Project menu, palette, first Save As by button/Enter/Ctrl+S, exact reload and staged Ctrl+O passed\n";
}
}
