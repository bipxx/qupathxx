#pragma once

#include "../gui_workspace.hpp"
#include <rmlui_visual/extensions.hpp>

namespace extension_checks {
using namespace qpx;
using namespace rmlui_visual;
constexpr auto package_id="org.rmlui-visual.session-checklist";
constexpr auto view_id="org.rmlui-visual.session-checklist.checklist";
constexpr auto command_id="org.rmlui-visual.session-checklist.open";
constexpr auto panel=ViewArea::Panel;

inline std::string substitute(std::string text,std::string_view old,std::string_view replacement) {
    const auto at=text.find(old);
    check(at!=std::string::npos,"Extension fixture field missing");
    text.replace(at,old.size(),replacement);
    return text;
}

class ExtensionDirectory {
#ifdef _WIN32
    std::wstring previous_;
#else
    std::optional<std::string> previous_;
#endif
public:
    ExtensionDirectory() {
#ifdef _WIN32
        wchar_t* value=nullptr;std::size_t size=0;
        check(_wdupenv_s(&value,&size,L"QUPATHXX_UI_EXTENSIONS_DIR")==0,"Read extension directory override");
        const std::unique_ptr<wchar_t,decltype(&std::free)> owned(value,&std::free);
        if(value)previous_=value;
#else
        if(const auto* value=std::getenv("QUPATHXX_UI_EXTENSIONS_DIR"))previous_=value;
#endif
    }
    ~ExtensionDirectory() {
#ifdef _WIN32
        _wputenv_s(L"QUPATHXX_UI_EXTENSIONS_DIR",previous_.c_str());
#else
        if(previous_)setenv("QUPATHXX_UI_EXTENSIONS_DIR",previous_->c_str(),1);
        else unsetenv("QUPATHXX_UI_EXTENSIONS_DIR");
#endif
    }
    void use(const std::filesystem::path& path) const {
#ifdef _WIN32
        check(_wputenv_s(L"QUPATHXX_UI_EXTENSIONS_DIR",path.c_str())==0,"Set extension directory override");
#else
        check(setenv("QUPATHXX_UI_EXTENSIONS_DIR",path.c_str(),1)==0,"Set extension directory override");
#endif
    }
};

inline void invalid_packages(const std::filesystem::path& directory,const std::string& manifest) {
    std::filesystem::create_directories(directory);
    const auto invalid=substitute(manifest,package_id,"demo.unsupported");
    write(directory/"version.rvis.json",substitute(invalid,"\"apiVersion\": 1","\"apiVersion\": 99"));
    write(directory/"duplicate-field.rvis.json",substitute(manifest,"\"apiVersion\": 1","\"apiVersion\": 1, \"apiVersion\": 2"));
    write(directory/"unknown-field.rvis.json",substitute(manifest,"\"apiVersion\": 1","\"apiVersion\": 1, \"binary\": \"module\""));
    write(directory/"foreign-view.rvis.json",substitute(manifest,"\"revealView\": \"checklist\"","\"revealView\": \"results\""));
    const auto movable=substitute(manifest,"\"apiVersion\": 1","\"apiVersion\": 3");
    write(directory/"unknown-destination.rvis.json",substitute(movable,"\"id\": \"checklist\"",
        "\"id\": \"checklist\", \"moveTargets\": [\"floating\"]"));
    write(directory/"duplicate-destination.rvis.json",substitute(movable,"\"id\": \"checklist\"",
        "\"id\": \"checklist\", \"moveTargets\": [\"primarySidebar\", \"primarySidebar\"]"));
    write(directory/"duplicate-a.rvis.json",manifest);
    write(directory/"duplicate-b.rvis.json",manifest);
    ViewLayout layout({{"results",panel,true,"Results"}});
    ActionRegistry actions;
    Extensions extensions(layout,actions);
    const auto before=layout.serialize();
    extensions.discover(std::filesystem::absolute(directory));
    const auto installed=extensions.installed();
    std::string diagnoses;
    for(const auto& item:installed)diagnoses+=" "+item.manifest.filename().u8string()+" "+item.error;
    check(installed.size()==8 && std::all_of(installed.begin(),installed.end(),[](const auto& item) {
        return !item.error.empty() && !item.enabled;
    }) && layout.serialize()==before && actions.actions_at("palette").empty(),
        "Rejected manifests must leave no partial containers, providers or commands."+diagnoses);
    check(std::any_of(installed.begin(),installed.end(),[](const auto& item) {
        return item.id=="demo.unsupported" && item.error=="Unsupported UI extension API version";
    }),"An unsupported version must have a precise diagnosis");
}

inline void live_provider_contract(const std::filesystem::path& directory) {
    constexpr auto package="org.qupathxx.archived-results";
    constexpr auto view="org.qupathxx.archived-results.runs";
    constexpr auto action="org.qupathxx.archived-results.runs.inspect";
    constexpr auto latest="org.qupathxx.archived-results.latest";
    constexpr auto primary=ViewArea::PrimarySideBar;
    constexpr auto target="demo.sidebar";
    ViewLayout layout({{"results",panel,true,"Results"}});
    layout.add_container(target,primary,"Primary Side Bar",{true,false,true});
    ActionRegistry actions;
    {
        Extensions unavailable(layout,actions);
        const auto before=layout.serialize();
        unavailable.discover(directory);
        const auto reported=unavailable.installed();
        check(reported.size()==1 && !reported.front().enabled && !reported.front().error.empty() &&
            layout.serialize()==before && !actions.describe(action),"A missing host provider left partial contributions");
    }
    std::shared_ptr<const CollectionSnapshot> published;
    const auto publish=[&](std::string scope,std::vector<CollectionRow> rows) {
        auto snapshot=std::make_shared<CollectionSnapshot>();
        snapshot->state=rows.empty()?CollectionState::Empty:CollectionState::Ready;
        snapshot->scope=std::move(scope);
        snapshot->rows=std::move(rows);
        published=std::move(snapshot);
    };
    std::weak_ptr<int> lifetime;
    unsigned activations=0;
    bool visible=true,enabled=true;
    std::string invoked,view_item="image-1";
    ActionContext invoked_context;
    Extensions extensions(layout,actions);
    extensions.register_sidebar(primary,target);
    extensions.register_provider("qupathxx.archived-results",[&] {
        const auto subscription=std::make_shared<int>(++activations);
        lifetime=subscription;
        return LiveCollection{[&,subscription]{return published;},{{"inspect","Inspect fake result",
            [&,subscription](const ActionContext& target){invoked=target.scope+"/"+target.item;},
            [&](const ActionContext&){return ActionStatus{visible,enabled,false,enabled?"":"Wait for the archive."};}}},
            [&]{return view_item;}};
    });
    extensions.register_action("qupathxx.archived-results.latest",
        [&](const ActionContext& context){invoked_context=context;});
    extensions.restore_disabled({package});
    extensions.discover(directory);
    check(!activations && !extensions.collection_snapshot(view),"A disabled extension activated during discovery");
    check(extensions.set_enabled(package,true) && activations==1 && !lifetime.expired(),"Live extension activation was not owned");
    check(!actions.invoke(action),"A contextual command could run from a bare action ID");
    layout.reveal(view);
    check(layout.view_destinations(view)==std::vector<std::string_view>{target} &&
        !layout.can_place_view({"results",target,{}}) && layout.place_view({view,target,{}}) &&
        layout.selected(primary)==view && actions.invoke(std::string(package)+".open"),
        "The registered sidebar must admit the exact extension view and keep its reveal command");
    publish("source-a",{{"new","Same result"},{"old","Same result"}});
    extensions.set_editor_target("editor-a","image-1");
    const auto editor=extensions.action_context(editor_action_view);
    const auto editor_menu=actions.capture_actions(editor_title_actions,editor);
    const auto view_menu=actions.capture_actions(view_title_actions,extensions.action_context(view));
    check(editor_menu.size()==1 && view_menu.size()==1 && actions.present(editor_menu).size()==1 &&
        actions.present(view_menu).size()==1 && actions.actions_at(editor_title_actions).empty() &&
        !actions.invoke(latest) && actions.invoke(view_menu.front()) && invoked_context.view==view &&
        invoked_context.item=="image-1", "The contextual action did not retain the mounted view and stable item");
    extensions.set_editor_target("editor-b","image-2");
    view_item="image-2";
    const auto changed_editor=actions.present(editor_menu),changed_view=actions.present(view_menu);
    check(changed_editor.size()==1 && changed_view.size()==1 && !changed_editor.front().status.enabled &&
        !changed_view.front().status.enabled && !changed_editor.front().status.disabled_reason.empty() &&
        !actions.invoke(editor_menu.front()) && !actions.invoke(view_menu.front()),
        "An action retained enablement or rebound after its scoped target changed");
    const auto current=actions.capture_action(latest,extensions.action_context(editor_action_view));
    check(current && actions.invoke(*current) && invoked_context.item=="image-2",
        "A new contextual command did not capture the current editor");
    const auto capture=[&](std::string_view id) {
        const auto snapshot=extensions.collection_snapshot(view);
        check(snapshot && snapshot->id==view && snapshot->row_actions,"Live snapshot lost its view identity or row actions");
        return extensions.capture_row(view,{CollectionAction::ShowActions,std::string(id),false,false,snapshot->scope});
    };
    const auto picked=capture("old");
    check(picked && picked->title()=="Same result" && extensions.row_actions(*picked).size()==1,"Capture of exact row failed");
    layout.reveal("results");
    publish("source-a",{{"old","Renamed"},{"new","Same result"}});
    check(extensions.invoke_row(action,*picked) && invoked=="source-a/old", "Focus or reorder rebound the captured action");
    invoked.clear();
    enabled=false;
    const auto disabled=extensions.row_actions(*picked);
    check(disabled.size()==1 && !disabled.front().status.enabled && !disabled.front().status.disabled_reason.empty() &&
        !extensions.invoke_row(action,*picked),"Disabled row action invoked or lost its explanation");
    enabled=true;
    visible=false;
    check(extensions.row_actions(*picked).empty() && !extensions.invoke_row(action,*picked),"Hidden row action invoked");
    visible=true;
    extensions.set_blocked(true);
    check(!extensions.invoke_row(action,*picked),"A blocked host ran a row action");
    extensions.set_blocked(false);
    publish("source-b",{{"old","Same result"}});
    check(!extensions.invoke_row(action,*picked),"A repeated row ID rebound across source scopes");
    const auto new_scope=capture("old");
    publish("source-b",{{"new","Same result"}});
    check(new_scope && !extensions.invoke_row(action,*new_scope) && invoked.empty(),"A removed row remained callable");
    const auto new_row=capture("new");
    layout.reveal(view);
    const auto saved=layout.serialize();
    check(new_row && extensions.set_enabled(package,false),"Could not disable the active provider");
    check(lifetime.expired() && !actions.describe(action) && !extensions.collection_snapshot(view) &&
        !actions.describe(latest) && !actions.invoke(*current),
        "Disable retained active provider callbacks or data");
    check(!extensions.invoke_row(action,*new_row) && layout.serialize()==saved &&
        layout.selected(primary).empty() && !layout.can_place_view({view,package,{}}) && layout.restore(saved),
        "Disable accepted a stale action or changed the saved placement");
    check(extensions.set_enabled(package,true) && activations==2 && layout.selected(primary)==view &&
        !extensions.invoke_row(action,*new_row) && !actions.invoke(*current),
        "Re-enable accepted an earlier activation's context or lost the view");
    const auto rebound=capture("new");
    check(rebound && extensions.invoke_row(action,*rebound) && invoked=="source-b/new","A fresh activation could not use its own row");
    std::cout<<"Live extension model passed sidebar admission, scoped menus, exact targets, disabled restore and stale binding refusal\n";
}

inline void contextual_actions(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,
        GuiOptions options,std::string_view expected) {
    constexpr auto view="org.qupathxx.archived-results.runs";
    constexpr auto latest="org.qupathxx.archived-results.latest";
    const auto view_menu=view_header_id(ViewHeaderAction::Menu,view);
    const auto view_action=view_header_id(ViewHeaderAction::ContextCommand,latest);
    const auto source=std::filesystem::u8path(project->path());
    const auto saved=read(source);
    const auto generation=project->generation();
    for(const std::string route:{"view","toolbar","palette"}) {
        const auto path=directory/(route+"-action.csv");
        const auto layout=directory/(route+"-action.ini");
        write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n");
        options.layout_path=layout.u8string();
        options.measurement_table_path=path.u8string();
        workbench_action_checks::TraceScope trace;
        int frame=0;
        ImVec2 point;
        const auto row=[&](std::string_view surface,std::string_view id) -> const ui::LayoutItem* {
            for(const auto& item:trace.layout.items)
                if(item.surface==surface && item.command==id)return &item;
            return nullptr;
        };
        trace.workflow.before_frame=[&](int number) {
            frame=number;
            auto& io=ImGui::GetIO();
            if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
            const auto palette=[&](int start,const char* title) {
                if(frame==start || frame==start+1)
                    workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==start);
                if(frame==start+4)io.AddInputCharactersUTF8(title);
                if(frame==start+8 || frame==start+9)io.AddKeyEvent(ImGuiKey_Enter,frame==start+8);
            };
            const auto click=[&](int start,std::string_view surface,std::string_view id) {
                if(frame<start || frame>start+2)return;
                if(frame==start) {
                    const auto* control=row(surface,id);
                    check(control!=nullptr,"Missing contextual "+route+" control "+std::string(id));
                    point=control->rect.GetCenter();
                }
                io.AddMousePosEvent(point.x,point.y);
                if(frame>start)io.AddMouseButtonEvent(0,frame==start+1);
            };
            if(route!="toolbar")palette(4,"Open Archived Results");
            if(route=="view") {
                click(18,"panel/header",view_menu);
                click(26,"view menu",view_action);
            } else if(route=="toolbar") {
                click(18,"slide/header",toolbar_overflow_id);
                if(frame==24)io.AddInputCharactersUTF8("Open latest kept result");
                click(28,"quick pick",latest);
            } else palette(18,"Open latest kept result");
            if(frame==36) {
                const auto action=trace.workflow.actions.find("Export linked kept result");
                check(action!=trace.workflow.actions.end() && action->second.enabled,
                    "The "+route+" action did not open a native archived result");
                const auto& box=action->second.bounds;
                point={float(box.x+box.width/2),float(box.y+box.height/2)};
            }
            if(frame>=36 && frame<=38) {
                io.AddMousePosEvent(point.x,point.y);
                if(frame>36)io.AddMouseButtonEvent(0,frame==37);
            }
        };
        trace.commands.after_frame=[&](const auto&,const auto&) {
            if(frame==25 && route=="palette")check(row("quick pick",latest)!=nullptr,
                "The palette lost the active view when it opened");
            if(frame>38 && std::filesystem::is_regular_file(path))trace.commands.end_session=true;
        };
        const auto report=run_project_gui(project,120,{},options);
        check(trace.commands.end_session && read(path)==expected && project->generation()==generation &&
            read(source)==saved && report.canvas_visible && report.final_zoom==1.5 &&
            std::abs(report.final_center.x-440)<1e-8 && std::abs(report.final_center.y-330)<1e-8,
            "Contextual "+route+" did not export the exact latest kept result");
    }
    std::cout<<"Native extension view, editor and focused palette actions all exported the exact latest kept run\n";
}

inline void live_run(const std::filesystem::path& directory,GuiOptions options) {
    constexpr auto package="org.qupathxx.archived-results";
    constexpr auto view="org.qupathxx.archived-results.runs";
    constexpr auto reveal="org.qupathxx.archived-results.open";
    constexpr auto inspect="org.qupathxx.archived-results.runs.inspect";
    const auto extensions_path=std::filesystem::absolute(directory/"extensions");
    std::filesystem::create_directories(extensions_path);
    const auto manifest=read(std::filesystem::u8path(QPX_TEST_UI_LIVE_EXTENSION_SOURCE));
    check(!manifest.empty(),"Read the archived results extension manifest");
    write(extensions_path/(std::string(package)+".rvis.json"),manifest);
    live_provider_contract(extensions_path);
    ExtensionDirectory environment;
    environment.use(extensions_path);

    const auto project_path=directory/"archive.qpxproj";
    Project seed;
    auto document=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,120)));
    const auto annotation=document->add_rectangle({400,300,80,60},"Same annotation");
    const auto keep=[&](ColorVector white) {
        const AnalysisRequest request(*document,annotation,StainTransform({{1,0,0},{0,1,0}},white),
            AnalysisKind::OpticalDensityMeans);
        return document->keep_analysis(request,analyze(request));
    };
    const auto older=keep({255,255,255}),newer=keep({220,230,240});
    const auto image=seed.add_document(document,"Archive fixture");
    seed.set_view(image,{{440,330},1.5,{}});
    seed.save_new(project_path.u8string());
    const auto bytes=read(project_path);
    auto project=Project::open_without_journal_recovery(project_path.u8string());
    const auto native=project->document(image);
    const auto csv=[&](std::uint64_t id){return measurements_csv(MeasurementTableRequest(*native,MeasurementTableKind::Roi,{id}));};
    const auto expected=csv(older);
    check(expected!=csv(newer),"Archived test results need distinct CSVs");
    const auto generation=project->generation();
    const auto destination=directory/"older.csv";
    const auto layout=directory/"archive.ini";
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx panel-height=480\n");
    options.layout_path=layout.u8string();
    options.measurement_table_path=destination.u8string();
    options.inputs.clear();
    options.width=2240;options.height=1100;options.ui_scale=2;

    workbench_action_checks::TraceScope trace;
    const auto find=[&](std::string_view surface,std::string_view id) -> const ui::LayoutItem* {
        for(const auto& item:trace.layout.items)
            if(item.surface==surface && item.command==id)return &item;
        return nullptr;
    };
    const auto row=[&](std::uint64_t id,bool docked=false) {
        return find(docked?"sidebar/extension":"panel/extension",collection_control_id(view,std::to_string(id),view));
    };
    int frame=0;
    ImVec2 pointer,other_side;
    bool done=false;
    const auto palette=[&](int start,const char* title) {
        auto& io=ImGui::GetIO();
        if(frame==start || frame==start+1)
            workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==start);
        if(frame==start+4)io.AddInputCharactersUTF8(title);
        if(frame==start+8 || frame==start+9)io.AddKeyEvent(ImGuiKey_Enter,frame==start+8);
    };
    const auto move_with_palette=[&](int start,const char* title,const char* side) {
        palette(start,"Move View");
        auto& io=ImGui::GetIO();
        if(frame==start+12)io.AddInputCharactersUTF8(title);
        if(frame==start+16 || frame==start+17)io.AddKeyEvent(ImGuiKey_Enter,frame==start+16);
        if(frame==start+20)io.AddInputCharactersUTF8(side);
        if(frame==start+24 || frame==start+25)io.AddKeyEvent(ImGuiKey_Enter,frame==start+24);
    };
    const auto mounted=[&](const char* pane) {
        const auto* window=ImGui::FindWindowByName(pane);
        return window && window->DockNode && window->LastFrameActive==ImGui::GetFrameCount() && window->DockTabIsVisible;
    };
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        check(std::chrono::steady_clock::now()<deadline,"Archived extension timed out after frame "+std::to_string(frame));
        auto& io=ImGui::GetIO();
        if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        palette(4,"Open Archived Results");
        move_with_palette(39,"Archived Results","Dock on left");
        if(frame==107 || frame==108)io.AddKeyEvent(ImGuiKey_Enter,frame==107);
        if(frame==26 || frame==27 || frame==101 || frame==102)
            workbench_action_checks::physical(ImGuiMod_Shift|ImGuiKey_F10,frame==26 || frame==101);
        if(frame==34 || frame==35 || frame==88 || frame==89)io.AddKeyEvent(ImGuiKey_Escape,frame==34 || frame==88);
        if(frame==20 || frame==80 || frame==92) {
            const auto* target=frame==20?row(newer):row(frame==80?older:newer,true);
            check(target && target->rect.GetHeight()>0,"The archived result row was not mounted");
            pointer=target->rect.GetCenter();
        }
        if((frame>=20 && frame<=22) || (frame>=92 && frame<=94)) {
            io.AddMousePosEvent(pointer.x,pointer.y);
            if(frame!=20 && frame!=92)io.AddMouseButtonEvent(0,frame==21 || frame==93);
        }
        if(frame==70) {
            const auto id=view_header_id(ViewHeaderAction::View,view);
            const auto tab=std::find_if(trace.layout.items.begin(),trace.layout.items.end(),[&](const auto& item) {
                return item.surface=="sidebar/header" && item.command.find(id)!=std::string::npos;
            });
            const auto* side=ImGui::FindWindowByName(GuiWorkspace::workflow_pane);
            check(tab!=trace.layout.items.end() && side && side->DockNode,"The archive tab or secondary drop target is missing");
            pointer=tab->rect.GetCenter();
            other_side={side->InnerRect.Min.x+16,side->InnerRect.Min.y+4*ImGui::GetFrameHeight()};
        }
        if(frame>=70 && frame<=76) {
            const auto point=frame>=74?other_side:frame>=72?ImVec2{pointer.x+16,pointer.y}:pointer;
            io.AddMousePosEvent(point.x,point.y);
            if(frame==71 || frame==76)io.AddMouseButtonEvent(0,frame==71);
        }
        if(frame>=80 && frame<=82) {
            io.AddMousePosEvent(pointer.x,pointer.y);
            if(frame>80)io.AddMouseButtonEvent(1,frame==81);
        }
        if(frame==97 || frame==98)io.AddKeyEvent(ImGuiKey_End,frame==97);
        if(frame==114) {
            const auto action=trace.workflow.actions.find("Export linked kept result");
            check(action!=trace.workflow.actions.end() && action->second.enabled,"The row action did not open the native kept result");
            const auto& box=action->second.bounds;
            pointer={float(box.x+box.width/2),float(box.y+box.height/2)};
        }
        if(frame>=114 && frame<=116) {
            io.AddMousePosEvent(pointer.x,pointer.y);
            if(frame>114)io.AddMouseButtonEvent(0,frame==115);
        }
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==10)check(find("quick pick",reveal) && !find("quick pick",inspect),"Global palette showed a row-only action or omitted reveal");
        if(frame==19)check(row(older) && row(newer),"The live provider did not display both exact record IDs");
        if(frame==31)check(find("quick pick",inspect),"Shift+F10 did not open the contextual action");
        if(frame==67)check(mounted(GuiWorkspace::primary_views_pane) && row(older,true) && !row(older),
            "The Move View picker did not mount the archived result in the primary sidebar");
        if(frame==79)check(mounted(GuiWorkspace::secondary_views_pane) && row(older,true) && !row(older),
            "Dragging the archive tab did not move its data to the secondary sidebar");
        if(frame==87)check(find("quick pick",inspect),"Right click in the sidebar did not open the older result's action");
        if(frame==105)check(find("quick pick",inspect),"The moved archive lost its keyboard row menu");
        if(frame>116 && std::filesystem::is_regular_file(destination))done=trace.commands.end_session=true;
    };
    const auto report=run_project_gui(project,100000,{},options);
    check(done && read(destination)==expected && project->generation()==generation && read(project_path)==bytes &&
        report.active_image==image && std::abs(report.final_center.x-440)<1e-8 && std::abs(report.final_center.y-330)<1e-8 &&
        report.final_zoom==1.5,"The contextual action exported the wrong record or changed the project or viewer");
    auto portable=read(layout);
    const auto native_dock=portable.find("\n[");
    check(native_dock!=std::string::npos,"The shared sidebar replay must persist native and portable layout");
    portable.resize(native_dock+1);
    write(layout,portable);
    const auto names=std::exchange(ui::i18n::observe_surface_names,true);
    struct RestoreTraceNames {bool original;~RestoreTraceNames(){ui::i18n::observe_surface_names=original;}} restore_names{names};
    trace.commands.end_session=false;
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        if(frame==0){glfwSwapInterval(0);ImGui::GetIO().ConfigInputTrickleEventQueue=false;}
        move_with_palette(9,"Selection","Dock on right");
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==7)check(mounted(GuiWorkspace::secondary_views_pane) && row(older,true),
            "Reopening the portable layout lost the exact docked archive");
        if(frame==37)check(std::any_of(trace.layout.items.begin(),trace.layout.items.end(),[](const auto& item) {
            return item.surface=="sidebar/Selection";
        }) && !row(older,true),"The reused sidebar did not mount the native Selection body");
    };
    const auto reopened=run_project_gui(project,40,{},options);
    check(reopened.canvas_visible && reopened.active_image==image && reopened.final_zoom==1.5 &&
        std::abs(reopened.final_center.x-440)<1e-8 && std::abs(reopened.final_center.y-330)<1e-8 &&
        project->generation()==generation && read(project_path)==bytes,
        "Reopening or switching shared sidebar content changed the viewer or project");
    std::cout<<"Archived Results at 200% passed palette move, sidebar drag, keyboard row navigation, portable reopen, native Selection in the same dock, exact older-run CSV, project and camera\n";
    contextual_actions(directory,project,options,csv(newer));
}

inline void run(const std::filesystem::path& directory,const std::shared_ptr<Project>& project,GuiOptions options) {
    const auto root=std::filesystem::absolute(directory/"ui-extensions");
    const auto absent=std::filesystem::absolute(directory/"absent-extensions");
    std::filesystem::create_directories(root);
    const auto manifest=read(std::filesystem::u8path(QPX_TEST_UI_EXTENSION_SOURCE));
    check(!manifest.empty(),"Read the packaged Session Checklist");
    invalid_packages(directory/"invalid-extensions",manifest);
    const auto install=root/"session-checklist.rvis.json";
    write(install,manifest);
    const auto project_path=std::filesystem::u8path(project->path());
    write(project_path.parent_path()/"project-decoy.rvis.json",substitute(manifest,package_id,"demo.project-decoy"));
    ExtensionDirectory environment;
    environment.use(root);
    const auto layout=directory/"local-extension.ini";
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n");
    options.layout_path=layout.u8string();
    options.inputs.clear();
    const auto project_bytes=read(project_path);
    const auto generation=project->generation();
    workbench_action_checks::TraceScope trace;
    const auto find=[&](std::string_view surface,std::string_view command) -> const ui::LayoutItem* {
        for(const auto& item:trace.layout.items)
            if(item.surface==surface && item.command==command)return &item;
        return nullptr;
    };
    const auto sample_id=collection_control_id(view_id,"source",view_id);
    const auto has_view=[&] {return find("panel/extension",sample_id)!=nullptr;};
    const auto camera=[&](const GuiReport& report) {
        check(report.canvas_visible && report.tiles_settled && report.layout_error.empty() &&
            std::abs(report.final_center.x-440)<1e-8 && std::abs(report.final_center.y-330)<1e-8 &&
            report.final_zoom==1.5 && project->generation()==generation && read(project_path)==project_bytes,
            "UI extension operation changed project bytes or camera state");
    };
    const auto portable=[&] {
        const auto bytes=read(layout);
        const auto key=bytes.find("; qupathxx view-layout=");
        check(key!=std::string::npos,"Missing portable workbench preferences");
        return bytes.substr(key,bytes.find('\n',key)-key);
    };
    int frame=0;
    ImVec2 gear;
    ImRect row;
    trace.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==3 || frame==4)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==3);
        if(frame==7)io.AddInputCharactersUTF8("Open Session Checklist");
        if(frame==11 || frame==12)io.AddKeyEvent(ImGuiKey_Enter,frame==11);
    };
    trace.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==2) {
            const auto* project_window=ImGui::FindWindowByName("Project###Project and objects");
            check(project_window && project_window->DockNode,"The extension fixture needs a docked Project inspector");
            const auto size=ui::design::metrics.activity_row*ui::design::scale();
            gear={size*.5f,project_window->Pos.y+project_window->Size.y-size*.5f};
        }
        if(frame==9)check(find("quick pick",command_id) && !find("quick pick","demo.project-decoy.open"),
            "The palette should expose the installed extension from the configured directory");
        if(frame>=15) {
            const auto* rendered=find("panel/extension",sample_id);
            check(rendered && rendered->caption=="Confirm the source and revision" &&
                find("panel/extension",collection_control_id(view_id,"scope",view_id)) &&
                find("panel/extension",collection_control_id(view_id,"result",view_id)), "The command did not mount the actual extension provider");
            row=rendered->rect;
        }
    };
    const auto capture=directory/"session-checklist.ppm";
    const auto active=run_project_gui(project,20,capture.u8string(),options);
    camera(active);
    const auto saved_layout=portable();
    std::ifstream image(capture,std::ios::binary);
    std::string format;int width,height,range;
    image>>format>>width>>height>>range;image.get();
    const std::vector<unsigned char> rgb{std::istreambuf_iterator<char>(image),{}};
    check(format=="P6" && range==255 && rgb.size()==std::size_t(width)*height*3,"Extension framebuffer capture");
    const auto pixel=[&](int x,int y) {return rgb.data()+3*(y*width+x);};
    check(row.Max.x<=width && row.Max.y<=height && row.Min.x>=0 && row.Min.y>=0,"The extension row must lie inside the frame");
    std::size_t ink=0;
    for(int y=int(row.Min.y)+4;y<int(row.Max.y)-4;++y)for(int x=int(row.Min.x)+4;x<int(row.Max.x)-4;++x) {
        const auto* p=pixel(x,y);
        if(p[0]>145 && p[1]>145 && p[2]>145)++ink;
    }
    const auto* slide=pixel(int(active.canvas_content_bounds.x+70),int(active.canvas_content_bounds.y+90));
    check(ink>45 && slide[0]==30 && slide[1]==120 && slide[2]==210,
        "Extension text must paint without changing the slide RGB");

    const auto toggle=[&](bool enabling) {
        const std::string package_row="package/"+std::string(package_id);
        ImVec2 pointer;
        trace.workflow.before_frame=[&](int number) {
            frame=number;
            auto& io=ImGui::GetIO();
            if(frame==0){glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
            if(frame==5)pointer=gear;
            if(frame==11 || frame==19 || frame==27) {
                const std::string_view target=frame==11?"ManageUiExtensions":frame==19?std::string_view(package_row):":toggle/";
                const auto item=std::find_if(trace.layout.items.begin(),trace.layout.items.end(),
                    [&](const auto& entry) {
                        return frame==27?entry.command.compare(0,target.size(),target)==0:entry.command==target;
                    });
                check(item!=trace.layout.items.end(),"The extension settings control is missing: "+std::string(target));
                if(frame==27)check(item->caption==(enabling?"Enable UI Extension":"Disable UI Extension"),
                    "The package detail showed the wrong enablement operation");
                pointer=item->rect.GetCenter();
            }
            for(const int start:{5,11,19,27})if(frame>=start && frame<=start+2) {
                io.AddMousePosEvent(pointer.x,pointer.y);
                if(frame>start)io.AddMouseButtonEvent(0,frame==start+1);
            }
            if(frame==34 || frame==35)io.AddKeyEvent(ImGuiKey_Escape,frame==34);
            if(!enabling) {
                if(frame==43 || frame==44)workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiMod_Shift|ImGuiKey_P,frame==43);
                if(frame==47)io.AddInputCharactersUTF8("Open Session Checklist");
                if(frame==53 || frame==54)io.AddKeyEvent(ImGuiKey_Escape,frame==53);
            }
        };
        trace.commands.after_frame=[&](const auto& context,const auto&) {
            if(frame==3)check(has_view()!=enabling,"The extension enablement did not survive reopen");
            if(frame==39)check(has_view()==enabling,"The UI Extensions manager did not toggle the extension live");
            if(frame==51 && !enabling)check(context.dialog_open && !find("quick pick",command_id),
                "A disabled extension command remained in the palette");
        };
        camera(run_project_gui(project,58,{},options));
        check(portable()==saved_layout,"Extension availability changed portable placement or selection");
    };
    toggle(false);
    const auto disabled=std::string("; qupathxx ui-extension-disabled=")+package_id+"\n";
    check(read(layout).find(disabled)!=std::string::npos,"Disabling did not write the workspace preference");
    environment.use(absent);
    trace.workflow.before_frame=[](int number){if(number==0)glfwSwapInterval(0);};
    trace.commands.after_frame=[&](const auto&,const auto&) {
        check(!has_view(),"A missing native extension left a mounted provider");
    };
    camera(run_project_gui(project,8,{},options));
    check(portable()==saved_layout && read(layout).find(disabled)!=std::string::npos,
        "Missing extension restore pruned the dormant placement or disabled ID");
    environment.use(root);
    toggle(true);
    check(read(layout).find(disabled)==std::string::npos,"Re-enabling did not clear the workspace preference");
    std::cout<<"Local UI extension palette, rendered data, live settings, missing package restore, schema rejection, exact RGB and project bytes passed\n";
    live_run(directory/"live-extension",options);
}
}
