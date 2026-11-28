#pragma once

#include "../gui_desktop_context.hpp"
#include "../gui_preferences.hpp"

namespace settings_checks {
using namespace qpx;
using ui::SettingScope;
using ui::SettingValue;
using Id=ui::CommandId;
using workbench_action_checks::physical;

inline void model(const std::filesystem::path& profile) {
    using namespace rmlui_visual;
    ui::GuiPreferences first(profile),second(profile);
    check(first.change(SettingScope::User,false,theme_setting,std::string("light")) &&
        second.change(SettingScope::User,false,scale_setting,1.5),
        "User settings must merge edits from different workspaces");
    ui::GuiPreferences reopened(profile);
    check(reopened.theme()=="light" && reopened.scale()==1.5,"The shared user file lost a saved value");
    check(reopened.change(SettingScope::Workspace,false,theme_setting,std::string("dark")) &&
        reopened.theme()=="dark" &&
        reopened.change(SettingScope::Workspace,false,theme_setting,{}) && reopened.theme()=="light",
        "A workspace change and reset must reveal the actual user default");
    const auto user_bytes=read(profile);
    check(!reopened.change(SettingScope::User,true,"ShowObjects",std::string("Ctrl+B")) &&
        reopened.error().find("Primary Side Bar")!=std::string::npos && read(profile)==user_bytes,
        "A conflicting user chord changed the file or omitted the existing owner");
    check(!reopened.change(SettingScope::Workspace,true,"ShowObjects",std::string("Alt+F4")) &&
        !reopened.change(SettingScope::Workspace,false,scale_setting,8.0),
        "The settings model accepted a reserved shortcut or out-of-range value");
    check(reopened.change(SettingScope::Workspace,true,"ShowObjects",std::string()) &&
        reopened.shortcuts().chords[static_cast<std::size_t>(Id::Header_ShowObjects)]==0 &&
        reopened.change(SettingScope::Workspace,true,"ShowObjects",{}) &&
        reopened.shortcuts().chords[static_cast<std::size_t>(Id::Header_ShowObjects)]==ImGuiKey_O,
        "Remove and reset did not unbind and restore the inherited shortcut");

    auto values=reopened.values();
    const auto intact=values.serialize(SettingScope::User);
    check(!values.restore(SettingScope::User,"settings-v1 617070656172616e63652e7363616c65 n4.5") &&
        values.serialize(SettingScope::User)==intact,"A bad persisted setting changed the valid user layer");
    using Registry=rmlui_visual::ActionRegistry;
    Registry actions;
    bool invoked=false;
    std::string hint="O";
    actions.add({"show","Show objects","View","","",{{"palette"}}},[&]{invoked=true;},
        {},[&]{return hint;});
    const auto target=actions.capture_actions("palette");
    hint="Ctrl+Shift+Y";
    check(actions.present(target).front().definition.shortcut==hint &&
        actions.invoke(target.front()) && invoked,"Changing the label invalidated a captured action");

    ShortcutDefinition left{{"left","Left action","Left view",std::string("Ctrl+F11"),{},{},{}},{"left-view"}};
    ShortcutDefinition right{{"right","Right action","Right view",std::string("Ctrl+F11"),{},{},{}},{"right-view"}};
    Settings scoped({left.setting,right.setting});
    check(!shortcut_conflict(left,{right},scoped,true),"Disjoint view bindings conflicted");
    right.views.push_back("left-view");
    const std::vector scope_entries{right};
    check(shortcut_conflict(left,scope_entries,scoped,true)==&scope_entries.front(),
        "Overlapping view contexts failed to identify the owner");
}

inline void contributed(const std::filesystem::path& directory,const std::filesystem::path& project_path,
        const std::string& saved) {
    using namespace rmlui_visual;
    const auto packages=directory/"shortcut-packages";
    std::filesystem::create_directories(packages);
    write(packages/"document-tools.rvis.json",read(std::filesystem::u8path(QPX_TEST_UI_DOCUMENT_EXTENSION_SOURCE)));
    extension_checks::ExtensionDirectory environment;
    environment.use(packages);
    constexpr auto extension_id="org.rmlui-visual.document-tools.inspect";
    constexpr auto extension_row="extension.org.rmlui-visual.document-tools.inspect";
    constexpr auto package="org.rmlui-visual.document-tools";
    constexpr auto view="org.rmlui-visual.document-tools.summary";
    constexpr auto unbound=ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Y;
    constexpr auto remap=ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_F11;
    constexpr auto defaults=ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_F12;
    const auto profile=directory/"contributed-shortcuts.ini", layout=directory/"contributed-workspace.ini";
    ui::DesktopApplicationScope desktop(std::nullopt,profile);
    auto options=collection_controls_checks::options(layout,"project");
    collection_controls_checks::Replay replay;
    constexpr auto surface="workbench settings";
    const auto row=collection_control_id(view,"details",view);
    const auto inspecting=[&] {
        return std::any_of(replay.trace.layout.items.begin(),replay.trace.layout.items.end(),[](const auto& item) {
            return item.surface=="dialog/Image information";
        });
    };
    replay.trace.workflow.before_frame=[&](int number) {
        replay.begin(number);
        replay.key(4,ImGuiMod_Ctrl|ImGuiKey_Comma);
        replay.click(10,surface,":shortcuts");
        replay.type(16,"viewer.showAllObjects");
        replay.click(22,surface,"viewer.showAllObjects");
        replay.click(27,surface,":record");
        replay.key(33,unbound);
        replay.click(38,surface,":apply");
        replay.key(46,ImGuiMod_Ctrl|ImGuiKey_A);
        replay.type(50,"Inspect current document");
        replay.click(55,surface,extension_row);
        replay.click(60,surface,":record");
        replay.key(66,unbound);
        replay.click(71,surface,":apply");
        replay.key(79,remap);
        replay.click(84,surface,":apply");
        replay.key(92,ImGuiKey_Escape);
        replay.key(97,unbound);
        replay.click(102,"activity/extension",package);
        replay.click(114,"sidebar/extension",row);
        replay.key(121,defaults);
        replay.key(127,remap);
        replay.key(136,ImGuiKey_Escape);
        replay.key(142,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(147,"Inspect current document");
        replay.key(154,remap);
        replay.key(160,ImGuiKey_Enter);
        replay.key(170,ImGuiKey_Escape);
    };
    replay.trace.commands.after_frame=[&](const auto& context,const auto& fired) {
        if(replay.frame==44) {
            const auto* message=replay.find(surface,":message");
            check(ui::effective_chord(Id::Viewer_ShowAllObjects)==unbound,
                std::string("The settings editor refused a previously unbound native action")+(message?" · "+message->caption:""));
        }
        if(replay.frame==76) {
            const auto* message=replay.find(surface,":message");
            check(context.dialog_open && message && message->caption.find("Show all objects")!=std::string::npos &&
                message->caption.find("Outside text")!=std::string::npos,"The contributed conflict omitted the native action and its context");
        }
        if(replay.frame==97)check(fired[std::size_t(Id::Viewer_ShowAllObjects)],"The newly assigned shortcut never invoked the native action");
        if(replay.frame==125)check(!inspecting(),"The old contributed chord still dispatched");
        if(replay.frame==133)check(inspecting(),"The remapped chord did not inspect the focused slide");
        if(replay.frame==151) {
            const auto* label=replay.find("quick pick shortcut",extension_id);
            check(label && label->caption=="Ctrl+Shift+F11","The palette did not show the contributed binding");
        }
        if(replay.frame==157)check(context.dialog_open && !inspecting(),"The contributed chord leaked through the modal picker");
        if(replay.frame==167)check(inspecting(),"Accepting the palette action did not inspect the focused slide");
    };
    const auto report=run_project_gui(Project::open(project_path.u8string()),176,{},options);
    check(report.layout_saved && read(layout).find("; qupathxx object-filter=all\n")!=std::string::npos &&
        read(project_path)==saved,"Shortcut editing changed the saved project or failed to apply the native filter");

    ViewLayout views({});
    views.add_container("primary.views",ViewArea::PrimarySideBar);
    ActionRegistry actions;
    Extensions extensions(views,actions);
    extensions.register_sidebar(ViewArea::PrimarySideBar,"primary.views");
    extensions.register_action("workbench.document.inspect",[](const auto&){});
    extensions.discover(packages);
    ui::GuiPreferences reopened(profile,extensions.setting_definitions(),&extensions);
    extensions.use_shortcuts(reopened.keys());
    extensions.set_editor_target("project","slide");
    const auto context=extensions.action_context(editor_action_view);
    const auto menu=actions.actions_at(editor_title_actions,context);
    check(menu.size()==1 && menu.front().definition.shortcut=="Ctrl+Shift+F11" &&
        reopened.shortcut_label(extension_row)=="Ctrl+Shift+F11" &&
        reopened.change(SettingScope::Workspace,true,extension_row,SettingValue{std::string{}}) &&
        reopened.shortcut_label(extension_row).empty() && reopened.change(SettingScope::Workspace,true,extension_row,{}) &&
        reopened.shortcut_label(extension_row)=="Ctrl+Shift+F11","The editor menu or inherited extension shortcut did not restore");
    std::cout<<"Unbound and contributed shortcuts passed physical recording, contextual conflicts, menu and palette labels, modal ownership and restore\n";
}

inline void run(const std::filesystem::path& directory) {
    using namespace rmlui_visual;
    std::filesystem::create_directories(directory);
    const auto profile=directory/"settings-v1.ini";
    model(profile);
    ui::GuiPreferences a(profile);
    check(a.change(SettingScope::Workspace,false,theme_setting,std::string("dark")) &&
        a.change(SettingScope::Workspace,false,scale_setting,2.0),"Could not prepare a workspace layer");
    const auto layout_a=directory/"a.ini",layout_b=directory/"b.ini";
    const auto layout_head="; qupathxx workspace layout v1\n; qupathxx sidebar=project\n";
    write(layout_a,std::string(layout_head)+a.workspace_header());
    write(layout_b,std::string(layout_head)+"; qupathxx sidebar-collapsed=primary\n"+
        ui::GuiPreferences(profile).workspace_header());

    const auto project_path=directory/"settings-project.qpxproj";
    Project seed;
    auto image=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,100)));
    image->add_rectangle({410,308,40,60});
    const auto image_id=seed.add_document(image,"Preferences fixture");
    seed.set_view(image_id,{{440,330},1.5,{}});
    seed.save_new(project_path.u8string());
    const auto saved=read(project_path),before=read(profile);
    ui::DesktopApplicationScope desktop(std::nullopt,profile);
    GuiOptions options;
    options.docked_workspace=true;options.width=1440;options.height=940;
    options.settle_tiles=true;options.autosave_interval_seconds=0;
    options.layout_path=layout_a.u8string();
    auto project=Project::open(project_path.u8string());
    workbench_action_checks::TraceScope trace;
    int frame=0, pointer_since=-1;
    ImVec2 point;
    std::optional<bool> button_event;
    constexpr auto remap=ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_Y;
    const auto row=[&](std::string_view surface,std::string_view id) {
        return std::find_if(trace.layout.items.begin(),trace.layout.items.end(),[&](const auto& item) {
            return (surface.empty() || item.surface==surface) && (item.command==id || item.caption==id);
        });
    };
    const auto click=[&](int start,std::string_view surface,std::string_view id) {
        if(frame==start) {
            const auto found=row(surface,id);
            std::string shown;
            if(found==trace.layout.items.end())for(const auto& item:trace.layout.items)
                if(item.surface==surface)shown+=" / "+item.command;
            check(found!=trace.layout.items.end(),"Missing setting control "+std::string(id)+" at "+
                std::to_string(frame)+shown);
            point=found->rect.GetCenter();pointer_since=start;
        }
        if(frame==start+1 || frame==start+2)button_event=frame==start+1;
    };
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        button_event.reset();
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==4 || frame==5)physical(ImGuiMod_Ctrl|ImGuiKey_Comma,frame==4);
        click(10,"workbench settings","Keyboard Shortcuts");
        if(frame==16)io.AddInputCharactersUTF8("ShowObjects");
        click(22,"workbench settings","ShowObjects");
        click(26,"workbench settings",":record");
        if(frame==32 || frame==33)physical(ImGuiMod_Ctrl|ImGuiKey_B,frame==32);
        click(36,"workbench settings",":apply");
        if(frame==44 || frame==45)physical(remap,frame==44);
        click(49,"workbench settings",":apply");
        if(frame==55 || frame==56 || frame==69 || frame==70 || frame==100 || frame==101)
            physical(remap,frame==55 || frame==69 || frame==100);
        if(frame==61 || frame==62 || frame==88 || frame==89)
            io.AddKeyEvent(ImGuiKey_Escape,frame==61 || frame==88);
        if(frame==65 || frame==66)physical(ImGuiKey_O,frame==65);
        if(frame==76 || frame==77)physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==76);
        if(frame==81)io.AddInputCharactersUTF8("ShowObjects");
        click(93,"","##Image filter");
        if(pointer_since>=0)io.AddMousePosEvent(point.x,point.y);
        if(button_event)io.AddMouseButtonEvent(0,*button_event);
    };
    trace.commands.after_frame=[&](const auto& context,const auto& fired) {
        if(frame==2)check(ui::design::state.choice==ui::design::Theme::Dark &&
            std::abs(ui::design::scale()-2)<.001f,"Workspace settings did not drive the active desktop appearance");
        if(frame==41) {
            const auto diagnostic=row("workbench settings",":message");
            check(context.dialog_open && ui::effective_chord(Id::Header_ShowObjects)==ImGuiKey_O &&
                read(profile)==before && diagnostic!=trace.layout.items.end() &&
                diagnostic->caption.find("Primary Side Bar")!=std::string::npos,
                "An attempted conflict replaced the old binding or omitted the conflict owner");
        }
        if(frame==53)check(ui::effective_chord(Id::Header_ShowObjects)==remap &&
            std::string(ui::command_chord(Id::Shell_Objects))=="Ctrl+Shift+Y" &&
            ui::shell_labels()[static_cast<std::size_t>(ui::ShellCommand::Objects)].find("Ctrl+Shift+Y")!=std::string::npos,
            "The physical recording did not publish the effective binding and tooltip");
        if(frame==55)check(context.dialog_open && !fired[std::size_t(Id::Header_ShowObjects)],
            "A shortcut fired through the open settings dialog");
        if(frame==67)check(!context.dialog_open && trace.commands.objects_visible,"The old shortcut was still active or Escape did not close settings");
        if(frame==72)check(!trace.commands.objects_visible,"The remapped chord did not drive the native overlay");
        if(frame==84) {
            const auto hint=row("quick pick shortcut","ShowObjects");
            check(hint!=trace.layout.items.end() && hint->caption=="Ctrl+Shift+Y","The palette did not show the active shortcut");
        }
        if(frame==100)check(context.text_input && !context.dialog_open && !fired[std::size_t(Id::Header_ShowObjects)] &&
            !trace.commands.objects_visible,"The remap escaped the Project text field");
    };
    const auto report=run_project_gui(project,107,{},options);
    check(report.layout_saved && !project->dirty() && read(project_path)==saved,"Settings navigation changed the project or failed to persist layout A");
    check(read(profile)!=before,"The settings editor did not persist the user shortcut change");

    auto other=Project::open(project_path.u8string());
    options.layout_path=layout_b.u8string();
    trace.workflow.before_frame=[](int number) {if(!number)glfwSwapInterval(0);};
    trace.commands.after_frame=[&](const auto&,const auto&) {
        check(ui::design::state.choice==ui::design::Theme::Light && std::abs(ui::design::scale()-1.5)<.001f &&
            ui::effective_chord(Id::Header_ShowObjects)==remap,"The second layout did not inherit the user settings and shortcut");
    };
    const auto report_b=run_project_gui(other,6,{},options);
    check(report_b.layout_saved && !other->dirty() && read(project_path)==saved &&
        read(layout_b).find("; qupathxx sidebar-collapsed=primary")!=std::string::npos &&
        read(layout_a).find("; qupathxx sidebar-collapsed=primary")==std::string::npos,
        "Sharing user settings altered the separate workbench layout or project bytes");
    ui::GuiPreferences reopened(profile);
    reopened.read_workspace(read(layout_a));
    check(reopened.theme()=="dark" && reopened.scale()==2 &&
        reopened.shortcuts().chords[static_cast<std::size_t>(Id::Header_ShowObjects)]==remap,
        "The overridden layout did not reopen exactly");
    std::cout<<"Settings scopes and reset, physical shortcut recording, conflict refusal, modal/text focus, live labels, distinct reopen and exact project bytes passed\n";
    trace.commands.after_frame={};
    contributed(directory,project_path,saved);
}

}
