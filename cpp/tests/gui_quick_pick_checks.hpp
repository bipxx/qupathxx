#pragma once

namespace quick_pick_checks {
using namespace qpx;

inline void run(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,GuiOptions options) {
    const auto layout=directory/"shared-picker.ini";
    options.layout_path=layout.u8string();
    options.width=1440;
    options.height=940;
    options.ui_scale=2;
    options.inputs.clear();
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=fr\n; qupathxx sidebar=project\n");
    const auto saved=read(std::filesystem::u8path(project->path()));
    const auto generation=project->generation();
    workbench_action_checks::TraceScope observed;
    const auto results=ui::action_id(ui::CommandId::Header_ShowResults);
    const auto run=ui::action_id(ui::CommandId::Action_Analyze_region_Ctrl_M);
    const auto row=[&](std::string_view id,ui::LayoutKind kind=ui::LayoutKind::TextButton) {
        return std::find_if(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& item) {
            return item.surface=="quick pick" && item.command==id && item.kind==kind;
        });
    };
    int frame=0;
    ImVec2 choice;
    ImRect disabled,reason,key_hint;
    std::string picker_issue;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        switch(frame) {
        case 3:case 4:case 28:case 29:
            workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==3 || frame==28);
            break;
        case 7:io.AddInputCharactersUTF8("zyq no such command");break;
        case 11:case 12:workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiKey_A,frame==11);break;
        case 14:io.AddInputCharactersUTF8(u8"r\u00e9sultatsx");break;
        case 17:case 18:io.AddKeyEvent(ImGuiKey_Backspace,frame==17);break;
        case 21: {
            const auto found=row(results);
            check(found!=observed.layout.items.end(),"The translated Results command has no pointer hit area");
            choice=found->rect.GetCenter();
            io.AddMousePosEvent(choice.x,choice.y);
            break;
        }
        case 22:case 23:
            io.AddMousePosEvent(choice.x,choice.y);
            io.AddMouseButtonEvent(0,frame==22);
            break;
        case 32:io.AddInputCharactersUTF8("Lancer l'analyse");break;
        case 36:case 37:io.AddKeyEvent(ImGuiKey_Enter,frame==36);break;
        }
    };
    observed.commands.after_frame=[&](const auto& context,const auto&) {
        if(frame==9 || frame==16) {
            const auto input=row({},ui::LayoutKind::Input);
            check(context.dialog_open && input!=observed.layout.items.end() &&
                input->caption=="Rechercher des commandes","The shared picker did not keep its localized input open");
            check(std::none_of(observed.layout.items.begin(),observed.layout.items.end(),[](const auto& item) {
                return item.surface=="quick pick" && item.kind==ui::LayoutKind::TextButton;
            }),"A query with no matches exposed stale rows");
        }
        if(frame==20)check(row(results)!=observed.layout.items.end() && ImGui::GetCurrentContext()->PlatformImeData.WantVisible,
            "Unicode search did not match Results or publish its IME caret");
        if(frame==26)check(!context.dialog_open,"The rendered Results pointer hit did not close the picker");
        if(frame==40) {
            const auto found=row(run);
            const auto detail=row(run,ui::LayoutKind::Caption);
            const auto shortcut=std::find_if(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& item) {
                return item.surface=="quick pick shortcut" && item.command==run && item.caption=="Ctrl+M";
            });
            if(found!=observed.layout.items.end())disabled=found->rect;
            if(detail!=observed.layout.items.end())reason=detail->rect;
            if(shortcut!=observed.layout.items.end())key_hint=shortcut->rect;
            if(!context.dialog_open || found==observed.layout.items.end())picker_issue="Enter did not leave the unavailable command open";
            else if(detail==observed.layout.items.end() || detail->caption!="Sélectionnez une annotation pour cette tâche.")
                picker_issue="Missing or incorrect French unavailable reason";
            else if(disabled.GetHeight()<=56 || disabled.GetHeight()>=104)
                picker_issue="Unexpected unavailable row height "+std::to_string(disabled.GetHeight());
            else if(shortcut==observed.layout.items.end() || key_hint.GetWidth()<=75)
                picker_issue="Missing Ctrl+M hint or width "+std::to_string(key_hint.GetWidth());
            else if(reason.Min.y<key_hint.Max.y-1)
                picker_issue="Shortcut and unavailable reason must occupy separate lines";
        }
    };
    const auto capture=directory/"shared-picker.ppm";
    const auto report=run_project_gui(project,44,capture.u8string(),options);
    check(picker_issue.empty(),picker_issue);
    check(read(layout).find("; qupathxx panel-open=1\n")!=std::string::npos &&
        read(layout).find("; qupathxx panel-view=results\n")!=std::string::npos,
        "Quick Pick did not invoke the native Results action");
    check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
        std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5 && project->generation()==generation &&
        read(std::filesystem::u8path(project->path()))==saved,"Quick Pick changed the camera or saved project");

    std::ifstream image(capture,std::ios::binary);
    std::string format;
    int width,height,range;
    image>>format>>width>>height>>range;
    image.get();
    const auto start=image.tellg();
    check(format=="P6" && range==255,"The picker did not produce the expected framebuffer");
    const auto painted=[&](const ImRect& area) {
        const int left=std::max(0,static_cast<int>(area.Min.x));
        const int right=std::min(width,static_cast<int>(area.Max.x));
        check(right>left,"Empty picker text area");
        std::vector<unsigned char> scanline(static_cast<std::size_t>(right-left)*3);
        int text_pixels=0;
        for(int y=std::max(0,static_cast<int>(area.Min.y));y<std::min(height,static_cast<int>(area.Max.y));++y) {
            image.seekg(start+static_cast<std::streamoff>(3*(y*width+left)));
            image.read(reinterpret_cast<char*>(scanline.data()),scanline.size());
            for(std::size_t i=0;i<scanline.size();i+=3)
                if(scanline[i]>125 && scanline[i+1]>125 && scanline[i+2]>125)++text_pixels;
        }
        return text_pixels>20;
    };
    check(painted(reason) && painted(key_hint),"The disabled reason or shortcut did not paint into the popup framebuffer");
    const int x=static_cast<int>(report.canvas_content_bounds.x+70);
    const int y=static_cast<int>(std::max(report.canvas_content_bounds.y+120,static_cast<double>(disabled.Max.y+48)));
    check(x>=0 && x<width && y>=0 && y<height &&
        y<report.canvas_content_bounds.y+report.canvas_content_bounds.height,"Expected a slide sample outside the picker");
    std::array<unsigned char,3> rgb{};
    image.seekg(start+static_cast<std::streamoff>(3*(y*width+x)));
    image.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
    check(rgb==std::array<unsigned char,3>{30,120,210},"The picker layer changed slide RGB outside the popup");

    options.docked_workspace=false;
    options.layout_path.clear();
    bool compact_visible=false,compact_closed=false;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        if(frame==3 || frame==4)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==3);
        if(frame==9 || frame==10)ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,frame==9);
    };
    observed.commands.after_frame=[&](const auto& context,const auto&) {
        if(frame==7)compact_visible=context.dialog_open && row({},ui::LayoutKind::Input)!=observed.layout.items.end();
        if(frame==14)compact_closed=!context.dialog_open && row({},ui::LayoutKind::Input)==observed.layout.items.end();
    };
    run_project_gui(project,16,{},options);
    check(compact_visible && compact_closed,"Compact mode did not open and dismiss the shared picker");
    std::cout<<"Shared Quick Pick at French 200% passed Unicode editing, empty and disabled rows, pointer Results, compact dismissal, framebuffer and project identity\n";
}

}
