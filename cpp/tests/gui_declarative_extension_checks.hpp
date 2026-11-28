#pragma once

#include "qupathxx/image_data_properties.hpp"

namespace declarative_extension_checks {
using namespace qpx;
using namespace rmlui_visual;
constexpr auto package="org.rmlui-visual.document-tools";
constexpr auto view="org.rmlui-visual.document-tools.summary";
constexpr auto guidance="org.rmlui-visual.document-tools.guidance";
constexpr auto reveal="org.rmlui-visual.document-tools.open";
constexpr auto inspect="org.rmlui-visual.document-tools.inspect";
constexpr auto setting="extension.org.rmlui-visual.document-tools.inspection";
constexpr auto shortcut="Ctrl+Shift+F12";

inline void contract(const std::filesystem::path& directory,const std::string& manifest) {
    using extension_checks::substitute;
    const auto packages=directory/"contract";
    std::filesystem::create_directories(packages);
    write(packages/"valid.rvis.json",manifest);
    write(packages/"invalid.rvis.json",substitute(substitute(manifest,package,"demo.bad-context"),
        "editor.hasDocument","editor.unknown"));
    write(packages/"duplicate-shortcut.rvis.json",substitute(manifest,package,"demo.other-document-tools"));
    ViewLayout layout({});
    layout.add_container("primary.views",ViewArea::PrimarySideBar);
    ActionRegistry actions;
    Extensions extensions(layout,actions);
    extensions.register_sidebar(ViewArea::PrimarySideBar,"primary.views");
    std::vector<std::string> inspected;
    extensions.register_action("workbench.document.inspect",[&](const auto& target){inspected.push_back(target.document_item);});
    extensions.discover(packages);
    check(extensions.action_context({}).view.empty(),"An unfocused workbench must have an empty action context");
    const auto installed=extensions.installed();
    check(installed.size()==3 && std::count_if(installed.begin(),installed.end(),[](const auto& item){return item.enabled;})==2 &&
        !layout.container_available("demo.bad-context") && extensions.setting_definitions().size()==2,
        "Schema rejection left incomplete contributions or rejected valid packages");
    extensions.set_editor_target("project/1","image-17");
    auto editor=extensions.action_context(editor_action_view);
    check(actions.describe(inspect,editor)->definition.shortcut.empty() &&
        !extensions.invoke_shortcut(shortcut,editor_action_view),"Conflicting extension defaults dispatched a command");
    check(extensions.set_enabled("demo.other-document-tools",false),"Disable the conflicting package");
    check(actions.describe(inspect,editor)->definition.shortcut==shortcut && actions.invoke(reveal) &&
        extensions.invoke_shortcut(shortcut,view) && inspected==std::vector<std::string>{"image-17"},
        "The unique shortcut did not use the exact focused view target");
    auto captured=actions.capture_action(inspect,extensions.action_context(view));
    extensions.set_editor_target("project/2","image-19");
    check(captured && !actions.invoke(*captured) && !actions.status(inspect,editor).enabled,
        "A command captured before changing documents still invoked");
    extensions.set_editor_target();
    editor=extensions.action_context(editor_action_view);
    check(!actions.status(inspect,editor).visible,"The document predicate did not hide the command");
    extensions.set_editor_target("project/2","image-19");
    extensions.reserve_shortcuts([](auto key){return key==shortcut;});
    check(actions.describe(inspect,extensions.action_context(editor_action_view))->definition.shortcut.empty() &&
        !extensions.invoke_shortcut(shortcut,editor_action_view),"A plugin took the host's shortcut");
    extensions.reserve_shortcuts({});

    const auto profile=directory/"settings.ini";
    ui::GuiPreferences preferences(profile,extensions.setting_definitions());
    extensions.use_settings(preferences.values());
    check(preferences.change(SettingScope::User,false,setting,SettingValue{std::string("paused")}) &&
        preferences.change(SettingScope::Workspace,false,setting,SettingValue{std::string("enabled")}),
        "Native settings could not save both contributed layers");
    ui::GuiPreferences reopened(profile,extensions.setting_definitions());
    reopened.read_workspace(preferences.workspace_header());
    extensions.use_settings(reopened.values());
    check(actions.status(inspect,extensions.action_context(view)).enabled &&
        reopened.change(SettingScope::Workspace,false,setting,{}) &&
        !actions.status(inspect,extensions.action_context(view)).enabled &&
        !extensions.invoke_shortcut(shortcut,view),"Reopened setting layers changed command availability");
    Settings missing({});
    check(missing.restore(SettingScope::User,reopened.values().serialize(SettingScope::User)) &&
        missing.serialize(SettingScope::User)==reopened.values().serialize(SettingScope::User),
        "Reopening without an extension erased its saved setting");
    extensions.use_settings(preferences.values());
}

inline void run(const std::filesystem::path& directory) {
    const auto manifest=read(std::filesystem::u8path(QPX_TEST_UI_DOCUMENT_EXTENSION_SOURCE));
    const auto packages=directory/"packages";
    std::filesystem::create_directories(packages);
    const auto package_file=packages/"document-tools.rvis.json";
    write(package_file,manifest);
    contract(directory,manifest);
    extension_checks::ExtensionDirectory environment;
    environment.use(packages);
    ui::DesktopApplicationScope desktop(std::nullopt);
    auto project=std::make_shared<Project>();
    const auto add=[&](int sample,const char* metadata) {
        auto document=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,static_cast<std::uint8_t>(sample))));
        ImageDataValue value;value.value=std::string(metadata);
        document->set_image_data_properties(std::make_shared<const ImageDataProperties>(
            ImageDataValue::Map{{"Document tools fixture",std::move(value)}}));
        const auto id=project->add_document(document,"Same slide");
        project->set_view(id,{{520,390},1.5,{}});
        return id;
    };
    const auto first=add(90,"Inspect first slide only"),second=add(130,"Inspect second slide only");
    project->set_active_image(first);
    project->set_image_details(second,std::nullopt,{"second-scan"});
    const auto project_file=directory/"document-tools.qpxproj";
    const auto layout_file=directory/"document-tools.ini";
    project->save_new(project_file.u8string());
    const auto saved=read(project_file);
    auto options=collection_controls_checks::options(layout_file,"project");
    const auto summary=collection_control_id(view,"details",view);
    const auto guide=collection_control_id(guidance,"scope",guidance);
    constexpr auto sidebar="sidebar/extension";
    constexpr auto sidebar_frame="sidebar/extension-frame";
    collection_controls_checks::Replay replay;
    const auto caption=[&](std::string_view surface,std::string_view value) {
        return std::find_if(replay.trace.layout.items.begin(),replay.trace.layout.items.end(),[&](const auto& item) {
            return item.surface==surface && item.caption==value;
        });
    };
    const auto inspect_dialog=[&](std::string_view value) {
        return caption("dialog/Image information",value)!=replay.trace.layout.items.end();
    };
    const auto dialog_captions=[&] {
        std::string result;
        for(const auto& item:replay.trace.layout.items)if(item.surface=="dialog/Image information")
            result+=" / "+item.caption;
        return result;
    };
    constexpr auto palette_key=ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P;
    constexpr auto inspect_key=ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_F12;
    replay.trace.workflow.before_frame=[&](int number) {
        replay.begin(number);
        auto& io=ImGui::GetIO();
        replay.click(5,"activity/extension",package);
        if(number==16) {
            const auto layout=caption(sidebar_frame,"Panel layout");
            check(layout!=replay.trace.layout.items.end(),"The contributed view had no local layout/actions menu");
            replay.pointer=layout->rect.GetCenter();
            io.AddMousePosEvent(replay.pointer->x,replay.pointer->y);
        }
        if(number==17 || number==18)io.AddMouseButtonEvent(0,number==17);
        replay.click(23,sidebar_frame,inspect);
        replay.key(32,ImGuiKey_Escape);
        replay.key(38,ImGuiMod_Ctrl|ImGuiKey_P);
        replay.type(42,"second-scan");
        replay.key(47,ImGuiKey_Enter);
        replay.click(54,sidebar,summary);
        replay.key(61,inspect_key);
        replay.key(70,ImGuiKey_Escape);
        replay.click(78,sidebar,summary);
        replay.key(83,palette_key);
        replay.type(87,"Inspect current document");
        replay.key(92,ImGuiKey_Enter);
        replay.key(101,ImGuiKey_Escape);
        replay.click(108,sidebar,summary);
    };
    replay.trace.commands.after_frame=[&](const auto&,const auto&) {
        if(replay.frame==13) {
            const auto* a=replay.find(sidebar,summary);
            const auto* b=replay.find(sidebar,guide);
            check(a && b && a->rect.Max.y<b->rect.Min.y,"The declared stack did not render both bodies in the primary sidebar");
        }
        if(replay.frame==29)check(inspect_dialog("Inspect first slide only") && !inspect_dialog("Inspect second slide only"),
            "The view action did not inspect the exact first slide"+dialog_captions());
        if(replay.frame==66 || replay.frame==97)
            check(inspect_dialog("Inspect second slide only") && !inspect_dialog("Inspect first slide only"),
                "The shortcut or palette action did not inspect the exact second slide at frame "+
                std::to_string(replay.frame)+dialog_captions());
    };
    const auto capture=directory/"document-tools.ppm";
    const auto report=run_project_gui(project,114,capture.u8string(),options);
    check(report.active_image==second && report.final_zoom==1.5 && std::abs(report.final_center.x-520)<1e-8 &&
        std::abs(report.final_center.y-390)<1e-8 && read(project_file)==saved && !project->dirty(),
        "Extension commands changed the slide identity, camera or saved project bytes");
    std::ifstream pixels(capture,std::ios::binary);
    std::string magic;int width=0,height=0,max=0;
    pixels>>magic>>width>>height>>max;pixels.get();
    const auto canvas=report.canvas_content_bounds;
    const auto x=int(canvas.x+canvas.width*.5),y=int(canvas.y+canvas.height*.5);
    check(magic=="P6" && max==255 && x>=0 && y>=0 && x<width && y<height,"Extract the sampled slide RGB");
    pixels.seekg(3ll*(y*width+x),std::ios::cur);
    std::array<unsigned char,3> rgb{};
    pixels.read(reinterpret_cast<char*>(rgb.data()),rgb.size());
    check(rgb==std::array<unsigned char,3>{130,130,130},"The contributed sidebar changed rendered slide RGB");

    auto portable=read(layout_file);
    portable=portable.substr(0,portable.find("[Window]"));
    ui::GuiPreferences paused({},{{setting,"Document inspection","Document Tools",std::string("enabled"),{"enabled","paused"}}});
    check(paused.change(SettingScope::Workspace,false,setting,SettingValue{std::string("paused")}),"Save a paused extension setting");
    const auto line=portable.find("; qupathxx settings=");
    check(line!=std::string::npos,"The native layout has no settings payload");
    const auto payload=paused.workspace_header();
    portable.replace(line,portable.find('\n',line)-line,payload.substr(0,payload.find('\n')));
    write(layout_file,portable);
    replay.pointer.reset();
    replay.trace.workflow.before_frame=[&](int number) {
        replay.begin(number);
        replay.click(10,sidebar,summary);
        replay.key(16,inspect_key);
        replay.key(23,palette_key);
        replay.type(27,"Inspect current document");
        replay.key(32,ImGuiKey_Enter);
    };
    replay.trace.commands.after_frame=[&](const auto&,const auto&) {
        if(replay.frame==8)check(replay.find(sidebar,summary) && replay.find(sidebar,guide),
            "Portable reopen lost the contributed stack");
        if(replay.frame==38)check(replay.find("quick pick",inspect) && !inspect_dialog("Inspect second slide only"),
            "Reopened settings did not disable the contributed palette action");
    };
    check(run_project_gui(project,41,{},options).active_image==second && read(project_file)==saved,
        "Reopening the declarative extension changed the saved project");

    using extension_checks::substitute;
    const auto unrestricted=substitute(manifest,",\n    \"activityGlyph\": \"D\"","");
    for(const auto [area,stacked]:{std::pair{"secondarySidebar",true},std::pair{"panel",true},std::pair{"panel",false}}) {
        auto alternate=substitute(unrestricted,"primarySidebar",area);
        if(!stacked)alternate=substitute(std::move(alternate),"\"stacked\"","\"tabs\"");
        write(package_file,alternate);
        const auto layout=directory/(std::string(area)+(stacked?"-stack.ini":"-tabs.ini"));
        options=collection_controls_checks::options(layout,"project");
        write(layout,read(layout)+"; qupathxx panel-height=650\n");
        replay.pointer.reset();
        replay.trace.workflow.before_frame=[&](int number) {
            replay.begin(number);
            replay.key(5,palette_key);replay.type(9,"Show Document Tools");replay.key(14,ImGuiKey_Enter);
        };
        replay.trace.commands.after_frame=[&](const auto&,const auto&) {
            if(replay.frame!=22)return;
            const auto destination=std::string_view(area)=="panel"?"panel/extension":sidebar;
            check(replay.find(destination,summary) && (replay.find(destination,guide)!=nullptr)==stacked,
                "The declared region did not mount the requested tabbed or stacked presentation");
        };
        run_project_gui(project,25,{},options);
    }
    check(read(project_file)==saved && !project->dirty(),"Declared mounts changed saved project bytes");
    std::cout<<"Declarative extensions passed primary and secondary sidebars, stacked and tabbed Panel, exact slide actions, shortcut conflicts, settings and portable reopen\n";
}
}
