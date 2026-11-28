#pragma once

#include "qupathxx/image_data_properties.hpp"

namespace command_center_checks {
using namespace qpx;
using rmlui_visual::CommandCenterAction;

inline void run(const std::filesystem::path& directory) {
    const auto registry=std::filesystem::absolute(directory/"extensions");
    std::filesystem::create_directories(registry);
    write(registry/"document-tools.rvis.json",read(std::filesystem::u8path(QPX_TEST_UI_DOCUMENT_EXTENSION_SOURCE)));
    extension_checks::ExtensionDirectory environment;
    environment.use(registry);
    ui::DesktopApplicationScope desktop(std::nullopt);
    Project source;
    const auto add=[&](std::uint8_t value,const char* detail) {
        auto document=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,value)));
        ImageDataValue property;property.value=std::string(detail);
        document->set_image_data_properties(std::make_shared<const ImageDataProperties>(
            ImageDataValue::Map{{"Fixture identity",std::move(property)}}));
        return source.add_document(document,u8"Lumi\u00e8re");
    };
    const auto first=add(92,"First slide proof"),second=add(138,"Second slide proof");
    source.set_active_image(first);
    source.set_image_details(second,std::nullopt,{"right-scan"});
    source.set_view(first,{{420,310},1.25,{}});
    source.set_view(second,{{520,400},1.75,{}});
    const auto path=directory/"header-search.qpxproj";
    source.save_new(path.u8string());
    const auto saved=read(path);
    const auto open=rmlui_visual::command_center_control(CommandCenterAction::QuickOpen);
    const auto commands=rmlui_visual::command_center_control(CommandCenterAction::CommandPalette);
    constexpr auto surface=rmlui_visual::command_center_mount;
    constexpr auto inspect="org.rmlui-visual.document-tools.inspect";

    for(const bool compact:{false,true}) {
        const auto name=compact?"compact":"wide";
        const auto layout=directory/(std::string(name)+".ini");
        auto options=collection_controls_checks::options(layout,"project");
        options.width=compact?640:1440;options.height=940;
        write(layout,"; qupathxx workspace layout v1\n; qupathxx language=fr\n"
            "; qupathxx sidebar-collapsed=primary\n; qupathxx sidebar-collapsed=secondary\n");
        auto project=Project::open(path.u8string());
        collection_controls_checks::Replay replay;
        const auto row=[&](std::string_view value){return replay.find("quick pick",value);};
        const auto inspected=[&](std::string_view detail) {
            return std::any_of(replay.trace.layout.items.begin(),replay.trace.layout.items.end(),[&](const auto& item) {
                return item.surface=="dialog/Image information" && item.caption==detail;
            });
        };
        int last_cycle=-10;
        bool reached_search=false;
        replay.trace.workflow.before_frame=[&](int number) {
            replay.begin(number);
            if(number==4) {
                auto* slide=ImGui::FindWindowByName("Slide");
                check(slide,"Missing slide window before command center navigation");
                ImGui::FocusWindow(slide);
            }
            if(number>=7 && number<32 && (number-7)%5==0 && !reached_search)last_cycle=number;
            replay.key(last_cycle,ImGuiMod_Ctrl|ImGuiKey_F6);
            replay.key(36,ImGuiKey_Tab);
            replay.key(42,ImGuiKey_Enter);
            replay.type(46,"Inspect current document");
            replay.key(50,ImGuiMod_Ctrl|ImGuiKey_A);
            replay.type(53,u8"RE\u0301INITIALISER LA DISPOSITION");
            replay.key(57,ImGuiKey_Escape);
            replay.key(60,ImGuiMod_Shift|ImGuiKey_Tab);
            replay.key(66,ImGuiKey_Enter);
            replay.type(70,"right-scan");
            replay.key(77,ImGuiKey_Enter);
            replay.click(87,surface,commands);
            replay.type(93,"Inspect current document");
            replay.key(99,ImGuiKey_Enter);
            replay.click(105,surface,open);
            replay.key(114,ImGuiKey_Escape);
            if(number==119)replay.pointer=ImVec2{options.width*.5f,options.height*.5f};
        };
        replay.trace.commands.after_frame=[&](const auto&,const auto&) {
            const auto frame=replay.frame;
            const auto focused=replay.trace.commands.retained_control;
            if(frame<32 && focused==open)reached_search=true;
            if(frame==3) {
                const auto* search=replay.find(surface,open);
                const auto* palette=replay.find(surface,commands);
                const auto* menu=replay.find("header menus",compact?"Menu":"Help");
                const auto* root=ImGui::FindWindowByName("Workspace");
                check(search && palette && menu && root,"The command center or menu is missing at 200% on "+std::string(name));
                const auto band=root->MenuBarRect();
                check(search->rect.Min.x>=menu->rect.Max.x-1 && palette->rect.Min.x>=search->rect.Max.x-1 &&
                    palette->rect.Max.x<=band.Max.x+1 && palette->rect.Max.y<=band.Max.y+1 &&
                    search->rect.Min.y>=band.Min.y && std::abs(search->rect.Min.y-palette->rect.Min.y)<1,
                    "The command center overlapped the menu or consumed another row");
            }
            if(frame==33)check(reached_search && focused==open,"Focus Next Region skipped the command center");
            if(frame==39)check(focused==commands,"Tab did not reach the command button");
            if(frame==48) {
                check(row({}) && row({})->caption==ui::i18n::text("Search commands"),"The keyboard command center did not open the palette");
                check(row(inspect),"Filtering the keyboard-opened palette lost the editor's contextual command");
            }
            if(frame==55)check(row(ui::action_id(ui::CommandId::Header_ResetLayout)) && !row(inspect),
                "Canonical French search did not filter to the registered layout command");
            if(frame==59)check(!row({}) && focused==commands,"Escape lost the exact command launcher focus");
            if(frame==64)check(focused==open,"Shift+Tab did not return to quick open");
            if(frame==74)check(row({}) && row({})->caption==ui::i18n::text("Find project images") &&
                row("slide/0/"+std::to_string(second)) && !row("slide/0/"+std::to_string(first)),
                "The header finder did not filter to the exact duplicate slide");
            if(frame==96)check(row(inspect),"The pointer command center lost the new slide context");
            if(frame==111)check(inspected("Second slide proof") && !inspected("First slide proof") && !row({}),
                "The command targeted the wrong slide or the header stole modal input");
        };
        const auto capture=directory/(std::string(name)+".ppm");
        const auto report=run_project_gui(project,122,capture.u8string(),options);
        check(report.active_image==second && report.tiles_settled && report.final_zoom==1.75 &&
            report.final_center.x==520 && report.final_center.y==400 && !project->dirty() && read(path)==saved,
            "The command center changed the saved project or opened the wrong slide or camera");
        std::ifstream pixels(capture,std::ios::binary);
        std::string magic;int width=0,height=0,maximum=0;
        pixels>>magic>>width>>height>>maximum;pixels.get();
        const auto canvas=report.canvas_content_bounds;
        const int x=int(canvas.x+canvas.width*.5),y=int(canvas.y+canvas.height*.5);
        check(magic=="P6" && maximum==255 && x>=0 && x<width && y>=0 && y<height,"Missing command center capture");
        pixels.seekg(3ull*(width*y+x),std::ios::cur);
        std::array<std::uint8_t,3> rgb{};
        pixels.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
        check(rgb==std::array<std::uint8_t,3>{138,138,138},"The command center changed the rendered slide RGB");
    }
    std::cout<<"French 200% command center passed wide and compact layout, keyboard focus, pointer, exact duplicate slide, contextual action, modal ownership and saved identity\n";
}
}
