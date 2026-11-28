#pragma once
#include "gui_actions.hpp"
#include "gui_dialogs.hpp"
#include "gui_desktop_context.hpp"
#include "gui_help.hpp"
#include "qupathxx/core.hpp"
#include <rmlui_visual/workbench.hpp>
#include <array>
#include <functional>
#include <map>

namespace qpx::ui {
enum class HeaderCommand {OpenProject,AddImages,SaveProject,SaveProjectAs,Close,Undo,Redo,
    CopyObjects,PasteObjects,FitImage,ShowObjects,ProjectPanel,ImagePanel,AnnotationsPanel,
    WorkflowPanel,ResetLayout,ReloadUi,IncreaseUiSize,DecreaseUiSize,AutomaticUiSize,
    ThemeDark,ThemeLight,ThemeSystem,ChooseLanguage,QuickReference,Documentation,About,
    PrimarySideBar,SecondarySideBar,CommandPalette,TogglePanel,ShowResults,ShowJobs,MaximizePanel,
    FocusNextRegion,FocusPreviousRegion,MoveView,ResetViewLocation,QuickOpen,CloseSlideTab,ReopenSlideTab,
    OpenSettings,KeyboardShortcuts,OpenSeveralSlides,ManageUiExtensions};
inline constexpr std::array header_commands={CommandId::Header_OpenProject,CommandId::Header_AddImages,CommandId::Header_SaveProject,CommandId::Header_SaveProjectAs,CommandId::Header_Close,CommandId::Header_Undo,CommandId::Header_Redo,CommandId::Header_CopyObjects,CommandId::Header_PasteObjects,CommandId::Header_FitImage,CommandId::Header_ShowObjects,CommandId::Header_ProjectPanel,CommandId::Header_ImagePanel,CommandId::Header_AnnotationsPanel,CommandId::Header_WorkflowPanel,CommandId::Header_ResetLayout,CommandId::Header_ReloadUi,CommandId::Header_IncreaseUiSize,CommandId::Header_DecreaseUiSize,CommandId::Header_AutomaticUiSize,CommandId::Header_ThemeDark,CommandId::Header_ThemeLight,CommandId::Header_ThemeSystem,CommandId::Header_ChooseLanguage,CommandId::Header_QuickReference,CommandId::Header_Documentation,CommandId::Header_About,CommandId::Header_PrimarySideBar,CommandId::Header_SecondarySideBar,CommandId::Header_CommandPalette,CommandId::Header_TogglePanel,CommandId::Header_ShowResults,CommandId::Header_ShowJobs,CommandId::Header_MaximizePanel,CommandId::Header_FocusNextRegion,CommandId::Header_FocusPreviousRegion,CommandId::Header_MoveView,CommandId::Header_ResetViewLocation,CommandId::Header_QuickOpen,CommandId::Header_CloseSlideTab,CommandId::Header_ReopenSlideTab,CommandId::Header_OpenSettings,CommandId::Header_KeyboardShortcuts,
    CommandId::Header_OpenSeveralSlides,CommandId::Header_ManageUiExtensions};
static_assert(header_commands.size()==static_cast<std::size_t>(HeaderCommand::ManageUiExtensions)+1);
inline constexpr CommandId command_id(HeaderCommand id) {return header_commands.at(static_cast<std::size_t>(id));}
inline constexpr bool is_panel_action(HeaderCommand id) {
    return id>=HeaderCommand::TogglePanel && id<=HeaderCommand::MaximizePanel;
}
struct HeaderSnapshot {
    bool editing_blocked=false,image=false,project=false,project_dirty=false,save_busy=false;
    bool can_undo=false,can_redo=false,can_copy=false,can_paste=false,objects_visible=true;
    bool overlay_gesture=false,workspace=false,reload_ui=false,desktop=false;
    bool primary_sidebar=false,secondary_sidebar=false;
    bool primary_sidebar_visible=false,secondary_sidebar_visible=false;
    bool slide_navigation=false,slide_tab=false,closed_slide_tab=false;
    double ui_size=1;
    design::Theme theme=design::Theme::System;
};
inline rmlui_visual::ActionStatus header_status(HeaderCommand id,const HeaderSnapshot& s) {
    const auto unavailable=[](const char* reason) {return rmlui_visual::ActionStatus{true,false,false,reason};};
    if(!s.slide_navigation && ((id>=HeaderCommand::QuickOpen && id<=HeaderCommand::ReopenSlideTab) ||
            id==HeaderCommand::OpenSeveralSlides))return {false,false,false,{}};
    if(id==HeaderCommand::ManageUiExtensions && !s.workspace)return {false,false,false,{}};
    if(s.editing_blocked)return unavailable("Finish the current dialog first.");
    switch(id) {
    case HeaderCommand::SaveProject:
    case HeaderCommand::SaveProjectAs:
        if(!s.project)return unavailable("Open a project first.");
        if(s.save_busy)return unavailable("Wait for the current work to finish.");
        if(id==HeaderCommand::SaveProject && !s.project_dirty)return unavailable("There are no project changes to save.");
        break;
    case HeaderCommand::Undo:
        if(!s.image)return unavailable("Open an image first.");
        if(!s.can_undo)return unavailable("There are no edits to undo.");
        break;
    case HeaderCommand::Redo:
        if(!s.image)return unavailable("Open an image first.");
        if(!s.can_redo)return unavailable("There are no edits to redo.");
        break;
    case HeaderCommand::CopyObjects:
        if(!s.can_copy)return unavailable(s.can_paste?"Select one or more objects first.":
            s.image?"File interchange is unavailable in this build.":"Open an image first.");
        break;
    case HeaderCommand::PasteObjects:
        if(!s.can_paste)return unavailable(s.image?"File interchange is unavailable in this build.":"Open an image first.");
        break;
    case HeaderCommand::FitImage:
        if(!s.image)return unavailable("Open an image first.");
        break;
    case HeaderCommand::ShowObjects:
        if(!s.image)return unavailable("Open an image first.");
        if(s.overlay_gesture)return unavailable("Finish the current gesture first.");
        return {true,true,s.objects_visible,{}};
    case HeaderCommand::ProjectPanel:
    case HeaderCommand::ImagePanel:
    case HeaderCommand::AnnotationsPanel:
    case HeaderCommand::WorkflowPanel:
    case HeaderCommand::FocusNextRegion:
    case HeaderCommand::FocusPreviousRegion:
    case HeaderCommand::MoveView:
    case HeaderCommand::ResetViewLocation:
    case HeaderCommand::ResetLayout:
        if(!s.workspace)return unavailable("Workspace layout is unavailable in this view.");
        break;
    case HeaderCommand::PrimarySideBar:
        if(!s.workspace || !s.primary_sidebar)return unavailable("No views in this sidebar.");
        return {true,true,s.primary_sidebar_visible,{}};
    case HeaderCommand::SecondarySideBar:
        if(!s.workspace || !s.secondary_sidebar)return unavailable("No views in this sidebar.");
        return {true,true,s.secondary_sidebar_visible,{}};
    case HeaderCommand::ReloadUi:
        if(!s.reload_ui)return unavailable("UI resource reload is unavailable in this view.");
        break;
    case HeaderCommand::QuickOpen:
    case HeaderCommand::OpenSeveralSlides:
    case HeaderCommand::CloseSlideTab:
    case HeaderCommand::ReopenSlideTab:
        if(!s.project)return unavailable("Open a project first.");
        if(s.overlay_gesture)return unavailable("Finish the current gesture first.");
        if(id==HeaderCommand::CloseSlideTab && !s.slide_tab)return unavailable("Open an image first.");
        if(id==HeaderCommand::ReopenSlideTab && !s.closed_slide_tab)return unavailable("No closed slide tabs.");
        break;
    case HeaderCommand::IncreaseUiSize:
        if(s.ui_size>=3)return unavailable("The interface is at its largest size.");
        break;
    case HeaderCommand::DecreaseUiSize:
        if(s.ui_size<=.5)return unavailable("The interface is at its smallest size.");
        break;
    case HeaderCommand::ThemeDark:return {true,true,s.theme==design::Theme::Dark,{}};
    case HeaderCommand::ThemeLight:return {true,true,s.theme==design::Theme::Light,{}};
    case HeaderCommand::ThemeSystem:return {true,true,s.theme==design::Theme::System,{}};
    default:break;
    }
    return {};
}

struct HeaderPlacement {HeaderCommand id;const char* surface;const char* category;int group=0;bool palette=true;};
inline constexpr std::array header_placements={
    HeaderPlacement{HeaderCommand::OpenProject,"file","File"},
    HeaderPlacement{HeaderCommand::QuickOpen,"file","File"},
    HeaderPlacement{HeaderCommand::OpenSeveralSlides,"file","File"},
    HeaderPlacement{HeaderCommand::AddImages,"file","File"},
    HeaderPlacement{HeaderCommand::SaveProject,"file","File"},
    HeaderPlacement{HeaderCommand::SaveProjectAs,"file","File"},
    HeaderPlacement{HeaderCommand::Close,"file","File",1,false},
    HeaderPlacement{HeaderCommand::CloseSlideTab,"view","View",2},
    HeaderPlacement{HeaderCommand::ReopenSlideTab,"view","View",2},
    HeaderPlacement{HeaderCommand::Undo,"edit","Edit"},
    HeaderPlacement{HeaderCommand::Redo,"edit","Edit"},
    HeaderPlacement{HeaderCommand::CopyObjects,"edit","Edit",1},
    HeaderPlacement{HeaderCommand::PasteObjects,"edit","Edit",1},
    HeaderPlacement{HeaderCommand::CommandPalette,"view","View",0,false},
    HeaderPlacement{HeaderCommand::FitImage,"view","View",1},
    HeaderPlacement{HeaderCommand::ShowObjects,"view","View",1},
    HeaderPlacement{HeaderCommand::ProjectPanel,"view.panels","View"},
    HeaderPlacement{HeaderCommand::ImagePanel,"view.panels","View"},
    HeaderPlacement{HeaderCommand::AnnotationsPanel,"view.panels","View"},
    HeaderPlacement{HeaderCommand::WorkflowPanel,"view.panels","View"},
    HeaderPlacement{HeaderCommand::PrimarySideBar,"view.layout","View"},
    HeaderPlacement{HeaderCommand::SecondarySideBar,"view.layout","View"},
    HeaderPlacement{HeaderCommand::FocusNextRegion,"view.layout","View",1},
    HeaderPlacement{HeaderCommand::FocusPreviousRegion,"view.layout","View",1},
    HeaderPlacement{HeaderCommand::MoveView,"view.layout","View",2},
    HeaderPlacement{HeaderCommand::ResetViewLocation,"view.layout","View",2},
    HeaderPlacement{HeaderCommand::ResetLayout,"view.layout","View",2},
    HeaderPlacement{HeaderCommand::OpenSettings,"settings","Settings"},
    HeaderPlacement{HeaderCommand::KeyboardShortcuts,"settings","Settings"},
    HeaderPlacement{HeaderCommand::ManageUiExtensions,"settings","Settings"},
    HeaderPlacement{HeaderCommand::ChooseLanguage,"settings.general","Workspace settings"},
    HeaderPlacement{HeaderCommand::ThemeDark,"settings.appearance","Appearance"},
    HeaderPlacement{HeaderCommand::ThemeLight,"settings.appearance","Appearance"},
    HeaderPlacement{HeaderCommand::ThemeSystem,"settings.appearance","Appearance"},
    HeaderPlacement{HeaderCommand::IncreaseUiSize,"settings.appearance","Appearance",1},
    HeaderPlacement{HeaderCommand::DecreaseUiSize,"settings.appearance","Appearance",1},
    HeaderPlacement{HeaderCommand::AutomaticUiSize,"settings.appearance","Appearance",1},
    HeaderPlacement{HeaderCommand::ReloadUi,"settings.advanced","View"},
    HeaderPlacement{HeaderCommand::QuickReference,"help","Help"},
    HeaderPlacement{HeaderCommand::Documentation,"help","Help"},
    HeaderPlacement{HeaderCommand::About,"help","Help",1}
};
static_assert([]{
    std::array<int,header_commands.size()> count{};
    for(const auto& row:header_placements)++count[static_cast<std::size_t>(row.id)];
    for(std::size_t i=0;i<count.size();++i)
        if(count[i]!=(is_panel_action(static_cast<HeaderCommand>(i))?0:1))return false;
    return true;
}());
using HeaderDispatch=std::function<void(HeaderCommand)>;
inline void bind_header_actions(rmlui_visual::ActionRegistry& actions,const HeaderDispatch& dispatch,
        const std::function<rmlui_visual::ActionStatus(HeaderCommand)>& status) {
    for(std::size_t i=0;i<header_placements.size();++i) {
        const auto& row=header_placements[i];
        const auto id=command_id(row.id);
        const int order=row.id==HeaderCommand::PrimarySideBar?0:row.id==HeaderCommand::SecondarySideBar?1:static_cast<int>(i);
        std::vector<rmlui_visual::ActionPlacement> placements={{row.surface,row.group,order}};
        if(row.palette)placements.push_back({"palette",0,static_cast<int>(i)});
        add_command_action(actions,id,row.category,command(id).caption,std::move(placements),
            [dispatch,id=row.id]{dispatch(id);},[status,id=row.id]{return status(id);});
    }
}

struct HeaderTrace {
    std::array<Rect,5> menus{};
    bool compact=false;
    std::map<HeaderCommand,Rect> commands;
    std::map<std::string,Rect> groups;
    std::map<std::string,ImGuiID> group_ids;
    std::map<HeaderCommand,std::pair<std::string,std::string>> shown;
};
inline void draw_header_settings(const HeaderSnapshot&,const rmlui_visual::ActionRegistry&,HeaderTrace* trace=nullptr);
namespace header_detail {
inline Rect bounds() {const auto p=ImGui::GetItemRectMin(),s=ImGui::GetItemRectSize();return {p.x,p.y,s.x,s.y};}
inline bool menu(const char* label,bool enabled,HeaderTrace* trace) {
    const bool opened=BeginMenu(label,enabled);
    if(trace) {trace->groups[label]=bounds();trace->group_ids[label]=ImGui::GetItemID();}
    return opened;
}
inline void items(std::string_view surface,const rmlui_visual::ActionRegistry& actions,HeaderTrace* trace,bool desktop=false) {
    std::optional<int> group;
    for(const auto& row:actions.actions_at(surface)) {
        if(group && *group!=row.group)ui::Separator();
        group=row.group;
        const bool exit=desktop && row.definition.id==action_id(CommandId::Header_Close);
        const bool pressed=action_menu_item(row,exit?command_label(CommandId::DesktopExit):nullptr);
        if(trace)for(std::size_t i=0;i<header_commands.size();++i)if(row.definition.id==action_id(header_commands[i])) {
            const auto id=static_cast<HeaderCommand>(i);
            trace->commands[id]=bounds();
            trace->shown[id]={i18n::text(exit?command(CommandId::DesktopExit).caption:row.definition.title.c_str()),row.definition.shortcut};
            break;
        }
        if(pressed)actions.invoke(row.definition.id);
    }
}
inline float menu_width(const char* caption) {
    return ImGui::CalcTextSize(i18n::text(caption)).x+2*ImGui::GetStyle().ItemSpacing.x;
}
inline void edit(const HeaderSnapshot& s,const rmlui_visual::ActionRegistry& actions,HeaderTrace* trace) {
    items("edit",actions,trace);
    // The non-docked API viewer has no activity-rail gear. Keep its existing
    // preferences reachable through the same settings owner.
    if(!s.workspace) {
        ui::Separator();
        if(menu("Workspace settings",true,trace)) {draw_header_settings(s,actions,trace);ImGui::EndMenu();}
    }
}
inline void view(const HeaderSnapshot& s,const rmlui_visual::ActionRegistry& actions,HeaderTrace* trace) {
    items("view",actions,trace);
    ui::Separator();
    if(menu("Panels",s.workspace,trace)) {
        items("view.panels",actions,trace);
        ImGui::EndMenu();
    }
    if(menu("Layout",s.workspace,trace)) {
        items("view.layout",actions,trace);
        ImGui::EndMenu();
    }
}
}
inline void draw_header(const HeaderSnapshot& snapshot,const rmlui_visual::ActionRegistry& actions,
    const std::function<void()>& draw_analyze,HeaderTrace* trace=nullptr,rmlui_visual::Workbench* workbench=nullptr) {
    ui::i18n::SurfaceTrace translation_surface("header menus");
    if(trace)*trace={};
    if(!ImGui::BeginMenuBar())return;
    constexpr std::array captions={"File","Edit","View","Analyze","Help"};
    const float available=ImGui::GetContentRegionAvail().x;
    const bool command_center=workbench && snapshot.slide_navigation;
    const float center_reserve=command_center?rmlui_visual::command_center_min_width*design::scale()+ImGui::GetStyle().ItemSpacing.x:0.f;
    float needed=0;
    for(const auto* caption:captions)needed+=header_detail::menu_width(caption);
    const bool compact=needed+center_reserve>available;if(trace)trace->compact=compact;
    ImGui::BeginDisabled(snapshot.editing_blocked);
    const bool left_open=!compact || header_detail::menu("Menu",true,trace);
    if(compact && trace)trace->menus[0]=header_detail::bounds();
    if(left_open)for(std::size_t i=0;i<captions.size();++i) {
        const bool opened=header_detail::menu(captions[i],true,trace);if(trace && !compact)trace->menus[i]=header_detail::bounds();
        if(!opened)continue;
        if(i==0) {
            header_detail::items("file",actions,trace,snapshot.desktop);
            if(!actions.actions_at("file.exchange").empty() && header_detail::menu("Import / export",true,trace)) {
                header_detail::items("file.exchange",actions,trace);
                ImGui::EndMenu();
            }
        }
        else if(i==1)header_detail::edit(snapshot,actions,trace);
        else if(i==2)header_detail::view(snapshot,actions,trace);
        else if(i==3)draw_analyze();
        else header_detail::items("help",actions,trace);
        ImGui::EndMenu();
    }
    if(compact && left_open)ImGui::EndMenu();
    ImGui::EndDisabled();
    if(command_center) {
        using rmlui_visual::CommandCenterAction;
        const auto band=ImGui::GetCurrentWindow()->MenuBarRect();
        const float left=ImGui::GetCursorScreenPos().x;
        const float pad=std::min(12.f*design::scale(),std::max(0.f,band.Max.x-left-center_reserve));
        const float slot_x=left+pad;
        const auto search=actions.status(action_id(CommandId::Header_QuickOpen));
        const auto palette=actions.status(action_id(CommandId::Header_CommandPalette));
        const rmlui_visual::CommandCenterLabels labels{i18n::text("Find project images"),i18n::text("Search"),
            i18n::text("Command Palette"),i18n::text("Commands")};
        workbench->place_command_center({slot_x,band.Min.y,std::max(0.f,band.Max.x-slot_x-ImGui::GetStyle().ItemSpacing.x),band.GetHeight()},
            labels,search.enabled,palette.enabled && !snapshot.overlay_gesture);
        if(layout_trace) {
            LayoutSurface surface(rmlui_visual::command_center_mount);
            for(const auto [action,caption]:{std::pair{CommandCenterAction::QuickOpen,labels.quick_open},
                    std::pair{CommandCenterAction::CommandPalette,labels.command_palette}}) {
                const auto id=rmlui_visual::command_center_control(action);
                const auto box=workbench->bounds(id);
                if(box.width<=0 || box.height<=0)continue;
                const ImRect rect{{box.x,box.y},{box.x+box.width,box.y+box.height}};
                const auto before=layout_trace->items.size();
                trace_layout(LayoutKind::TextButton,caption.data(),Icon::Info,&rect);
                if(layout_trace->items.size()>before)layout_trace->items.back().command=id;
            }
        }
    }
    ImGui::EndMenuBar();
}
inline void draw_header_settings(const HeaderSnapshot& snapshot,const rmlui_visual::ActionRegistry& actions,HeaderTrace* trace) {
    ui::i18n::SurfaceTrace translation_surface("header menus");
    header_detail::items("settings",actions,trace);
    ui::Separator();
    if(header_detail::menu("General",true,trace)) {
        header_detail::items("settings.general",actions,trace);
        ui::Separator();ui::DataText(i18n::languages[i18n::state.effective].native_name);ImGui::EndMenu();
    }
    if(header_detail::menu("Appearance",true,trace)) {
        header_detail::items("settings.appearance",actions,trace);
        ImGui::EndMenu();
    }
    if(snapshot.reload_ui && header_detail::menu("Advanced",true,trace)) {
        header_detail::items("settings.advanced",actions,trace);ImGui::EndMenu();
    }
}
}

namespace qpx::detail {
class GuiHelpWindow {
    HelpPage page_=HelpPage::QuickReference;
    bool requested_=false;
    std::string link_error_;
public:
    void request(HelpPage page) {page_=page;requested_=true;link_error_.clear();}
    HelpPage page() const {return page_;}
    bool is_open() const {return ui::IsDialogOpen(ui::DialogKind::Help);}
    void draw(const BuildEnvironment& environment) {
        if(requested_) {ui::OpenDialog(ui::DialogKind::Help);requested_=false;}
        ui::DialogState state(true,false);
        constexpr std::array captions={"Quick reference","Documentation","About qupathxx"};
        ui::RenderDialog(ui::DialogKind::Help,state,ui::i18n::text(captions.at(static_cast<std::size_t>(page_))),{&link_error_},
            [&](ui::DialogControls&) {render_help_page(page_,environment,link_error_);},
            [](ui::DialogAction) {return ui::DialogOutcome::Success;});
    }
};
}
