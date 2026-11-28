#pragma once

namespace view_stack_checks {
using namespace qpx;
using Action=rmlui_visual::ViewHeaderAction;

inline std::string control(std::string_view view,Action action=Action::StackSection) {
    return rmlui_visual::view_mount_control_id("stack.project."+std::string(view),
        rmlui_visual::view_header_id(action,view));
}

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    ui::DesktopApplicationScope desktop(std::nullopt);
    auto document=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,115)));
    document->add_rectangle({300,260,28,24},"Duplicate");
    const auto target=document->add_rectangle({340,280,34,28},"Duplicate");
    auto project=std::make_shared<Project>();
    const auto image=project->add_document(document,"Stacked slide");
    project->set_view(image,{{512,384},1.5,{}});
    const auto saved_path=directory/"stack.qpxproj", layout_path=directory/"stack.ini";
    project->save_new(saved_path.u8string());
    const auto saved=read(saved_path);
    auto options=collection_controls_checks::options(layout_path,"project");
    const auto annotation=rmlui_visual::collection_control_id(ui::annotation_tree_mount,
        std::to_string(target),ui::annotation_tree_mount);
    const auto project_header=control("project"),annotation_header=control("annotations");
    constexpr auto surface="sidebar/stack";
    collection_controls_checks::Replay replay;
    float before_resize=0,after_resize=0,after_keyboard=0;
    const auto item=[&](std::string_view command) {
        const auto* found=replay.find(surface,command);
        check(found!=nullptr,"Missing stack item "+std::string(command)+" at frame "+std::to_string(replay.frame));
        return found->rect;
    };
    const auto point=[&](ImVec2 position) {
        replay.pointer=position;
        ImGui::GetIO().AddMousePosEvent(position.x,position.y);
    };
    replay.trace.workflow.before_frame=[&](int n) {
        auto& io=ImGui::GetIO();
        replay.begin(n);
        replay.key(5,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(10,"Stack Project and Annotations");replay.key(15,ImGuiKey_Enter);
        replay.click(23,surface,annotation_header);
        replay.key(32,ImGuiKey_Enter);
        replay.key(38,ImGuiKey_Tab);replay.key(42,ImGuiKey_Enter);
        if(n==49)point(item("sash/annotations").GetCenter());
        if(n==50)io.AddMouseButtonEvent(0,true);
        if(n==52)point({replay.pointer->x,replay.pointer->y+68});
        if(n==54)io.AddMouseButtonEvent(0,false);
        replay.key(58,ImGuiMod_Ctrl|ImGuiKey_UpArrow);
        if(n==64)point(item(project_header).GetCenter());
        if(n==65)io.AddMouseButtonEvent(0,true);
        if(n==67) {
            const auto above=item(annotation_header);
            point({above.GetCenter().x,above.Min.y+above.GetHeight()*.25f});
        }
        if(n==70)io.AddMouseButtonEvent(0,false);
        replay.click(77,"pane/Annotations",annotation);
    };
    replay.trace.commands.after_frame=[&](const auto&,const auto&) {
        switch(replay.frame) {
        case 21:
            check(item("body/project").Max.y<item("body/annotations").Min.y &&
                replay.find("pane/Project","project.image/"+std::to_string(image)) && replay.find("pane/Annotations",annotation),
                "The native project and annotation bodies did not render together");
            break;
        case 28:
            check(!replay.find(surface,"body/annotations") && item("body/project").GetHeight()>200,
                "Collapsing Annotations removed Project or left the collapsed body mounted");
            break;
        case 36:
            check(item("body/annotations").GetHeight()>100,"Enter did not expand the same section after collapse");
            break;
        case 47:
            check(item(annotation_header).Min.y<item(project_header).Min.y,"Keyboard reorder did not move the native section");
            before_resize=item("body/annotations").GetHeight();
            break;
        case 56:
            after_resize=item("body/annotations").GetHeight();
            check(after_resize>before_resize+45,"The native sash drag did not resize the annotated view");
            break;
        case 62:
            after_keyboard=item("body/annotations").GetHeight();
            check(after_keyboard<after_resize-20,"The focused view did not resize via Ctrl+Up");
            break;
        case 74:
            check(item(project_header).Min.y<item(annotation_header).Min.y,"Pointer reorder did not restore the project to the top");
            break;
        }
    };
    const auto capture=directory/"stack.ppm";
    const auto report=run_project_gui(project,85,capture.u8string(),options);
    const auto verify=[&](const GuiReport& result) {
        check(result.active_image==image && result.primary_selection==target,"The stacked sidebar changed the selected slide or object");
        check(result.final_zoom==1.5 && std::abs(result.final_center.x-512)<1e-8 &&
            std::abs(result.final_center.y-384)<1e-8,"The stacked sidebar changed the slide camera");
        check(read(saved_path)==saved && !project->dirty(),"The stacked sidebar changed saved project bytes");
    };
    verify(report);
    std::ifstream pixels(capture,std::ios::binary);
    std::string magic;int width=0,height=0,max=0;
    pixels>>magic>>width>>height>>max;pixels.get();
    const auto x=int(report.canvas_content_bounds.x+report.canvas_content_bounds.width/2);
    const auto y=int(report.canvas_content_bounds.y+report.canvas_content_bounds.height/2);
    check(magic=="P6" && max==255 && x>=0 && x<width && y>=0 && y<height,"Extract the sampled slide pixel");
    pixels.seekg(3ll*(y*width+x),std::ios::cur);
    std::array<unsigned char,3> rgb{};
    pixels.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
    check(rgb==std::array<unsigned char,3>{115,115,115},"The stacked workbench changed composited slide RGB");

    auto portable=read(layout_path);
    check(portable.find("view-layout=rmlui-visual-layout/3 full ")!=std::string::npos,"Stack presentation requires a versioned portable save");
    portable=portable.substr(0,portable.find("[Window]"));
    write(layout_path,portable);
    replay.pointer.reset();
    replay.trace.workflow.before_frame=[&](int n) {
        replay.begin(n);
        replay.key(14,ImGuiKey_Enter);
        replay.key(22,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(27,"Stack Project and Annotations");replay.key(32,ImGuiKey_Enter);
    };
    replay.trace.commands.after_frame=[&](const auto&,const auto&) {
        if(replay.frame==10) {
            check(item(project_header).Min.y<item(annotation_header).Min.y &&
                std::abs(item("body/annotations").GetHeight()-after_keyboard)<2,"Portable reopen lost native section order or size");
            check(replay.trace.commands.retained_control==annotation_header,
                "Portable reopen focused '"+replay.trace.commands.retained_control+"' instead of the saved annotation heading");
        }
        if(replay.frame==18)check(!replay.find(surface,"body/annotations") && replay.find(surface,"body/project"),
            "Portable reopen did not return keyboard focus to the last section");
        if(replay.frame==40)check(!replay.find(surface,project_header) && !replay.find(surface,annotation_header) &&
            replay.find("pane/Annotations",annotation),"Returning to tabs did not reopen the preferred view");
    };
    verify(run_project_gui(project,43,{},options));
    std::cout<<"Native Project and Annotations stack passed composition, collapse, resize, reorder, portable reopen, return to tabs, exact selection, camera, RGB and project bytes\n";
}

}
