#pragma once

namespace extension_lifecycle_checks {
using namespace qpx;
using namespace rmlui_visual;
using extension_checks::substitute;
constexpr auto id="org.rmlui-visual.document-tools";
constexpr auto view="org.rmlui-visual.document-tools.summary";
constexpr auto inspect="org.rmlui-visual.document-tools.inspect";
constexpr auto setting="extension.org.rmlui-visual.document-tools.inspection";
constexpr auto primary=ViewArea::PrimarySideBar,secondary=ViewArea::SecondarySideBar;
constexpr auto right="tester.right";

inline void require(ExtensionChange result) {
    check(bool(result),"Extension operation failed: "+result.error);
}

struct Session {
    ViewLayout layout{{{"project",primary,true,"Project"}}};
    ActionRegistry actions;
    Settings settings{appearance_settings()};
    Extensions extensions{layout,actions};
    int invoked=0,host_invoked=0;

    void discover(const std::filesystem::path& directory,const std::vector<std::string>& disabled={}) {
        layout.add_container(right,secondary,"Secondary sidebar",{true,false,true});
        extensions.register_sidebar(primary,"project");
        extensions.register_sidebar(secondary,right);
        extensions.register_action("workbench.document.inspect",[&](const auto& target) {
            check(target.document_item=="exact-slide","An extension action changed document identity");
            ++invoked;
        });
        actions.add({"host.command","Host command"},[&]{++host_invoked;});
        extensions.use_settings(settings);
        extensions.restore_disabled(disabled);
        extensions.discover(directory);
        extensions.set_editor_target("test-project","exact-slide");
    }
    ExtensionInfo package() const {
        const auto packages=extensions.installed();
        const auto current=std::find_if(packages.begin(),packages.end(),[](const auto& info){return info.id==id;});
        check(current!=packages.end(),"Missing Document Tools installation metadata");
        return *current;
    }
    std::optional<ActionTarget> capture() const {
        return actions.capture_action(inspect,extensions.action_context(editor_action_view));
    }
};

inline void run(const std::filesystem::path& directory) {
    const auto inputs=directory/"files";
    std::filesystem::create_directories(inputs);
    auto source=read(std::filesystem::u8path(QPX_TEST_UI_DOCUMENT_EXTENSION_SOURCE));
    source=substitute(source,"\"id\": \"summary\"","\"id\": \"summary\", \"moveTargets\": [\"secondarySidebar\"]");
    const auto first=substitute(source,"\"apiVersion\": 5","\"apiVersion\": 5, \"version\": \"1.0.0\"");
    const auto second=substitute(substitute(substitute(first,"1.0.0","2.0.0"),
        "\"Document Tools\"","\"Document Tools Updated\""),
        "\"id\": \"details\", \"title\": \"Inspect current document\"",
        "\"id\": \"details\", \"title\": \"Inspect updated document\"");
    const auto input=[&](std::string_view name,const std::string& contents) {
        const auto path=std::filesystem::absolute(inputs/(std::string(name)+".rvis.json"));
        write(path,contents);
        return path;
    };
    const auto v1=input("first",first),v2=input("second",second);
    const auto bad_api=input("unsupported",substitute(second,"\"apiVersion\": 5","\"apiVersion\": 99"));
    const auto bad_host=input("missing-handler",substitute(second,"workbench.document.inspect","absent.document.inspect"));
    const auto bad_settings=input("incompatible-settings",substitute(second,"\"enabled\", \"paused\"","\"enabled\""));
    const auto same_version=input("conflicting-version",substitute(first,"\"Document Tools\"","\"Conflicting Label\""));
    const auto registry=std::filesystem::absolute(directory/"installed");
    Session live;
    live.discover(registry);
    require(live.extensions.install(v1));
    check(live.package().version=="1.0.0" && live.package().enabled && !live.package().can_rollback &&
        live.settings.find(setting) && live.layout.place_view({view,right,{}}),"Install did not publish the expected contribution");
    const auto layout=live.layout.serialize();
    const auto record=live.package().manifest;
    const auto original=read(record);
    const auto stale=live.capture(),host=live.actions.capture_action("host.command");
    check(stale && host,"Missing installed and native action bindings");

    Session prior;
    prior.discover(registry);
    check(prior.package().version=="1.0.0","A second session did not read the first version");
    check(live.settings.set(SettingScope::User,setting,std::string("paused")),"Cannot stage a saved extension setting");
    for(const auto& invalid:{bad_api,bad_host,bad_settings,same_version}) {
        const auto result=live.extensions.install(invalid);
        check(!result && read(record)==original && live.layout.serialize()==layout && live.package().version=="1.0.0" &&
            live.settings.value(setting)==SettingValue{std::string("paused")},"Rejected update mutated the active package");
    }
    check(live.settings.reset(SettingScope::User,setting) && live.actions.invoke(*stale) && live.invoked==1,
        "Rejected update invalidated the working action");
    require(live.extensions.install(v1));
    check(live.actions.invoke(*stale),"An identical install invalidated a captured action");

    const auto pending=record.parent_path()/".pending";
    check(std::filesystem::create_directory(pending),"Could not create the controlled write failure");
    const auto fault=live.extensions.install(v2);
    check(!fault && read(record)==original && live.layout.serialize()==layout && live.actions.invoke(*stale),
        "Staging survived a failed record write with a partial activation");
    check(std::filesystem::remove(pending),"Could not clear the controlled write failure");
    require(live.extensions.install(v2));
    const auto updated=read(record);
    const auto active=live.capture();
    check(updated!=original && live.package().version=="2.0.0" && live.package().can_rollback &&
        live.package().rollback_version=="1.0.0" &&
        live.layout.serialize()==layout && live.layout.selected(secondary)==view && active &&
        !live.actions.invoke(*stale) && live.actions.invoke(*active) && live.actions.invoke(*host) && live.host_invoked==1,
        "Upgrade lost layout identity or retained the retired binding");
    check(!prior.extensions.remove(id) && read(record)==updated && prior.actions.invoke(*prior.capture()),
        "A stale session overwrote the newer package record");

    require(live.extensions.rollback(id));
    check(live.package().version=="1.0.0" && live.layout.serialize()==layout && !live.actions.invoke(*active) &&
        live.actions.invoke(*live.capture()),"Roll Back did not restore the earlier binding and layout");
    check(live.settings.set(SettingScope::Workspace,setting,std::string("paused")) &&
        live.extensions.set_enabled(id,false),"Cannot preserve a disabled plugin and its setting");
    require(live.extensions.remove(id));
    check(!live.package().present && live.package().can_rollback && !live.settings.find(setting) &&
        !live.extensions.has_view(view) && !live.capture() && live.extensions.disabled_ids().count(id)==1,
        "Removal retained live contributions or lost the disabled state");

    Session reopened;
    reopened.discover(registry,{id});
    check(reopened.layout.restore(live.layout.serialize()) &&
        reopened.settings.restore(SettingScope::Workspace,live.settings.serialize(SettingScope::Workspace)) &&
        !reopened.package().present,"Removed package was not dormant on reopen");
    require(reopened.extensions.install(v2));
    check(!reopened.package().enabled && reopened.extensions.set_enabled(id,true) &&
        reopened.layout.selected(secondary)==view && reopened.settings.value(setting)==SettingValue{std::string("paused")} &&
        !reopened.actions.invoke(*reopened.capture()),"Reinstall lost placement, saved settings, or disablement");
    check(read(v1)==first && read(v2)==second,"Package operations altered an import file");
    std::cout<<"Local extension store passed versioning, failed schema/capability/settings/write, contested update, rollback, removal and layout/settings reopen\n";

    const auto desktop=std::filesystem::absolute(directory/"desktop");
    const auto install=desktop/"packages";
    std::filesystem::create_directories(install);
    extension_checks::ExtensionDirectory environment;
    environment.use(install);
    ui::DesktopApplicationScope desktop_scope(std::nullopt);
    const auto project_file=desktop/"extensions.qpxproj";
    Project source_project;
    const auto slide=source_project.add_document(std::make_shared<Document>(
        Image(1024,768,std::vector<std::uint8_t>(1024*768*3,130))),"Local extensions fixture");
    source_project.set_active_image(slide);
    source_project.set_view(slide,{{520,390},1.5,{}});
    source_project.save_new(project_file.u8string());
    const auto saved=read(project_file);
    auto options=collection_controls_checks::options(desktop/"extensions.ini","project");
    options.width=1820;

    collection_controls_checks::Replay replay;
    constexpr auto settings="header menus",management="ui extension management",sidebar="sidebar/extension";
    constexpr auto manager_action="ManageUiExtensions";
    constexpr auto first_caption="Inspect current document",second_caption="Inspect updated document";
    const auto row=collection_control_id(view,"details",view);
    const auto record_path=install/".packages"/(std::string(id)+".json");
    const auto installed_view=[&](const char* caption,bool moved) {
        const auto* control=replay.find(sidebar,row);
        if(!control || control->caption!=caption)return false;
        const auto* dock=ImGui::FindWindowByName(GuiWorkspace::secondary_views_pane);
        return !moved || (dock && dock->DockNode && dock->InnerRect.Contains(control->rect.GetCenter()));
    };
    const auto activity=[&] {return replay.find("activity/extension",id)!=nullptr;};
    const auto show_error=[&] {
        const auto* entry=replay.find("status/Workbench","Activity");
        return entry && entry->caption=="Error";
    };
    ImVec2 gear;
    const auto settings_menu=[&](int at) {
        auto& io=ImGui::GetIO();
        if(replay.frame==at) {
            replay.pointer=gear;
            io.AddMousePosEvent(gear.x,gear.y);
        }
        if(replay.frame==at+1 || replay.frame==at+2)io.AddMouseButtonEvent(0,replay.frame==at+1);
        replay.click(at+6,settings,manager_action);
    };
    const auto manager_palette=[&](int at) {
        replay.key(at,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(at+4,manager_action);
        replay.key(at+8,ImGuiKey_Enter);
    };
    const auto choose_file=[&](int at,const std::filesystem::path& file,bool gear_entry=false) {
        if(gear_entry)settings_menu(at);
        else manager_palette(at);
        replay.click(at+14,management,":install");
        if(replay.frame==at+22) {
            const auto* picker=ImGui::GetTopMostPopupModal();
            check(picker && std::string_view(picker->Name)=="Choose import file","Install did not open the native file picker");
            ImGui::ActivateItemByID(ImHashStr("###Filename",0,picker->ID));
        }
        replay.type(at+25,file.u8string().c_str());
        replay.click(at+30,"dialog/Choose import file","Choose file");
        replay.key(at+36,ImGuiKey_Escape);
    };
    const auto manage=[&](int at,bool remove,const char* version,const char* rollback) {
        manager_palette(at);
        replay.type(at+14,id);
        if(replay.frame==at+19) {
            const auto item="package/"+std::string(id);
            const auto* package=replay.find(management,item);
            check(package,"The filtered extension list lost its exact package ID");
        }
        replay.key(at+21,ImGuiKey_Enter);
        if(replay.frame==at+26) {
            const auto* detail=replay.find(management,":message");
            check(detail && detail->caption.find(id)!=std::string::npos && detail->caption.find(version)!=std::string::npos &&
                detail->caption.find(std::string("Roll Back ")+rollback)!=std::string::npos,
                "The keyboard-selected package showed an incorrect installed or rollback version");
        }
        replay.key(at+28,ImGuiKey_DownArrow);
        replay.key(at+30,ImGuiKey_DownArrow);
        if(remove)replay.key(at+32,ImGuiKey_DownArrow);
        replay.key(at+34,ImGuiKey_Enter);
        replay.key(at+38,ImGuiKey_Escape);
    };
    const auto launch=[&](int frames,const auto& input,const auto& observe,const char* operation,std::string capture={}) {
        replay.pointer.reset();
        replay.trace.layout.items.clear();
        replay.trace.workflow.before_frame=[&](int number){replay.begin(number);input();};
        replay.trace.commands.after_frame=[&](const auto&,const auto&){observe(replay.frame);};
        auto project=Project::open(project_file.u8string());
        const auto result=run_project_gui(project,frames,capture,options);
        check(result.active_image==slide && result.canvas_visible && result.tiles_settled &&
            result.final_zoom==1.5 && std::abs(result.final_center.x-520)<1e-8 && std::abs(result.final_center.y-390)<1e-8 &&
            result.layout_error.empty() && read(project_file)==saved && !project->dirty(),
            std::string("Extension management changed the saved project or active slide during ")+operation);
        return result;
    };
    launch(92,[&] {
        choose_file(5,v1,true);
        replay.click(45,"activity/extension",id);
        replay.key(56,ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P);
        replay.type(60,"Move View");replay.key(64,ImGuiKey_Enter);
        replay.type(68,"Document Actions");replay.key(72,ImGuiKey_Enter);
        replay.type(76,"Dock on right");replay.key(80,ImGuiKey_Enter);
    },[&](int frame) {
        if(frame==3) {
            const auto* dock=ImGui::FindWindowByName(GuiWorkspace::project_pane);
            check(dock && dock->DockNode && !activity(),"The empty extension fixture needs its Project sidebar");
            const float row_height=ui::design::metrics.activity_row*ui::design::scale();
            gear={row_height*.5f,dock->Pos.y+dock->Size.y-row_height*.5f};
        }
        if(frame==51)check(installed_view(first_caption,false),"Install did not mount the new extension from its Activity Bar item");
        if(frame==89)check(installed_view(first_caption,true),"The installed extension did not move to the secondary sidebar");
    },"install and move");
    const auto native_original=read(record_path);
    check(!native_original.empty(),"The desktop chooser did not save a package record");
    launch(94,[&] {
        choose_file(5,bad_api);
        choose_file(52,v2);
    },[&](int frame) {
        if(frame==3)check(installed_view(first_caption,true),"The installed package or moved view was missing after relaunch");
        if(frame==39) {
            const auto* diagnostic=replay.find(management,":message");
            check(diagnostic && diagnostic->caption.find("Unsupported UI extension API version")!=std::string::npos,
                "The extension manager hid a compatibility error after the chooser closed");
        }
        if(frame==43)check(show_error() && installed_view(first_caption,true) && read(record_path)==native_original,
            "Rejected desktop upgrade did not show an error or changed the working package");
        if(frame==90)check(!show_error() && installed_view(second_caption,true) && read(record_path)!=native_original,
            "Desktop upgrade lost the view placement or left the rejection visible");
    },"refusal and upgrade");
    launch(94,[&] {
        manage(5,false,"2.0.0","1.0.0");
        manage(52,true,"1.0.0","2.0.0");
    },[&](int frame) {
        if(frame==43)check(installed_view(first_caption,true),"Roll Back did not restore the earlier view in place");
        if(frame==90)check(!activity() && !replay.find(sidebar,row),"Removal left a mounted contribution");
    },"rollback and removal");
    const auto capture=desktop/"reinstalled.ppm";
    const auto report=launch(47,[&] {choose_file(5,v2);},[&](int frame) {
        if(frame==3)check(!activity() && !replay.find(sidebar,row),"The removed package returned after relaunch");
        if(frame==43)check(activity() && installed_view(second_caption,true),"Reinstall did not restore the dormant view placement");
    },"reinstall",capture.u8string());
    std::ifstream pixels(capture,std::ios::binary);
    std::string magic;int width=0,height=0,maximum=0;
    pixels>>magic>>width>>height>>maximum;pixels.get();
    const auto box=report.canvas_content_bounds;
    const int x=int(box.x+box.width*.5),y=int(box.y+box.height*.5);
    check(magic=="P6" && maximum==255 && x>=0 && x<width && y>=0 && y<height,"Invalid reinstalled extension capture");
    pixels.seekg(3ll*(width*y+x),std::ios::cur);
    std::array<unsigned char,3> rgb{};
    pixels.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
    check(rgb==std::array<unsigned char,3>{130,130,130} && read(v1)==first && read(v2)==second,
        "Desktop package management changed the slide pixels or import files");
    std::cout<<"Native UI Extensions passed searchable keyboard details, installed and rollback versions, compatibility, chooser install, update, rollback, removal, reinstall, moved-view restore, RGB and saved project identity\n";
}
}
