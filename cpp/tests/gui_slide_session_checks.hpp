#pragma once

#include "../gui_desktop_context.hpp"
#include "../gui_slide_navigation.hpp"

namespace slide_session_checks {
using namespace qpx;
using workbench_action_checks::physical;

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    const auto project_path=directory/"slides.qpxproj";
    const auto layout=directory/"slides.ini";
    const auto linked=directory/"linked.ppm";
    write(linked,"P6\n8 8\n255\n"+std::string(8*8*3,char(60)));
    auto make_document=[](std::array<std::uint8_t,3> color) {
        std::vector<std::uint8_t> pixels(1024*768*3);
        for(std::size_t at=0;at<pixels.size();at+=3)
            std::copy(color.begin(),color.end(),pixels.begin()+at);
        return std::make_shared<Document>(Image(1024,768,std::move(pixels)));
    };
    auto first_doc=make_document({30,120,210});
    auto second_doc=make_document({80,140,200});
    first_doc->set_calibration(.2,.5);
    second_doc->set_calibration(.8,2.5);
    const auto first_object=first_doc->add_rectangle({400,290,40,40},"First selection");
    second_doc->add_rectangle({25,25,16,16},"Competing object");
    const auto second_object=second_doc->add_rectangle({500,380,40,40},"Second selection");
    const ProjectView first_view{{420,310},1.25,{}},second_view{{520,400},1.75,{}};
    Project seed;
    const auto first=seed.add_document(first_doc,u8"Lumi\u00e8re");
    const auto second=seed.add_document(second_doc,u8"Lumi\u00e8re");
    const auto missing=seed.add_image(linked.u8string(),"ppm","Missing slide");
    seed.set_image_details(second,std::nullopt,{"right-scan"});
    seed.set_active_image(first);
    seed.set_view(first,first_view);
    seed.set_view(second,second_view);
    seed.save_new(project_path.u8string());
    std::filesystem::rename(linked,directory/"linked.ppm.unavailable");
    const auto saved=read(project_path);
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=fr\n"
        "; qupathxx sidebar-collapsed=primary\n; qupathxx sidebar-collapsed=secondary\n");

    ui::DesktopApplicationScope desktop(std::nullopt);
    GuiOptions options;
    options.docked_workspace=true;
    options.width=1440;
    options.height=940;
    options.ui_scale=2;
    options.settle_tiles=true;
    options.autosave_interval_seconds=0;
    options.layout_path=layout.u8string();
    auto project=Project::open(project_path.u8string());
    const auto catalogue=project->images();
    const auto* missing_image=ui::GuiSlideNavigation::find(catalogue,missing);
    check(missing_image && !missing_image->available,"The missing-image fixture still has a readable source");
    const auto generation=project->generation();
    const auto first_tab=ui::GuiSlideNavigation::tab_command(0,first);
    const auto second_tab=ui::GuiSlideNavigation::tab_command(0,second);
    const auto missing_row="slide/0/"+std::to_string(missing);
    const auto second_row="slide/0/"+std::to_string(second);
    const auto clean=[&](const std::shared_ptr<Project>& current) {
        check(!current->dirty() && current->active_image()==first && current->view(first)==first_view &&
            current->view(second)==second_view && current->generation()==generation && read(project_path)==saved,
            "Editor navigation altered the native project, saved view, or generation");
    };
    const auto image_click=[&](int frame,Point center) {
        auto down=workbench_action_checks::key(frame,GuiInputKind::LeftDown);
        down.target=GuiInputTarget::Image;down.x=center.x;down.y=center.y;
        auto up=down;up.frame=frame+1;up.kind=GuiInputKind::LeftUp;
        options.inputs.push_back(down);
        options.inputs.push_back(up);
    };
    image_click(4,first_view.center);
    auto wheel=workbench_action_checks::key(7,GuiInputKind::Wheel);
    wheel.target=GuiInputTarget::Image;wheel.x=420;wheel.y=310;wheel.wheel=1;
    options.inputs.push_back(wheel);
    image_click(35,second_view.center);
    workbench_action_checks::TraceScope trace;
    const auto row=[&](std::string_view surface,std::string_view id) {
        return std::find_if(trace.layout.items.begin(),trace.layout.items.end(),[&](const auto& item) {
            return item.surface==surface && item.command==id;
        });
    };
    const auto visible=[&](std::string_view surface) {
        std::string details;
        for(const auto& item:trace.layout.items)if(item.surface==surface)
            details+=" / "+item.command+" "+item.caption+" "+std::to_string(int(item.kind));
        return details;
    };
    int frame=0;
    ImVec2 pointer;
    const auto click=[&](int begin,std::string_view surface,std::string_view id) {
        if(frame<begin || frame>begin+2)return;
        auto& io=ImGui::GetIO();
        if(frame==begin) {
            const auto hit=row(surface,id);
            check(hit!=trace.layout.items.end(),"Missing slide control "+std::string(id));
            pointer=hit->rect.GetCenter();
        }
        io.AddMousePosEvent(pointer.x,pointer.y);
        if(frame>begin)io.AddMouseButtonEvent(0,frame==begin+1);
    };
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==10 || frame==11 || frame==22 || frame==23)
            physical(ImGuiMod_Ctrl|ImGuiKey_P,frame==10 || frame==22);
        if(frame==13)io.AddInputCharactersUTF8("Missing slide");
        if(frame==25)io.AddInputCharactersUTF8(u8"LMIE\u0300R RIGHT-SCAN");
        if(frame==16 || frame==17 || frame==29 || frame==30)
            io.AddKeyEvent(ImGuiKey_Enter,frame==16 || frame==29);
        if(frame==19 || frame==20)io.AddKeyEvent(ImGuiKey_Escape,frame==19);
        click(38,ui::slide_tab_mount,first_tab);
        if(frame==44 || frame==45)physical(ImGuiMod_Ctrl|ImGuiKey_W,frame==44);
        if(frame==49 || frame==50)physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_T,frame==49);
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==12) {
            const auto input=row("quick pick","");
            check(input!=trace.layout.items.end() && input->kind==ui::LayoutKind::Input &&
                input->caption=="Rechercher des images du projet",
                "Ctrl+P did not open the localized project picker with sidebars hidden");
        }
        if(frame==18 && std::none_of(trace.layout.items.begin(),trace.layout.items.end(),[&](const auto& item) {
                return item.surface=="quick pick" && item.command==missing_row && item.caption=="Fichier manquant";
            })) {
            check(false,"Missing disabled reason for "+missing_row+" ("+visible("quick pick")+")");
        }
        if(frame==21)check(row("quick pick","")==trace.layout.items.end(),
            "Escape did not close Quick Open");
        if(frame==28)check(row("quick pick",second_row)!=trace.layout.items.end(),
            "Fuzzy search and metadata did not identify "+second_row+" ("+visible("quick pick")+")");
        if(frame==34)check(row(ui::slide_tab_mount,first_tab)!=trace.layout.items.end() &&
            row(ui::slide_tab_mount,second_tab)!=trace.layout.items.end(),
            "Quick Open did not mount both same-named slide tabs ("+visible(ui::slide_tab_mount)+")");
        if(frame==47)check(row(ui::slide_tab_mount,first_tab)==trace.layout.items.end() &&
            row(ui::slide_tab_mount,second_tab)!=trace.layout.items.end(),
            "Close Slide Tab removed the wrong tab ("+visible(ui::slide_tab_mount)+")");
    };
    const auto first_report=run_project_gui(project,56,{},options);
    check(first_report.active_image==first && first_report.primary_selection==first_object &&
        std::abs(first_report.final_zoom-1.5)<1e-12,"Reopening a tab lost its own selection or changed camera: "+
        std::to_string(first_report.active_image)+" / "+std::to_string(first_report.primary_selection)+" / "+
        std::to_string(first_report.final_zoom));
    clean(project);

    project=Project::open(project_path.u8string());
    options.inputs.clear();
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        click(7,ui::slide_tab_mount,second_tab);
        if(frame==14 || frame==15)physical(ImGuiMod_Ctrl|ImGuiKey_M,frame==14);
    };
    trace.commands.after_frame={};
    const auto ppm=directory/"restored.ppm";
    const auto second_report=run_project_gui(project,96,ppm.u8string(),options);
    check(second_report.active_image==second && second_report.primary_selection==second_object &&
        second_report.analysis_object==second_object && second_report.analysis_samples==40*40 &&
        second_report.final_center.x==second_view.center.x && second_report.final_center.y==second_view.center.y &&
        second_report.final_zoom==second_view.zoom,
        "Restored tab lost its camera or selection or dispatched analysis to a different image/object");
    std::ifstream capture(ppm,std::ios::binary);
    std::string format;
    int width=0,height=0,range=0;
    capture>>format>>width>>height>>range;capture.get();
    const int x=static_cast<int>(second_report.canvas_content_bounds.x+50);
    const int y=static_cast<int>(second_report.canvas_content_bounds.y+85);
    check(format=="P6" && range==255 && x>=0 && y>=0 && x<width && y<height,"Invalid tab framebuffer capture");
    std::array<unsigned char,3> rgb{};
    capture.seekg(3ull*(width*y+x),std::ios::cur);
    capture.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
    check(rgb==std::array<unsigned char,3>{80,140,200},"The restored tab displayed the wrong slide RGB");
    clean(project);

    const auto comparison_layout=directory/"comparison.ini";
    std::filesystem::copy_file(layout,comparison_layout);
    options.layout_path=comparison_layout.u8string();
    const auto context_click=[&](int begin,std::string_view tab) {
        if(frame<begin || frame>begin+2)return;
        auto& io=ImGui::GetIO();
        if(frame==begin) {
            const auto hit=row(ui::slide_tab_mount,tab);
            check(hit!=trace.layout.items.end(),"Missing tab for context action");
            pointer=hit->rect.GetCenter();
        }
        io.AddMousePosEvent(pointer.x,pointer.y);
        if(frame>begin)io.AddMouseButtonEvent(1,frame==begin+1);
    };
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        context_click(7,first_tab);
        click(11,"view menu","pin");
        context_click(17,first_tab);
        click(21,"view menu","move");
        click(28,"slide/comparison",std::to_string(second));
        if(frame==35 || frame==36)physical(ImGuiMod_Ctrl|ImGuiKey_M,frame==35);
    };
    ImRect inactive_body;
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==16) {
            const auto pinned=row(ui::slide_tab_mount,first_tab), active=row(ui::slide_tab_mount,second_tab);
            check(pinned!=trace.layout.items.end() && active!=trace.layout.items.end() && pinned->rect.Min.x<active->rect.Min.x,
                "Pin did not move the exact background slide to the front");
        }
        if(frame==26)check(row(ui::slide_tab_mount,second_tab)!=trace.layout.items.end() &&
            row(ui::other_slide_tab_mount,first_tab)!=trace.layout.items.end() &&
            row("slide/comparison",std::to_string(second))!=trace.layout.items.end(),
            "Moving a tab did not put the exact duplicate slide in the other group");
        if(const auto body=row("slide/comparison",std::to_string(first));body!=trace.layout.items.end())inactive_body=body->rect;
    };
    project=Project::open(project_path.u8string());
    const auto comparison_capture=directory/"comparison.ppm";
    const auto compared=run_project_gui(project,90,comparison_capture.u8string(),options);
    check(compared.active_image==second && compared.primary_selection==second_object &&
        compared.analysis_object==second_object && compared.analysis_samples==40*40 &&
        compared.final_center.x==second_view.center.x && compared.final_center.y==second_view.center.y &&
        compared.final_zoom==second_view.zoom,
        "Focus from the comparison canvas did not route selection, camera and analysis to its exact slide");
    const auto active_body=compared.canvas_content_bounds;
    check(inactive_body.Min.x>active_body.x+active_body.width && inactive_body.Min.y==active_body.y &&
        inactive_body.GetHeight()==active_body.height,"Comparison bodies overlap or use different vertical origins");
    std::ifstream comparison_pixels(comparison_capture,std::ios::binary);
    comparison_pixels>>format>>width>>height>>range;comparison_pixels.get();
    const auto start=comparison_pixels.tellg();
    check(format=="P6" && range==255 && width>0 && height>0,"Missing comparison framebuffer");
    const auto pixel=[&](double sx,double sy) {
        const auto at_x=static_cast<int>(std::lround(sx)),at_y=static_cast<int>(std::lround(sy));
        check(at_x>=0 && at_x<width && at_y>=0 && at_y<height,"Comparison sample is outside the framebuffer");
        std::array<unsigned char,3> value{};
        comparison_pixels.seekg(start+static_cast<std::streamoff>(3ull*(width*at_y+at_x)));
        comparison_pixels.read(reinterpret_cast<char*>(value.data()),value.size());
        check(bool(comparison_pixels),"Cannot read the comparison sample");
        return value;
    };
    constexpr std::array<unsigned char,3> left_rgb{80,140,200},right_rgb{30,120,210},white{255,255,255},gold{255,205,85};
    check(pixel(active_body.x+50,active_body.y+85)==left_rgb && pixel(inactive_body.Min.x+50,inactive_body.Min.y+85)==right_rgb,
        "Side-by-side canvases drew the wrong source pixels");
    check(pixel(active_body.x+110,active_body.y+active_body.height-30)==white &&
        pixel(inactive_body.Min.x+110,inactive_body.Max.y-30)==right_rgb &&
        pixel(inactive_body.Min.x+60,inactive_body.Max.y-30)==white,
        "Slide scale bars did not use their own horizontal calibration and zoom");
    const auto registered=[&](double at_x,double at_y) {
        for(const auto dy:{-1,0,1})if(pixel(at_x,at_y+dy)==gold)return true;
        return false;
    };
    check(registered(active_body.x+active_body.width/2,active_body.y+active_body.height/2-20*second_view.zoom) &&
        registered(inactive_body.GetCenter().x,inactive_body.GetCenter().y-20*1.5),
        "Comparison annotations lost registration or the per-slide selection");
    check(read(comparison_layout).find("editor-groups/1")!=std::string::npos,"Portable slide session lost the editor groups");
    clean(project);

    const auto close_background=ui::GuiSlideNavigation::close_command(0,first);
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        if(!frame) {glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
        click(9,ui::other_slide_tab_mount,close_background);
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==7)check(row("slide/comparison",std::to_string(first))!=trace.layout.items.end() &&
            row(ui::other_slide_tab_mount,first_tab)!=trace.layout.items.end(),"Reopening did not restore the focused left group and right slide");
        if(frame==14)check(row(ui::other_slide_tab_mount,first_tab)==trace.layout.items.end() &&
            row(ui::slide_tab_mount,second_tab)!=trace.layout.items.end(),"Closing the background tab collapsed the wrong group");
    };
    project=Project::open(project_path.u8string());
    const auto collapsed=run_project_gui(project,21,{},options);
    check(collapsed.active_image==second && collapsed.primary_selection==second_object &&
        collapsed.final_center.x==second_view.center.x && collapsed.final_center.y==second_view.center.y &&
        collapsed.final_zoom==second_view.zoom,
        "Collapsing the background group changed the active slide, selection or camera");
    clean(project);
    options.layout_path=layout.u8string();
    trace.commands.after_frame={};
    std::cout<<"Editor groups passed exact background pin and close, comparison pixels, calibrated scales, registered annotations, native analysis and portable restore\n";

    trace.workflow.before_frame=[](int number) {
        if(!number) {glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
        if(number==5 || number==6 || number==11 || number==12)
            physical(ImGuiMod_Ctrl|ImGuiKey_W,number==5 || number==11);
    };
    project=Project::open(project_path.u8string());
    const auto closed=run_project_gui(project,18,{},options);
    clean(project);
    project=Project::open(project_path.u8string());
    trace.workflow.before_frame={};
    const auto empty=run_project_gui(project,6,{},options);
    check(!closed.active_image && !empty.active_image,"Closing the last tab did not restore the empty editor");
    clean(project);

    options.layout_path=(directory/"open-several.ini").u8string();
    write(std::filesystem::u8path(options.layout_path),"; qupathxx workspace layout v1\n; qupathxx language=fr\n"
        "; qupathxx sidebar-collapsed=primary\n; qupathxx sidebar-collapsed=secondary\n");
    const auto first_row="slide/0/"+std::to_string(first);
    constexpr auto picker="quick pick";
    constexpr auto submit="quick-pick-submit";
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==4 || frame==5)physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==4);
        if(frame==8)io.AddInputCharactersUTF8("OUVRIR PLUSIEURS LAMES");
        if(frame==12 || frame==13 || frame==18 || frame==19)io.AddKeyEvent(ImGuiKey_Enter,frame==12 || frame==18);
        if(frame==21)io.AddInputCharactersUTF8(u8"LUMIE\u0300RE");
        click(25,picker,first_row);
        if(frame==30 || frame==31 || frame==41 || frame==42)physical(ImGuiMod_Ctrl|ImGuiKey_A,frame==30 || frame==41);
        if(frame==33)io.AddInputCharactersUTF8("MISSING SLIDE");
        click(36,picker,missing_row);
        if(frame==45)io.AddInputCharactersUTF8("RIGHT-SCAN");
        if(frame==49 || frame==50)physical(ImGuiMod_Ctrl|ImGuiKey_Space,frame==49);
        click(55,picker,submit);
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==20) {
            const auto action=row(picker,submit);
            check(action!=trace.layout.items.end() && action->caption==u8"Ouvrir les lames sélectionnées",
                "Empty acceptance closed the localized multi-select picker");
        }
        if(frame==24)check(row(picker,first_row)!=trace.layout.items.end() && row(picker,second_row)!=trace.layout.items.end(),
            "Canonical matching did not present the two slide identities");
        if(frame==39)check(row(picker,missing_row)!=trace.layout.items.end() && row(picker,submit)!=trace.layout.items.end(),
            "The missing-slide click closed the picker");
        if(frame==61)check(row(picker,submit)==trace.layout.items.end() && row(ui::slide_tab_mount,first_tab)!=trace.layout.items.end() &&
            row(ui::slide_tab_mount,second_tab)!=trace.layout.items.end(),"Accepting the filtered selection did not open both available tabs");
    };
    project=Project::open(project_path.u8string());
    const auto several=run_project_gui(project,65,{},options);
    check(several.active_image==first && several.final_zoom==first_view.zoom && several.final_center.x==first_view.center.x &&
        several.final_center.y==first_view.center.y,"Batch opening did not preserve the first selection and camera");
    clean(project);
    trace.workflow.before_frame={};
    trace.commands.after_frame={};
    std::cout<<"Open Several Slides passed canonical search, persistent selection, missing row refusal, pointer and keyboard and exact saved project identity\n";

    const auto save_copy=directory/"explicit-save.qpxproj";
    std::filesystem::copy_file(project_path,save_copy);
    auto edited=Project::open(save_copy.u8string());
    edited->set_image_details(first,"A real project edit",{});
    options.layout_path=(directory/"explicit-save.ini").u8string();
    options.inputs={wheel,workbench_action_checks::key(13,GuiInputKind::SaveKey)};
    const auto saved_edit=run_project_gui(edited,45,{},options);
    const auto reopened=Project::open(save_copy.u8string());
    const auto saved_view=reopened->view(first);
    check(saved_edit.saves_completed==1 && !edited->dirty() && reopened->generation()==generation+1 &&
        saved_view && std::abs(saved_view->zoom-1.5)<1e-12 && reopened->images().front().description=="A real project edit",
        "Saving a real project edit did not preserve the deliberate view or metadata: "+saved_edit.project_error);
    std::cout<<"Quick Open, same-named slide tabs, camera and selection, scoped analysis, exact RGB, project identity and explicit save passed\n";
}

}
