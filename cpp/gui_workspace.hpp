#pragma once
#include "atomic_export.hpp"
#include "qupathxx/core.hpp"
#include "qupathxx/project.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <rmlui_visual/views.hpp>
#include <rmlui_visual/view_stack.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include "gui_i18n.hpp"
#include "gui_design_system.hpp"
#include "gui_bottom_panel.hpp"
#include "gui_extension_ui.hpp"
#include "gui_layout.hpp"
#include "gui_panel_dock.hpp"
#include "gui_shell.hpp"
#include "gui_workflow.hpp"
#include "gui_project_preferences.hpp"
#include "gui_preferences.hpp"
#include "gui_desktop_context.hpp"
#include "gui_slide_session.hpp"
#include <rmlui_visual/widget_manager.hpp>
#include <rmlui_visual/workbench_layout.hpp>

namespace qpx {
// All ImGui state belongs to the caller's context. Layout bytes never enter a
// Project; an empty preference path gives an in-memory workspace.
class GuiWorkspace {
public:
    enum class Placement {Left,Right,StackRight,Floating,Default};
    enum class LayoutPreset { Default, AnalysisFocus, FullWidthTables };

    static constexpr const char* layout_preset_key(LayoutPreset preset) {
        switch (preset) {
        case LayoutPreset::AnalysisFocus: return "analysis-focus";
        case LayoutPreset::FullWidthTables: return "full-width-tables";
        default: return "default";
        }
    }
    static constexpr const char* layout_preset_title(LayoutPreset preset) {
        switch (preset) {
        case LayoutPreset::AnalysisFocus: return "Analysis Focus";
        case LayoutPreset::FullWidthTables: return "Full-Width Tables";
        default: return "Default";
        }
    }
    static std::optional<LayoutPreset> parse_layout_preset(std::string_view key) {
        for (auto preset : {LayoutPreset::Default, LayoutPreset::AnalysisFocus, LayoutPreset::FullWidthTables})
            if (key == layout_preset_key(preset)) return preset;
        return std::nullopt;
    }

    // Keep the old native window ID so existing primary sidebar splits load.
    static constexpr auto primary_views_pane="Primary Side Bar###Workbench Results Sidebar";
    static constexpr auto secondary_views_pane="Secondary Side Bar###Workbench Secondary Views";
    ui::GuiPreferences preferences;

private:
    using Area=rmlui_visual::ViewArea;
    static constexpr std::size_t limit=1024*1024;
    static constexpr int legacy_panes=4,native_panes=6;
    // The serialized destinations predate shared sidebar mounting.
    static constexpr auto primary_views="workbench.results.primary";
    static constexpr auto secondary_views="workbench.results.secondary";
    static bool shared_pane(int index) {return index>=legacy_panes;}
    static const char* pane_name(int index) {
        if(!shared_pane(index))return panes[index];
        return index==legacy_panes?primary_views_pane:secondary_views_pane;
    }
    static const char* mount_key(int index) {
        if(!shared_pane(index))return keys[index];
        return index==legacy_panes?primary_views:secondary_views;
    }
    std::string_view view_key(int index) const {
        if(!shared_pane(index))
            return index==0 && project_stacked()?views_.preferred_view(keys[0]):keys[index];
        const auto area=index==legacy_panes?Area::PrimarySideBar:Area::SecondarySideBar;
        const auto selected=views_.selected_container(area);
        if(sidebar_pane(selected)==index)return views_.preferred_view(selected);
        for(const auto container:views_.containers(area))
            if(sidebar_pane(container)==index)
                if(const auto view=views_.preferred_view(container);!view.empty())return view;
        return {};
    }
    bool enabled_,reset_,loaded_=false,writable_=true,protected_=false,settings_requested_=false,blocked_=false,upgrade_=true;
    std::string path_,error_;
    ImGuiID dock_=0;
    rmlui_visual::ViewLayout views_{{
        {keys[0],Area::PrimarySideBar,true,"Project",{},true}, {keys[1],Area::PrimarySideBar,true,"Image"},
        {keys[2],Area::PrimarySideBar,true,"Annotations",{keys[0]}}, {keys[3],Area::SecondarySideBar,true,"Workflow"},
        {ui::BottomPanel::results,Area::Panel,true,"Results",{ui::BottomPanel::activity_container,primary_views,secondary_views}},
        {ui::BottomPanel::jobs,Area::Panel,true,"Jobs"},
        {ui::BottomPanel::selection,Area::Panel,true,"Selection",{ui::BottomPanel::activity_container,primary_views,secondary_views}},
    },{
        {ui::BottomPanel::container,Area::Panel,{ui::BottomPanel::results,ui::BottomPanel::jobs,ui::BottomPanel::selection},"Analysis",{true}},
        {primary_views,Area::PrimarySideBar,{},"Primary Side Bar",{true,false,true}},
        {secondary_views,Area::SecondarySideBar,{},"Secondary Side Bar",{true,false,true}},
    }};
    rmlui_visual::SideBarPosition last_sidebar_position_=views_.sidebar_position();
    rmlui_visual::PanelPosition last_panel_position_=views_.panel_position();
    rmlui_visual::ActivityBarPosition last_activity_position_=views_.activity_bar_position();
    rmlui_visual::ActivityBarPosition last_visible_activity_position_ = rmlui_visual::ActivityBarPosition::Side;
    rmlui_visual::PanelAlignment last_panel_alignment_=views_.panel_alignment();
    LayoutPreset layout_preset_ = LayoutPreset::Default;
    LayoutPreset observed_layout_preference_ = LayoutPreset::Default;
    rmlui_visual::ViewStack project_stack_{views_,keys[0]};
    std::set<std::string> presented_stacks_;
    std::array<ImGuiID,legacy_panes> stack_windows_{};
    bool stack_presented_=false,stack_body_=false,rejoin_annotations_=false;
    std::size_t editor_group_count_=1;
    bool editor_has_document_=false;
    bool project_stacked() const {return views_.stacked(keys[0]) && views_.container(keys[2])==keys[0];}
    bool stack_member(int index) const {return project_stacked() && (index==0 || index==2);}
    void toggle_project_stack() {
        if(project_stacked()) {
            const auto preferred=views_.preferred_view(keys[0]);
            views_.move_view(keys[2],keys[2],0);
            views_.set_stacked(keys[0],false);
            rejoin_annotations_=true;
            if(!preferred.empty())select_view(preferred,preferred==keys[2]?2:0);
        } else if(sidebar_area(views_.area(keys[0])) && views_.move_view(keys[2],keys[0],1)) {
            views_.set_stacked(keys[0],true);
            views_.reveal(keys[2]);
            select_view(keys[0],0);
            moved_view_focus_=keys[0];
        }
    }
    rmlui_visual::ActivityBar activity_{views_,{{keys[0],""},{keys[1],""},{keys[2],""},{keys[3],""}}};
    struct ActivityBadge {
        std::string text;
        bool alert=false;
    };
    std::map<std::string,ActivityBadge,std::less<>> activity_badges_;
    mutable bool activity_badges_dirty_=false;
    std::vector<rmlui_visual::ActivityItem> present_activity_items() const {
        auto items=activity_.present(extensions_.activity_destinations());
        for(auto& item:items) {
            if(const int pane=pane_index_by_key(item.id);pane>=0 && !shared_pane(pane))
                item.title=ui::shell_labels()[pane];
            if(const auto it=activity_badges_.find(item.id);it!=activity_badges_.end()) {
                item.badge=it->second.text;
                item.badge_alert=it->second.alert;
            }
        }
        return items;
    }
    rmlui_visual::ActionRegistry actions_;
    rmlui_visual::ContextKeyService context_keys_;
    rmlui_visual::Extensions extensions_{views_,actions_,[this](std::string_view view){focus_moved_view(view);}};
    rmlui_visual::WorkbenchController controller_{views_,actions_,context_keys_,&extensions_};
    ui::BottomPanel panel_;
    ui::EditorPanelDock panel_dock_;
    struct SidebarMount {
        std::vector<rmlui_visual::ViewHeaderItem> tabs;
        int owner=-1;
        bool submitted=false;
    };
    std::array<SidebarMount,native_panes> sidebar_mounts_;
    ui::GuiQuickPick sidebar_menu_{"##Sidebar views"};
    int sidebar_menu_mount_=-1;
    std::vector<rmlui_visual::ActionTarget> sidebar_title_actions_;
    std::string moved_view_focus_;
    ui::RmlShell* shell_=nullptr;
    bool drag_title_=false;
    ImGuiID rail_window_=0,toolbar_window_=0,status_window_=0;
    int last_revealed_=0;
    int restored_primary_=-1,restored_secondary_=-1;
    bool restore_selection_=true,portable_layout_=false;
    std::array<bool,native_panes> place_floating_{};
    int focus_=-1;
    int pending_pane_=-1;
    using FocusRegion=rmlui_visual::WorkbenchRegion;
    struct FocusLocation {
        FocusRegion region=FocusRegion::None;
        std::string_view view;
    };
    Placement pending_placement_=Placement::Right;
    ui::WorkflowTask task_=ui::WorkflowTask::Measurements;
    FocusRegion view_region(std::string_view view) const {
        switch(views_.area(view)) {
        case Area::PrimarySideBar:return FocusRegion::PrimarySideBar;
        case Area::SecondarySideBar:return FocusRegion::SecondarySideBar;
        case Area::Panel:return FocusRegion::Panel;
        default:return FocusRegion::None;
        }
    }
    FocusLocation keyboard_focus(const ui::RmlShell* shell) const {
        if(shell && shell->workbench().keyboard_active()) {
            const auto& wb=shell->workbench();
            if(wb.status_bar_focused())return {FocusRegion::StatusBar,{}};
            if(wb.view_header_focused(rmlui_visual::command_center_mount))return {FocusRegion::CommandBar,{}};
            if(const auto view=project_stack_.focused_view(wb);!view.empty())return {view_region(view),view};
            if(const auto view=panel_.stack().focused_view(wb);!view.empty())return {view_region(view),view};
            if(const auto view=controller_.focused_stack_view(wb);!view.empty())return {view_region(view),view};
            if(wb.view_header_focused() || wb.collection_focused(std::string_view{}) ||
                (!panel_.selected().empty() && wb.collection_focused(panel_.selected())))
                return {FocusRegion::Panel,panel_.selected()};
            for(int i=0;i<native_panes;++i) {
                const auto& mount=sidebar_mounts_[i];
                if(mount.submitted && wb.view_header_focused(mount_key(i))) {
                    const auto key=view_key(mount.owner);
                    if(!key.empty())return {view_region(key),key};
                }
                const auto key=view_key(i);
                if(!key.empty() && wb.collection_focused(key))return {view_region(key),key};
            }
            if(wb.toolbar_focused() || wb.view_header_focused(ui::slide_tab_mount) || wb.view_header_focused(ui::other_slide_tab_mount))
                return {FocusRegion::EditorToolbar,rmlui_visual::editor_action_view};
            return {FocusRegion::ActivityBar,{}};
        }
        const auto* context=ImGui::GetCurrentContext();
        for(auto* window=context?context->NavWindow:nullptr;window;window=window->ParentWindow) {
            if(project_stacked())for(int pane:{0,2})if(window->ID==stack_windows_[pane])
                return {view_region(keys[pane]),keys[pane]};
            if(window->ID==rail_window_)return {FocusRegion::ActivityBar,{}};
            if(window->ID==toolbar_window_)return {FocusRegion::EditorToolbar,rmlui_visual::editor_action_view};
            if(window->ID==ImHashStr("Slide"))return {FocusRegion::Editor,rmlui_visual::editor_action_view};
            if(window->ID==panel_.window_id())return {FocusRegion::Panel,panel_.selected()};
            if(window->ID==status_window_)return {FocusRegion::StatusBar,{}};
            const int pane=pane_index(window->Name);
            if(pane<0)continue;
            const auto key=view_key(pane);
            if(!key.empty()) {
                const auto region=view_region(key);
                if(region!=FocusRegion::None)return {region,key};
            }
        }
        return {};
    }

    void sync_layout_context() {
        controller_.sync_context_keys(shell_ ? &shell_->workbench() : nullptr, keyboard_focus(shell_).view,
            editor_group_count_, editor_has_document_, blocked_);
    }

    LayoutPreset layout_preference() const {
        return parse_layout_preset(preferences.layout_preset()).value_or(LayoutPreset::Default);
    }

    void configure_layout_preset(LayoutPreset preset) {
        using rmlui_visual::ActivityBarPosition;
        using rmlui_visual::PanelAlignment;
        layout_preset_ = preset;
        const bool analysis = preset == LayoutPreset::AnalysisFocus;
        const bool tables = preset == LayoutPreset::FullWidthTables;
        const auto position = views_.activity_bar_position();
        if (!analysis) last_visible_activity_position_ = ActivityBarPosition::Side;
        else if (position != ActivityBarPosition::Hidden) last_visible_activity_position_ = position;
        views_.set_activity_bar_position(analysis ? ActivityBarPosition::Hidden : ActivityBarPosition::Side);
        views_.set_sidebar_position(rmlui_visual::SideBarPosition::Left);
        views_.set_panel_position(rmlui_visual::PanelPosition::Bottom);
        views_.set_panel_alignment(analysis ? PanelAlignment::EditorWidth : PanelAlignment::FullWidth);
        if (tables) {
            if (views_.area(ui::BottomPanel::results) != Area::Panel)
                views_.reset_view_location(ui::BottomPanel::results);
            views_.reveal(ui::BottomPanel::results);
            views_.extent(Area::Panel).fraction = 0.45f;
        }
        views_.set_collapsed(Area::PrimarySideBar, analysis || tables);
        views_.set_collapsed(Area::SecondarySideBar, tables);
        views_.set_collapsed(Area::Panel, preset == LayoutPreset::Default);
        views_.extent(Area::Panel).maximized = false;
        sync_layout_context();
        portable_layout_ = true;
        reset_ = true;
    }

    void sync_layout_preference() {
        const auto preset = layout_preference();
        if (preset == observed_layout_preference_) return;
        observed_layout_preference_ = preset;
        configure_layout_preset(preset);
    }

    void reset_layout_preference() {
        if (preferences.values().override_value(ui::SettingScope::Workspace, ui::layout_preset_setting))
            preferences.change(ui::SettingScope::Workspace, false, ui::layout_preset_setting, std::nullopt);
        observed_layout_preference_ = layout_preference();
    }

    void register_layout_preset_actions() {
        const auto add = [this](const char* id, std::string title, int group, int order,
                std::function<void()> invoke, std::function<bool()> checked = {}) {
            actions_.add({id,std::move(title),"View",{}, {},{{"view.layout",group,order},{"palette",group,order}}},
                std::move(invoke), [this,checked=std::move(checked)] {
                    return rmlui_visual::ActionStatus{true,!blocked_,checked && checked(),blocked_ ? "Finish the current dialog first." : ""};
                });
        };
        add("workbench.activityBar.toggleVisibility", "Toggle Activity Bar Visibility", 4, 3,
            [this] { toggle_activity_bar_visibility(); }, [this] {
                return views_.activity_bar_position() != rmlui_visual::ActivityBarPosition::Hidden;
            });
        add("workbench.sideBar.toggleSide", "Toggle Side Bar Position", 5, 2,
            [this] { toggle_sidebar_side(); }, [this] {
                return views_.sidebar_position() == rmlui_visual::SideBarPosition::Right;
            });
        const auto add_preset = [&](const char* id, LayoutPreset preset, int order) {
            add(id, std::string("Layout Preset: ") + layout_preset_title(preset), 6, order,
                [this,preset] { apply_layout_preset(preset); }, [this,preset] { return layout_preset_ == preset; });
        };
        add_preset("workbench.layout.preset.default", LayoutPreset::Default, 0);
        add_preset("workbench.layout.preset.analysisFocus", LayoutPreset::AnalysisFocus, 1);
        add_preset("workbench.layout.preset.fullWidthTables", LayoutPreset::FullWidthTables, 2);
        add("workbench.layout.preset.reset", "Reset Layout Preset", 6, 3,
            [this] { reset_layout_preset(); });
    }

    bool focus_native_region(FocusRegion region) {
        ImGuiID window=0;
        int inspector=-1;
        switch(region) {
        case FocusRegion::ActivityBar:window=rail_window_;break;
        case FocusRegion::EditorToolbar:window=toolbar_window_;break;
        case FocusRegion::Editor:window=ImHashStr("Slide");break;
        case FocusRegion::Panel:window=panel_.window_id();break;
        case FocusRegion::StatusBar:window=status_window_;break;
        case FocusRegion::PrimarySideBar:
        case FocusRegion::SecondarySideBar: {
            const auto selected=views_.selected(region==FocusRegion::PrimarySideBar?Area::PrimarySideBar:Area::SecondarySideBar);
            inspector=pane_index_by_key(selected);
            if(inspector>=0)window=ImHashStr(pane_name(inspector));
            break;
        }
        case FocusRegion::CommandBar:
        case FocusRegion::None:return false;
        }
        auto* target=window?ImGui::FindWindowByID(window):nullptr;
        if(!target || (!target->WasActive && !target->Active))return false;
        if(inspector>=0)focus_=inspector;
        return focus_native_window(target);
    }
    static bool focus_native_window(ImGuiWindow* target) {
        ImGui::FocusWindow(target,ImGuiFocusRequestFlags_UnlessBelowModal);
        if(ImGui::GetCurrentContext()->NavWindow!=target)return false;
        ImGui::NavInitWindow(target,false);
        ImGui::SetNavCursorVisible(true);
        return true;
    }
    static int leaf_count(const ImGuiDockNode* node) {
        if(!node)return 0;
        return node->IsLeafNode()?1:leaf_count(node->ChildNodes[0])+leaf_count(node->ChildNodes[1]);
    }
    bool swapped_sides() const {return views_.sidebar_position()==rmlui_visual::SideBarPosition::Right;}
    bool on_right(Area side) const {return (side==Area::PrimarySideBar)==swapped_sides();}
    Placement side_placement(Area side) const {return on_right(side)?Placement::Right:Placement::Left;}
    ImGuiDockNode* side_node(ImGuiDockNode* node,const ImGuiDockNode* center,Area side) const {
        if(!node || node==center)return nullptr;
        if(node->IsLeafNode())return dock_area(node,center)==side?node:nullptr;
        const int first=node->SplitAxis==ImGuiAxis_X && on_right(side)?1:0;
        if(auto* found=side_node(node->ChildNodes[first],center,side))return found;
        return side_node(node->ChildNodes[1-first],center,side);
    }
    bool has_room_for_sides(float width) const {return width>=980*ui::design::scale();}
    Placement default_placement(int index,float width) const {
        return side_placement(index==3 && has_room_for_sides(width)?Area::SecondarySideBar:Area::PrimarySideBar);
    }
    static ImVec2 floating_position() {
        const auto* viewport=ImGui::GetMainViewport();
        return {viewport->WorkPos.x+viewport->WorkSize.x*.58f,viewport->WorkPos.y+48*ui::design::scale()};
    }
    static ImVec2 floating_size() {
        return {std::min(336*ui::design::scale(),ImGui::GetMainViewport()->WorkSize.x*.42f),0};
    }
    void default_right(ImGuiID& center,float width,float) {
        ImGuiID right=0;
        ImGui::DockBuilderSplitNode(center,ImGuiDir_Right,std::min(ui::design::metrics.sidebar_width*ui::design::scale(),width*.38f)/std::max(1.f,width),&right,&center);
        ImGui::DockBuilderDockWindow(workflow_pane,right);
    }
    bool place_panel(int index,Placement placement) {
        panel_dock_.clear();
        auto* center=editor_node();
        if(!center)return false;
        const auto* name=pane_name(index);
        if(placement==Placement::Floating) {
            if(auto* window=ImGui::FindWindowByName(name)) {
                ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(),window,true);
                ImGui::SetWindowPos(window,floating_position(),ImGuiCond_Always);
                ImGui::SetWindowSize(window,floating_size(),ImGuiCond_Always);
            } else {
                ImGui::DockBuilderDockWindow(name,0);
                place_floating_[index]=true;
            }
            return true;
        }
        place_floating_[index]=false;
        const bool right=placement!=Placement::Left;
        const auto side=right==swapped_sides()?Area::PrimarySideBar:Area::SecondarySideBar;
        auto* destination=side_node(ImGui::DockBuilderGetNode(dock_),center,side);
        ImGuiID target=destination?destination->ID:0,remaining=0;
        if(!target) {
            center=panel_dock_.region(center);
            const float width=std::min(ui::design::metrics.sidebar_width*ui::design::scale(),center->Size.x*.42f);
            ImGui::DockBuilderSplitNode(center->ID,right?ImGuiDir_Right:ImGuiDir_Left,width/std::max(1.f,center->Size.x),&target,&remaining);
        } else if(placement==Placement::StackRight) {
            // Do not leave an empty slot when this is the only panel on that side.
            if(destination->ID==docking_id(name) && destination->Windows.Size==1)return true;
            ImGui::DockBuilderSplitNode(target,ImGuiDir_Down,.5f,&target,&remaining);
        }
        ImGui::DockBuilderDockWindow(name,target);
        ImGui::DockBuilderFinish(dock_);
        return true;
    }
    static ImGuiID docking_id(const char* name) {
        if(const auto* window=ImGui::FindWindowByName(name))return window->DockId;
        if(const auto* settings=ImGui::FindWindowSettingsByID(ImHashStr(name)))return settings->DockId;
        return 0;
    }
    ImGuiDockNode* editor_node() const {
        auto* slide=ImGui::DockBuilderGetNode(docking_id("Slide"));
        if(slide && ImGui::DockNodeGetRootNode(slide)->ID==dock_)return slide;
        return ImGui::DockBuilderGetCentralNode(dock_);
    }
    Area dock_area(const ImGuiDockNode* node,const ImGuiDockNode* center) const {
        if(node==center)return Area::Editor;
        for(auto* child=node;child && child->ParentNode;child=child->ParentNode) {
            const auto* parent=child->ParentNode;
            const bool first=parent->ChildNodes[0]==child;
            const auto* opposite=parent->ChildNodes[first?1:0];
            for(auto* ancestor=center;ancestor;ancestor=ancestor->ParentNode) {
                if(ancestor!=opposite)continue;
                if(parent->SplitAxis!=ImGuiAxis_X)return Area::Editor;
                return first!=swapped_sides()?Area::PrimarySideBar:Area::SecondarySideBar;
            }
        }
        return Area::Floating;
    }
    static bool contains_node(const ImGuiDockNode* tree,const ImGuiDockNode* target) {
        if(!tree || !target)return false;
        if(tree==target)return true;
        return !tree->IsLeafNode() && (contains_node(tree->ChildNodes[0],target) || contains_node(tree->ChildNodes[1],target));
    }
    ImGuiDockNode* panel_dock_target(ImGuiDockNode* editor,rmlui_visual::PanelAlignment alignment) const {
        if(!editor)return nullptr;
        if(alignment==rmlui_visual::PanelAlignment::EditorWidth)return editor;
        if(alignment!=rmlui_visual::PanelAlignment::Left && alignment!=rmlui_visual::PanelAlignment::Right)return nullptr;
        const auto* root=ImGui::DockNodeGetRootNode(editor);
        const bool swapped=swapped_sides();
        const auto opposite_area=alignment==rmlui_visual::PanelAlignment::Left
            ?(swapped?Area::PrimarySideBar:Area::SecondarySideBar)
            :(swapped?Area::SecondarySideBar:Area::PrimarySideBar);
        const auto* opposite=side_node(const_cast<ImGuiDockNode*>(root),editor,opposite_area);
        if(!opposite)return nullptr;
        const auto* slot=panel_dock_.node();
        const auto* slot_parent=slot?slot->ParentNode:nullptr;
        for(auto* node=editor;node && node->ParentNode;node=node->ParentNode) {
            auto* parent=node->ParentNode;
            if(parent==slot_parent)return node;
            const auto* sibling=parent->ChildNodes[parent->ChildNodes[0]==node?1:0];
            if(contains_node(sibling,opposite))
                return (parent->SplitAxis==ImGuiAxis_X && node==parent->ChildNodes[alignment==rmlui_visual::PanelAlignment::Left?0:1])?node:nullptr;
        }
        return nullptr;
    }
    bool restore_portable_layout(std::string_view header) {
        constexpr std::string_view marker="\n; qupathxx view-layout=";
        const auto start=header.find(marker);
        if(start==std::string_view::npos)return false;
        header.remove_prefix(start+marker.size());
        auto layout=views_;
        if(!layout.restore(header.substr(0,header.find_first_of("\r\n"))))return false;
        const bool stacked=layout.stacked(keys[0]);
        if(stacked!=(layout.container(keys[2])==keys[0]) || (stacked && !sidebar_area(layout.area(keys[0]))))return false;
        for(int i=0;i<4;++i) {
            if(layout.container(keys[i])!=(stacked && i==2?keys[0]:keys[i]) || layout.area(keys[i])==Area::Panel ||
                (i==1 && layout.area(keys[i])==Area::SecondarySideBar))return false;
        }
        for(const auto id:{ui::BottomPanel::jobs,ui::BottomPanel::activity})
            if(layout.area(id)!=Area::Panel)return false;
        const auto containers=layout.containers(Area::Panel);
        for(const auto id:{ui::BottomPanel::container,ui::BottomPanel::activity_container})
            if(std::find(containers.begin(),containers.end(),id)==containers.end())return false;
        views_=std::move(layout);
        last_sidebar_position_=views_.sidebar_position();
        last_panel_position_=views_.panel_position();
        last_activity_position_=views_.activity_bar_position();
        last_panel_alignment_=views_.panel_alignment();
        return true;
    }
    void build_portable_dock(ImGuiID center,rmlui_visual::WorkbenchLayout layout) {
        const auto mounted_pane=[&](std::string_view container) {
            const int pane=sidebar_pane(container);
            if(pane==2 && project_stacked())return -1;
            return pane>=0 && (!shared_pane(pane) || !view_key(pane).empty())?pane:-1;
        };
        const auto fraction=[&](Area area) -> std::optional<float> {
            const auto order=views_.containers(area);
            if(std::none_of(order.begin(),order.end(),[&](auto id){return mounted_pane(id)>=0;}))return {};
            return views_.extent(area).fraction;
        };
        layout.restore_sidebars(fraction(Area::PrimarySideBar),fraction(Area::SecondarySideBar));
        float remaining=layout.dock_area.width;
        const bool swapped=layout.sidebar_position==rmlui_visual::SideBarPosition::Right;
        const bool right_first=layout.panel_position==rmlui_visual::PanelPosition::Bottom &&
            views_.panel_alignment()==rmlui_visual::PanelAlignment::Left;
        const Area first_area=(right_first!=swapped)?Area::SecondarySideBar:Area::PrimarySideBar;
        const Area second_area=first_area==Area::PrimarySideBar?Area::SecondarySideBar:Area::PrimarySideBar;
        for(const auto area:{first_area,second_area}) {
            const bool primary=area==Area::PrimarySideBar;
            const float extent=(primary?layout.primary_sidebar:layout.secondary_sidebar).width;
            if(extent<=0)continue;
            const auto direction=primary==swapped?ImGuiDir_Right:ImGuiDir_Left;
            ImGuiID side=0;
            ImGui::DockBuilderSplitNode(center,direction,extent/remaining,&side,&center);
            remaining-=extent;
            std::array<bool,native_panes> docked{};
            for(const auto id:views_.containers(area))if(const int pane=mounted_pane(id);pane>=0 && !std::exchange(docked[pane],true))
                ImGui::DockBuilderDockWindow(pane_name(pane),side);
        }
        for(int i=0;i<4;++i) {
            if(views_.area(keys[i])==Area::Editor)ImGui::DockBuilderDockWindow(panes[i],center);
            if(views_.area(keys[i])==Area::Floating) {
                ImGui::DockBuilderDockWindow(panes[i],0);
                place_floating_[i]=true;
            }
        }
        ImGui::DockBuilderDockWindow("Slide",center);
    }
    void measure_sidebars(float width) {
        const auto* center=ImGui::DockBuilderGetNode(docking_id("Slide"));
        if(!center)return;
        for(const auto area:{Area::PrimarySideBar,Area::SecondarySideBar}) {
            if(views_.selected(area).empty())continue;
            const auto* side=side_node(ImGui::DockBuilderGetNode(dock_),center,area);
            if(side && side->Size.x>0)views_.extent(area).resize(side->Size.x,width);
        }
    }
    void publish_drop_zones(rmlui_visual::WorkbenchLayout layout,rmlui_visual::PanelAlignment alignment,float scale) {
        const auto* center=ImGui::DockBuilderGetNode(docking_id("Slide"));
        auto* dock=ImGui::DockBuilderGetNode(dock_);
        const auto width=[&](Area area) {
            const auto* side=center && !views_.selected(area).empty()?side_node(dock,center,area):nullptr;
            return side?side->Size.x:0.f;
        };
        layout.primary_sidebar.width=width(Area::PrimarySideBar);
        layout.secondary_sidebar.width=width(Area::SecondarySideBar);
        const auto drop=[&](Area area){return layout.view_drop_area(area,alignment,scale);};
        shell_->workbench().set_view_drop_zones({{primary_views,drop(Area::PrimarySideBar)},
            {secondary_views,drop(Area::SecondarySideBar)},
            {ui::BottomPanel::container,drop(Area::Panel),Area::Panel}});
        shell_->workbench().set_container_drop_zones({
            {Area::PrimarySideBar,drop(Area::PrimarySideBar)},
            {Area::SecondarySideBar,drop(Area::SecondarySideBar)},
            {Area::Panel,drop(Area::Panel)}});
    }
    void sync_view_placement() {
        const auto* center=ImGui::DockBuilderGetNode(docking_id("Slide"));
        if(!center)return;
        for(std::size_t i=0;i<std::size(panes);++i) {
            if(i==2 && project_stacked())continue;
            const auto id=docking_id(panes[i]);
            if(const auto* node=ImGui::DockBuilderGetNode(id))views_.place(keys[i],dock_area(node,center));
            else if(!id && (ImGui::FindWindowByName(panes[i]) || ImGui::FindWindowSettingsByID(ImHashStr(panes[i]))))
                views_.place(keys[i],Area::Floating);
        }
        if(restore_selection_) {
            const auto legacy=keys[last_revealed_];
            // The dedicated Panel restores its own selected child. Older
            // inspector preferences only supply a fallback for native views.
            if(views_.area(legacy)!=Area::Panel)views_.prefer(legacy);
            if(restored_primary_>=0 && views_.area(keys[restored_primary_])==Area::PrimarySideBar)
                views_.prefer(keys[restored_primary_]);
            if(restored_secondary_>=0 && views_.area(keys[restored_secondary_])==Area::SecondarySideBar)
                views_.prefer(keys[restored_secondary_]);
            restore_selection_=false;
        }
    }
    void sync_shared_docks() {
        for(int pane=legacy_panes;pane<native_panes;++pane) {
            const auto* name=pane_name(pane);
            const auto id=docking_id(name);
            const auto view=view_key(pane);
            if(view.empty()) {
                if(!id)continue;
                if(auto* window=ImGui::FindWindowByName(name))
                    ImGui::DockContextProcessUndockWindow(ImGui::GetCurrentContext(),window,true);
                else ImGui::DockBuilderDockWindow(name,0);
                continue;
            }
            const auto area=views_.area(view);
            const auto* center=editor_node();
            const auto* node=ImGui::DockBuilderGetNode(id);
            if(center && (!node || dock_area(node,center)!=area) &&
                place_panel(pane,side_placement(area)) &&
                views_.selected(area)==view)focus_=pane;
        }
    }
    void prepare_node(ImGuiDockNode* node) {
        if(!node || node==panel_dock_.node())return;
        bool shell_owned=!node->Windows.empty(),has_slide=false;
        for(auto* window:node->Windows) {
            bool primary=window->ID==ImHashStr("Slide");
            has_slide=has_slide || primary;
            primary=primary || pane_index(window->Name)>=0;
            shell_owned=shell_owned && primary;
        }
        // A primary panel may be dropped over the viewer. Keep both reachable;
        // the activity rail selects inspectors, never the Slide window.
        if(has_slide && node->Windows.Size>1)shell_owned=false;
        auto flags=node->LocalFlags & ~(ImGuiDockNodeFlags_HiddenTabBar|ImGuiDockNodeFlags_NoTabBar);
        flags|=ImGuiDockNodeFlags_NoWindowMenuButton;
        if(shell_owned)flags|=ImGuiDockNodeFlags_NoTabBar;
        node->SetLocalFlags(flags);
        if(shell_owned) {
            ImGuiID preferred=node->SelectedTabId;
            for(auto* window:node->Windows) {
                const auto pane=pane_index(window->Name);
                if(pane<0 || (pane==2 && project_stacked()) || !views_.visible(view_key(pane)))continue;
                const auto view=view_key(pane);
                if(pane==focus_ || views_.selected(views_.area(view))==view)
                    preferred=ImHashStr("#TAB",0,window->ID);
                if(pane==focus_)break;
            }
            for(int i=0;i<node->Windows.Size;++i) {
                if(ImHashStr("#TAB",0,node->Windows[i]->ID)!=preferred)continue;
                if(i)std::swap(node->Windows[0],node->Windows[i]);
                break;
            }
            if(!node->Windows.empty())node->SelectedTabId=ImHashStr("#TAB",0,node->Windows[0]->ID);
        }
        prepare_node(node->ChildNodes[0]);prepare_node(node->ChildNodes[1]);
    }
public:
    static constexpr const char* project_pane="Project###Project and objects";
    static constexpr const char* image_pane="Image###Image and display";
    static constexpr const char* objects_pane="Annotations###Annotations";
    static constexpr const char* workflow_pane="Workflow###Measurements and jobs";
    inline static constexpr const char* panes[]={project_pane,image_pane,objects_pane,workflow_pane};
    static const char* activity_label(int index) {
        const auto* legacy=std::strstr(panes[index],"###");
        return ui::presentation_label(ui::shell_commands[index],legacy?legacy+3:panes[index]);
    }
    inline static constexpr const char* keys[]={"project","image","annotations","workflow"};
    Rect browser{0,0,1,1},objects{0,0,1,1},display{0,0,1,1},measurements{0,0,1,1},canvas{0,0,1,1};
    std::string gene_preference,kept_result_preference;
    std::vector<std::string> slide_sessions;
    ui::ProjectPreferences projects;
    bool objects_visible=true,annotations_only=false;
    explicit GuiWorkspace(const GuiOptions& options,const std::function<void(rmlui_visual::Extensions&)>& register_providers={})
        :enabled_(options.docked_workspace),reset_(options.reset_layout),
        path_(options.layout_path),panel_(views_,actions_,extensions_,enabled_) {
        annotations_only=enabled_;
        if(!enabled_ && (!path_.empty() || reset_)) throw std::invalid_argument("layout preferences require a docked workspace");
        if(enabled_) {
            actions_.use_context_keys(&context_keys_);
            actions_.add({"workbench.views.stack-project","Stack Project and Annotations","View",{}, {},
                {{"view.layout",2,3},{"palette",2,3}}},[this]{toggle_project_stack();},[this] {
                    return rmlui_visual::ActionStatus{true,!blocked_ && sidebar_area(views_.area(keys[0])),project_stacked(),{}};
                });
            controller_.register_layout_actions("view.layout","palette",[this]{return blocked_;});
            register_layout_preset_actions();
            extensions_.register_sidebar(Area::PrimarySideBar,primary_views);
            extensions_.register_sidebar(Area::SecondarySideBar,secondary_views);
            extensions_.reserve_shortcuts(ui::reserved_extension_shortcut);
            if(register_providers)register_providers(extensions_);
            extensions_.discover(ui::ui_extension_directory());
        }
        preferences=ui::GuiPreferences(ui::desktop_application?ui::desktop_application->user_settings_file:std::filesystem::path{},
            extensions_.setting_definitions(),&extensions_);
        extensions_.use_settings(preferences.values());
        extensions_.use_shortcuts(preferences.keys());
        observed_layout_preference_ = layout_preference();
        if(path_.empty()) return;
        if(path_.size()>32768 || path_.find('\0')!=std::string::npos || std::filesystem::u8path(path_).extension()!=std::filesystem::path(".ini"))
            throw std::invalid_argument("workspace layout path must be an .ini file");
        protect(options.startup_path);
        if(options.project) {protect(options.project->path());protect(options.project->recovery_source());}
        if(ui::desktop_application)protect(ui::desktop_application->user_settings_file.u8string());
        if(protected_) return;
        // ImGui does no automatic I/O. Read and write errors are recoverable
        // preference errors, never a reason to lose the open research project.
        try {
            const auto file=std::filesystem::u8path(path_);
            if(!std::filesystem::exists(file)) return;
            if(std::filesystem::file_size(file)>limit) {if(reset_) return;throw std::length_error("workspace layout exceeds 1 MiB");}
            std::ifstream input(file,std::ios::binary);
            if(!input) throw std::runtime_error("cannot read workspace layout");
            std::string data(limit+1,'\0');input.read(data.data(),static_cast<std::streamsize>(data.size()));data.resize(static_cast<std::size_t>(input.gcount()));
            if(input.bad() || data.size()>limit) throw std::runtime_error("cannot read bounded workspace layout");
            if(data.rfind("; qupathxx workspace layout v1\n",0)!=0 && data.rfind("; qupathxx workspace layout v1\r\n",0)!=0) {if(reset_) return;throw std::runtime_error("unrecognized workspace layout; reset layout to replace it");}
            const auto header_end=data.find("[Window]");const auto header=data.substr(0,header_end);
            preferences.read_workspace(header);
            observed_layout_preference_ = layout_preference();
            constexpr std::string_view disabled_marker="\n; qupathxx ui-extension-disabled=";
            std::vector<std::string> disabled_extensions;
            for(auto at=header.find(disabled_marker);at!=std::string::npos;at=header.find(disabled_marker,at+disabled_marker.size())) {
                const auto start=at+disabled_marker.size();
                disabled_extensions.push_back(header.substr(start,header.find_first_of("\r\n",start)-start));
            }
            extensions_.restore_disabled(disabled_extensions);
            portable_layout_=!reset_ && restore_portable_layout(header);
            if(portable_layout_ && project_stacked() && views_.selected_container(views_.area(keys[0]))==keys[0])
                moved_view_focus_=view_key(0);
            restore_selection_=!portable_layout_;
            upgrade_=!portable_layout_ && header.find("; qupathxx panel-layout=2")==std::string::npos;
            projects.load(header);
            objects_visible=header.find("; qupathxx objects-visible=0") == std::string::npos;
            const auto saved=[&](const std::string& entry) {
                return header.find(entry+"\n")!=std::string::npos || header.find(entry+"\r\n")!=std::string::npos;
            };
            for(int i=0;i<4;++i) {
                if(!reset_ && !portable_layout_ && saved(std::string("; qupathxx pane-hidden=")+keys[i]))views_.close(keys[i]);
                if(saved(std::string("; qupathxx sidebar=")+keys[i]))last_revealed_=i;
                if(!reset_ && saved(std::string("; qupathxx primary-view=")+keys[i]))restored_primary_=i;
                if(!reset_ && saved(std::string("; qupathxx secondary-view=")+keys[i]))restored_secondary_=i;
            }
            if(!portable_layout_) {
                views_.set_collapsed(Area::PrimarySideBar,!reset_ && saved("; qupathxx sidebar-collapsed=primary"));
                views_.set_collapsed(Area::SecondarySideBar,!reset_ && saved("; qupathxx sidebar-collapsed=secondary"));
            }
            annotations_only=header.find("; qupathxx object-filter=annotations") != std::string::npos;
            for(std::size_t i=0;i<ui::workflow_task_keys.size();++i) {
                const auto marker=std::string("; qupathxx workflow=")+ui::workflow_task_keys[i];
                if(header.find(marker+"\n")!=std::string::npos || header.find(marker+"\r\n")!=std::string::npos) task_=static_cast<ui::WorkflowTask>(i);
            }
            if(!reset_ && !portable_layout_)panel_.restore(header,task_==ui::WorkflowTask::Tables);
            if(reset_) {
                reset_layout_preference();
                return;
            }
            const auto preference=[&](const char* key) {
                const auto marker=std::string("\n; qupathxx ")+key+"=";
                const auto found=header.find(marker);
                if(found==std::string::npos)return std::string{};
                const auto start=found+marker.size();
                return header.substr(start,header.find_first_of("\r\n",start)-start);
            };
            const auto preset = parse_layout_preset(preference("layout-preset")).value_or(observed_layout_preference_);
            if (!portable_layout_ && preset != LayoutPreset::Default) configure_layout_preset(preset);
            else layout_preset_ = preset;
            using rmlui_visual::ActivityBarPosition;
            const auto position = views_.activity_bar_position();
            if (position != ActivityBarPosition::Hidden) last_visible_activity_position_ = position;
            else if (preference("activity-bar-last-visible") == "top")
                last_visible_activity_position_ = ActivityBarPosition::Top;
            if(portable_layout_) {
                const auto view=preference("stack-focus");
                const auto group=views_.container(view);
                if(views_.stacked(group) && views_.visible(view) && views_.selected_container(views_.area(view))==group)
                    moved_view_focus_=view;
            }
            gene_preference=preference("gene-view");
            kept_result_preference=preference("kept-result");
            const std::string slide_marker=std::string("\n")+ui::SlideSession::preference_marker;
            for(auto at=header.find(slide_marker);at!=std::string::npos && slide_sessions.size()<ui::SlideSession::max_profiles;
                    at=header.find(slide_marker,at+slide_marker.size())) {
                const auto start=at+slide_marker.size();
                const auto value=header.substr(start,header.find_first_of("\r\n",start)-start);
                if(value.size()<=ui::SlideSession::max_bytes)slide_sessions.push_back(value);
            }
            // Retain the user's splits when opening a pre-tabbed workspace.
            for(const auto& names:{std::pair{"Project and objects",project_pane},std::pair{"Image and display",image_pane},std::pair{"Measurements and jobs",workflow_pane}}) {
                const std::string old_header=std::string("[Window][")+names.first+"]";
                const auto at=data.find(old_header);
                if(at!=std::string::npos) data.replace(at,old_header.size(),std::string("[Window][")+names.second+"]");
            }
            ImGui::LoadIniSettingsFromMemory(data.data(),data.size());loaded_=true;
            if(!ImGui::FindWindowSettingsByID(ImHashStr(objects_pane))) {
                const auto* project=ImGui::FindWindowSettingsByID(ImHashStr(project_pane));
                if(project && project->DockId) ImGui::DockBuilderDockWindow(objects_pane,project->DockId);
            }
        } catch(const std::exception& e) {error_=e.what();writable_=false;}
    }
    bool enabled() const {return enabled_;}
    LayoutPreset layout_preset() const { return layout_preset_; }
    bool apply_layout_preset(LayoutPreset preset) {
        if (!preferences.change(ui::SettingScope::Workspace, false, ui::layout_preset_setting,
                ui::SettingValue{std::string(layout_preset_key(preset))})) return false;
        observed_layout_preference_ = preset;
        configure_layout_preset(preset);
        return true;
    }
    void toggle_activity_bar_visibility() {
        using rmlui_visual::ActivityBarPosition;
        const auto position = views_.activity_bar_position();
        if (position == ActivityBarPosition::Hidden) views_.set_activity_bar_position(last_visible_activity_position_);
        else {
            last_visible_activity_position_ = position;
            views_.set_activity_bar_position(ActivityBarPosition::Hidden);
        }
        sync_layout_context();
    }
    void toggle_sidebar_side() {
        using rmlui_visual::SideBarPosition;
        views_.set_sidebar_position(swapped_sides() ? SideBarPosition::Left : SideBarPosition::Right);
        sync_layout_context();
    }
    void reset_layout_preset() { reset(); }

    void set_activity_badge(std::string_view key,std::string text,bool alert=false) {
        if(text.empty()) {
            if(const auto it=activity_badges_.find(key);it!=activity_badges_.end()) {
                activity_badges_.erase(it);
                activity_badges_dirty_=true;
            }
            return;
        }
        if(const auto it=activity_badges_.find(key);it!=activity_badges_.end()) {
            if(it->second.text!=text || it->second.alert!=alert) {
                it->second.text=std::move(text);
                it->second.alert=alert;
                activity_badges_dirty_=true;
            }
        } else {
            activity_badges_.emplace(std::string(key),ActivityBadge{std::move(text),alert});
            activity_badges_dirty_=true;
        }
    }
    void refresh_activity_badges(ui::RmlShell* shell) {
        if(shell && enabled_ && activity_badges_dirty_) {
            shell->workbench().set_activity(present_activity_items());
            activity_badges_dirty_=false;
        }
    }
    void set_native_toolbar_window(ImGuiID id) {toolbar_window_=id;}
    void set_status_window(ImGuiID id) {status_window_=id;}
    std::string_view focused_action_view(const ui::RmlShell* shell) const {return keyboard_focus(shell).view;}
    void cycle_keyboard_focus(ui::RmlShell* shell,int step) {
        if(!enabled_)return;
        rmlui_visual::cycle_workbench_focus(keyboard_focus(shell).region,step,[&](FocusRegion region) {
            if(shell && region==FocusRegion::ActivityBar && shell->focus_activity())return true;
            if(shell && region==FocusRegion::EditorToolbar && shell->focus_toolbar())return true;
            if(shell && region==FocusRegion::CommandBar && shell->workbench().focus_view_header(rmlui_visual::command_center_mount))return true;
            if(!focus_native_region(region))return false;
            if(shell && region==FocusRegion::StatusBar && shell->workbench().focus_status_bar())return true;
            if(shell && region==FocusRegion::Panel && shell->workbench().focus_view_header())return true;
            if(shell && focus_>=0 && (region==FocusRegion::PrimarySideBar || region==FocusRegion::SecondarySideBar)) {
                if(focus_==0 && project_stacked() && project_stack_.focus(shell->workbench(),view_key(0)))return true;
                const int mount=sidebar_mount(docking_id(pane_name(focus_)));
                if(mount>=0 && shell->workbench().focus_view_header(mount_key(mount)))return true;
            }
            if(shell)shell->workbench().clear_focus();
            return true;
        });
    }
    bool take_settings_request() {const bool requested=settings_requested_;settings_requested_=false;return requested;}
    bool loaded() const {return loaded_;}
    const std::string& path() const {return path_;}
    int active_pane() const {
        const auto selected=views_.selected(Area::PrimarySideBar);
        return pane_index_by_key(selected);
    }
    bool visible(const char* name) const {
        const int i=pane_index(name);
        return i<0 || views_.visible(stack_member(i)?keys[i]:view_key(i));
    }
    template<class Draw> void draw_shared_sidebars(Draw draw) {
        if(!enabled_)return;
        for(int pane=legacy_panes;pane<native_panes;++pane) {
            const auto view=view_key(pane);
            if(!views_.visible(view) || !docking_id(pane_name(pane)))continue;
            const auto area=views_.area(view);
            Rect bounds;
            if(begin(pane_name(pane),bounds,ImGuiWindowFlags_NoMove)) {
                if(extensions_.has_view(view)) {
                    ui::LayoutSurface surface("sidebar/extension-frame");
                    title(views_.view_title(view).data());
                } else title(views_.view_title(view).data());
                const std::string group(views_.container(view));
                if(shell_ && group==views_.selected_container(area) && views_.stacked(group)) {
                    presented_stacks_.insert(group);
                    ui::draw_extension_stack(controller_.stack_for(group),*shell_,group,blocked_,[&](auto id,const auto& box) {
                        draw(id,area,false,&box);
                    });
                } else if(views_.visible(view) && views_.area(view)==area && !views_.view_collapsed(view)) {
                    ImGui::PushID(view.data(),view.data()+view.size());
                    draw(view,area,false,nullptr);
                    ImGui::PopID();
                }
            }
            ImGui::End();
        }
    }
    bool pane_presented(const char* name) const {
        const auto i=pane_index(name);
        if(stack_member(i)) {
            const auto* window=ImGui::FindWindowByID(stack_windows_[i]);
            return window && !views_.view_collapsed(keys[i]) && visible(name) && (window->Active || window->WasActive);
        }
        const auto* window=ImGui::FindWindowByName(name);
        return visible(name) && window && (window->Active || window->WasActive) &&
            (!window->DockNode || window->DockTabIsVisible);
    }
    bool can_toggle_sidebar(Area area) const {return enabled_ && !views_.preferred(area).empty();}
    bool sidebar_visible(Area area) const {return !views_.selected(area).empty();}
    void toggle_sidebar(Area area) {
        if(can_toggle_sidebar(area))views_.set_collapsed(area,!views_.collapsed(area));
    }
    ui::WorkflowTask workflow_task() const {return task_;}
    void select_task(ui::WorkflowTask task) {task_=task;}
    ui::BottomPanel& panel() {return panel_;}
    rmlui_visual::ActionRegistry& actions() {return actions_;}
    rmlui_visual::Extensions& extensions() {return extensions_;}
    const rmlui_visual::ViewLayout& view_layout() const {return views_;}
    static std::string_view destination_title(std::string_view container,const rmlui_visual::ViewLayout& layout) {
        const bool swapped=layout.sidebar_position()==rmlui_visual::SideBarPosition::Right;
        if(container==primary_views)return swapped?"Dock on right":"Dock on left";
        if(container==secondary_views)return swapped?"Dock on left":"Dock on right";
        if(container==ui::BottomPanel::container)return "Bottom Panel";
        return layout.container_title(container);
    }
    bool place_workbench_view(const rmlui_visual::ViewPlacement& placement) {
        if(legacy_pane(placement.view) && (!project_stacked() || placement.container!=keys[0]))return false;
        if(blocked_ || !views_.place_view(placement))return false;
        focus_moved_view(placement.view);
        return true;
    }
    bool reset_workbench_view(std::string_view view) {
        if(blocked_ || !views_.view_available(view))return false;
        views_.reset_view_location(view);
        views_.reveal(view);
        focus_moved_view(view);
        return true;
    }
    void select(const char* name) {
        const int i=pane_index(name);if(i<0)return;
        if(stack_member(i)) {select_view(keys[i],0);moved_view_focus_=keys[i];return;}
        select_view(view_key(i),i);
    }
    void hide(const char* name) {
        const int i=pane_index(name);
        if(i==0 && project_stacked())views_.set_collapsed(views_.area(keys[0]),true);
        else if(i>=0)views_.close(view_key(i));
    }
    void activate(const char* name) {
        const int i=pane_index(name);if(i<0 || shared_pane(i))return;
        if(i==0 && project_stacked()) {
            const auto area=views_.area(keys[0]);
            if(area==Area::PrimarySideBar && views_.selected_container(area)==keys[0])views_.set_collapsed(area,true);
            else if(views_.select_container(area,keys[0]))focus_moved_view(view_key(0));
            return;
        }
        const auto revealed=activity_.activate(keys[i]);
        if(const int pane=pane_index_by_key(revealed);pane>=0)select_view(revealed,pane);
    }
    void activate_extension_container(std::string_view id) {
        if(!extensions_.sidebar_area(id))return;
        if(const auto view=activity_.activate(id,extensions_.activity_destinations());!view.empty())focus_moved_view(view);
    }
    bool sidebar_pointer_target(const ui::RmlShell& shell,const ImGuiWindow* window,ImVec2 point) const {
        if(stack_resizing())return true;
        for(;window;window=window->ParentWindow) {
            if(window->Flags&ImGuiWindowFlags_Popup)return false;
            const auto pane=pane_index(window->Name);
            if(pane>=0 || window->ID==panel_.window_id()) {
                const auto stack_owns=[&](const rmlui_visual::ViewStack& stack) {
                    if(stack.owns_pointer(point.x,point.y))return true;
                    for(const auto& section:stack.sections())
                        if(contains(shell.workbench().collection_bounds(section.view),point))return true;
                    return false;
                };
                if(stack_owns(project_stack_) || stack_owns(panel_.stack()))return true;
                for(const auto& name:presented_stacks_)
                    if(stack_owns(const_cast<GuiWorkspace*>(this)->controller_.stack_for(name)))return true;
            }
            if(pane<0)continue;
            const auto view=view_key(pane);
            if(!view.empty() && contains(shell.workbench().collection_bounds(view),point))return true;
            const int mount=sidebar_mount(window->DockId);
            return mount>=0 && sidebar_mounts_[mount].submitted && contains(shell.workbench().view_header_bounds(mount_key(mount)),point);
        }
        return false;
    }
    rmlui_visual::ContextKeyService& context_keys() {return context_keys_;}
    const rmlui_visual::ContextKeyService& context_keys() const {return context_keys_;}
    rmlui_visual::WorkbenchController& controller() {return controller_;}
    void sync_context_keys(const ui::RmlShell* shell,std::size_t editor_groups,bool editor_has_document,bool modal_open) {
        editor_group_count_=editor_groups;
        editor_has_document_=editor_has_document;
        controller_.sync_context_keys(shell?&shell->workbench():nullptr,keyboard_focus(shell).view,
            editor_groups,editor_has_document,modal_open);
    }
    bool place_workbench_container(const rmlui_visual::ContainerPlacement& moved) {
        if((moved.container==keys[1] && moved.area!=Area::PrimarySideBar) ||
                (moved.area==Area::Panel && std::find(std::begin(keys),std::end(keys),moved.container)!=std::end(keys)))
            return false;
        const auto previous_area=views_.container_area(moved.container);
        if(!views_.can_place_container(moved) || !views_.place_container(moved))
            return false;
        if(const int pane=sidebar_pane(moved.container);pane>=0 && !shared_pane(pane) &&
                previous_area && *previous_area!=moved.area)
            place_panel(pane,side_placement(moved.area));
        controller_.sync_context_keys(shell_?&shell_->workbench():nullptr,keyboard_focus(shell_).view,
            editor_group_count_,editor_has_document_,blocked_);
        return true;
    }
    bool input_stack(ui::RmlShell& shell,const rmlui_visual::Input& input,int resize,bool blocked) {
        if((!blocked || project_stack_.resizing()) && project_stack_.input(shell.workbench(),input,resize))return true;
        if((!blocked || panel_.stack().resizing()) && panel_.stack().input(shell.workbench(),input,resize))return true;
        return controller_.input_stacks(shell.workbench(),input,resize,blocked);
    }
    bool stack_resizing() const {
        return project_stack_.resizing() || panel_.stack().resizing() || controller_.stack_resizing();
    }
    bool stack_keyboard_target(const ui::RmlShell& shell) const {
        return !project_stack_.focused_view(shell.workbench()).empty() ||
            !panel_.stack().focused_view(shell.workbench()).empty() ||
            !controller_.focused_stack_view(shell.workbench()).empty();
    }
    void dispatch_view_commands(ui::RmlShell& shell) {
        auto& wb=shell.workbench();
        project_stack_.dispatch(wb);
        panel_.stack().dispatch(wb);
        controller_.dispatch_stacks(wb);
        for(const auto& id:wb.take_view_commands())invoke_panel_control(id);
        for(int i=0;i<native_panes;++i) {
            for(const auto& id:wb.take_view_commands(mount_key(i))) {
                if(blocked_ || !sidebar_mounts_[i].submitted)continue;
                if(id==sidebar_overflow_command()) {
                    sidebar_menu_mount_=i;
                    sidebar_menu_.request();
                } else select_sidebar_tab(i,id);
            }
        }
    }
    void draw_sidebar_menu(bool blocked,std::string& return_focus) {
        if(!shell_ || !sidebar_menu_.active())return;
        auto& wb=shell_->workbench();
        const auto mount=sidebar_menu_mount_;
        const auto& group=sidebar_mounts_[mount];
        const auto anchor_id=rmlui_visual::view_mount_control_id(mount_key(mount),sidebar_overflow_command());
        const auto anchor=group.submitted?wb.bounds(anchor_id):ui::ShellRect{};
        std::vector<rmlui_visual::CommandContribution> choices;
        if(anchor.width>0)for(const auto& tab:group.tabs) {
            if(tab.view_tab().empty())continue;
            const auto bounds=wb.bounds(rmlui_visual::view_mount_control_id(mount_key(mount),tab.id));
            if(bounds.width<=0)choices.push_back({tab.id,tab.title,{},{},tab.enabled});
        }
        const auto choice=sidebar_menu_.draw(*shell_,choices,blocked || choices.empty(),"More views","No matches",anchor);
        if(sidebar_menu_.active())return;
        sidebar_menu_mount_=-1;
        if(choice && select_sidebar_tab(mount,*choice,true)) {
            return_focus.clear();
            wb.clear_focus();
        } else if(anchor.width>0) return_focus=anchor_id;
        else if(group.submitted && group.owner>=0) moved_view_focus_=view_key(group.owner);
    }
    void invoke_panel_control(std::string_view id) {
        const std::string view(panel_.selected()),container(views_.container(view));
        panel_.invoke_view_control(id);
        if(!view.empty() && views_.container(view)!=container)focus_moved_view(view);
    }
    void finish_sidebar_mounts(bool can_focus) {
        if(!shell_)return;
        auto& wb=shell_->workbench();
        if(!stack_presented_)project_stack_.hide(wb);
        std::set<std::string_view> presented_views;
        for(const auto& s:presented_stacks_)presented_views.insert(s);
        controller_.hide_unused_stacks(wb,presented_views);
        for(int i=0;i<native_panes;++i)
            if(!sidebar_mounts_[i].submitted)wb.hide_view_header(mount_key(i));
        if(!can_focus || moved_view_focus_.empty())return;
        const auto group=views_.container(moved_view_focus_);
        if(views_.stacked(group)) {
            if(!views_.visible(moved_view_focus_) || views_.selected_container(views_.area(moved_view_focus_))!=group)
                moved_view_focus_.clear();
            else if(project_stack_.focus(wb,moved_view_focus_) ||
                    panel_.stack().focus(wb,moved_view_focus_) ||
                    controller_.focus_stack_view(wb,moved_view_focus_))
                moved_view_focus_.clear();
        } else wb.focus_view_tab(std::exchange(moved_view_focus_,{}));
    }
    bool focus_sidebar_content(ui::RmlShell& shell) {
        auto& wb=shell.workbench();
        if(const auto view=project_stack_.tab_to_body(wb);!view.empty()) {
            if(wb.focus_collection(view))return true;
            auto* body=ImGui::FindWindowByID(stack_windows_[view==keys[2]?2:0]);
            return body && (body->Active || body->WasActive) && focus_native_window(body);
        }
        if(const auto view=panel_.stack().tab_to_body(wb);!view.empty() && wb.focus_collection(view))
            return true;
        if(const auto view=controller_.stack_tab_to_body(wb);!view.empty() && wb.focus_collection(view))
            return true;
        for(int i=0;i<native_panes;++i) {
            if(!wb.view_header_focused(mount_key(i)))continue;
            const auto& group=sidebar_mounts_[i];
            if(!group.submitted || group.tabs.empty())return false;
            const auto last=std::find_if(group.tabs.rbegin(),group.tabs.rend(),[&](const auto& tab) {
                return tab.enabled && wb.bounds(rmlui_visual::view_mount_control_id(mount_key(i),tab.id)).width>0;
            });
            if(last==group.tabs.rend() || wb.focused_control()!=rmlui_visual::view_mount_control_id(mount_key(i),last->id))return false;
            if(wb.focus_collection(view_key(group.owner)))return true;
            auto* body=ImGui::FindWindowByName(pane_name(group.owner));
            return body && (body->WasActive || body->Active) && focus_native_window(body);
        }
        return false;
    }
    void dock_left(const char* name) {request_placement(name,Placement::Left);}
    void dock_right(const char* name,bool stack=false) {request_placement(name,stack?Placement::StackRight:Placement::Right);}
    void float_panel(const char* name) {request_placement(name,Placement::Floating);}
    inline static constexpr std::array placements={Placement::Left,Placement::Right,Placement::StackRight,Placement::Floating};
    static constexpr const char* placement_caption(Placement placement) {
        constexpr const char* captions[]={"Dock on left","Dock on right","Stack on right","Float panel","Reset View Location"};
        return captions[static_cast<std::size_t>(placement)];
    }
    bool can_place(const char* name,Placement placement) const {
        const auto pane=pane_index(name);
        if(pane<0 || shared_pane(pane))return false;
        if(pane!=1 || placement==Placement::Floating || placement==Placement::Default)return true;
        return (placement!=Placement::Left)==swapped_sides();
    }
    static const char* legacy_pane(std::string_view view) {
        const auto match=std::find(std::begin(keys),std::end(keys),view);
        return match==std::end(keys)?nullptr:panes[match-std::begin(keys)];
    }
    bool move_view(const char* name,Placement placement) {return request_placement(name,placement);}
    bool reset_view_location(const char* name) {return move_view(name,Placement::Default);}
    template<class Actions> void title(const char* caption,int extra_actions,Actions draw_actions) {
        if(stack_body_ || ImGui::GetCurrentWindow()->SkipItems)return;
        const auto* window=ImGui::GetCurrentWindow();const auto* name=window->Name;
        const bool docked=window->DockNode!=nullptr;
        ui::ActionRow row(extra_actions+1+(docked?1:0));
        ui::design::Heading heading;
        const float height=ui::design::metrics.icon_size*ui::design::scale();
        const auto at=ImGui::GetCursorScreenPos();
        const int pane=pane_index(name);
        const int mount=shell_ && docked && pane>=0 && sidebar_area(views_.area(view_key(pane)))?
            sidebar_mount(window->DockId):-1;
        const float mounted=mount>=0?mount_sidebar(pane,mount,at,row.field_width(),height):0;
        const ImVec2 label_size{row.field_width(),std::max(height,mounted)};
        if(docked)ImGui::InvisibleButton("##Drag panel",label_size);
        else ImGui::Dummy(label_size);
        if(docked && mounted<=0) {
            const auto* text=ui::i18n::text(caption);
            const ImVec4 clip{at.x,at.y,at.x+row.field_width(),at.y+height};
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{at.x,at.y+(height-ImGui::GetFontSize())*.5f},ImGui::GetColorU32(ImGuiCol_Text),text,nullptr,0,&clip);
            ui::trace_layout(ui::LayoutKind::Caption,caption);
        }
        const bool other_tab=mounted>0 && inactive_tab_at(mount,ImGui::GetIO().MousePos);
        if(ImGui::IsItemActivated())drag_title_=!other_tab;
        if(docked && !shared_pane(pane) && !blocked_ && drag_title_ && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            auto* window=ImGui::GetCurrentWindow();auto& context=*ImGui::GetCurrentContext();
            if(window->DockNode)ImGui::DockContextQueueUndockWindow(&context,window);
            ImGui::StartMouseMovingWindow(window);context.MovingWindow=window;
        }
        if(docked && mounted<=0 && !shared_pane(pane) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ui::SetTooltip("%s",ui::i18n::text("Drag panel to dock or float"));
        row.next();ImGui::BeginDisabled(blocked_);
        ui::IconReason layout_reason(ImGui::GetTopMostPopupModal()?"Finish the current dialog first.":"Wait for the current work to finish.");
        const auto view=pane>=0?view_key(pane):std::string_view{};
        if(ui::IconButton("Panel layout",ui::Icon::PanelLayout)) {
            sidebar_title_actions_=actions_.capture_actions(rmlui_visual::view_title_actions,extensions_.action_context(view));
            ImGui::OpenPopup("Panel layout");
        }
        if(ui::BeginPopupMenu("Panel layout")) {
            const auto contextual=actions_.present(sidebar_title_actions_);
            for(const auto& row:contextual)if(ui::action_menu_item(row)) {
                const auto selected=std::find_if(sidebar_title_actions_.begin(),sidebar_title_actions_.end(),
                    [&](const auto& target){return target.id()==row.definition.id;});
                if(selected!=sidebar_title_actions_.end())actions_.invoke(*selected);
            }
            if(!contextual.empty())ui::Separator();
            if(shared_pane(pane)) {
                for(const auto target:views_.view_destinations(view))
                    if(ui::MenuItem(destination_title(target,views_).data()))place_workbench_view({std::string(view),std::string(target),{}});
            } else for(const auto placement:placements)
                if(can_place(name,placement) && ui::MenuItem(placement_caption(placement)))move_view(name,placement);
            ui::Separator();
            if(ui::MenuItem(placement_caption(Placement::Default))) {
                if(shared_pane(pane))reset_workbench_view(view);
                else reset_view_location(name);
            }
            if(ui::MenuItem("Hide panel"))hide(name);
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();draw_actions(row);
        if(docked) {row.next();if(ui::IconButton("Close panel",ui::Icon::Close))hide(name);}
    }
    void title(const char* caption) {title(caption,0,[](ui::ActionRow&){});}
    const std::string& error() const {return error_;}
    void protect(const std::string& source) {
        if(path_.empty() || source.empty()) return;
        std::error_code error;
        const auto destination=std::filesystem::absolute(std::filesystem::u8path(path_)).lexically_normal();
        const auto candidate=std::filesystem::absolute(std::filesystem::u8path(source)).lexically_normal();
        if(destination==candidate || std::filesystem::equivalent(destination,candidate,error)) {
            protected_=true;writable_=false;error_="Workspace layout cannot replace a project or image source";
        }
    }
    void reset() {
        if(protected_)return;
        reset_=true;loaded_=false;writable_=true;error_.clear();
        layout_preset_ = LayoutPreset::Default;
        last_visible_activity_position_ = rmlui_visual::ActivityBarPosition::Side;
        reset_layout_preference();
        views_.reset();
        last_sidebar_position_=views_.sidebar_position();
        last_panel_position_=views_.panel_position();
        last_activity_position_=views_.activity_bar_position();
        last_panel_alignment_=views_.panel_alignment();
        rejoin_annotations_=false;
        panel_.reset();
        portable_layout_=false;
        kept_result_preference.clear();
        place_floating_.fill(false);
        restored_primary_=restored_secondary_=-1;
        restore_selection_=true;
        sync_layout_context();
    }
    void dockspace(bool blocked=false,ui::RmlShell* shell=nullptr) {
        if(!enabled_) return;
        blocked_=blocked;
        shell_=shell;
        sync_layout_preference();
        for(auto& mount:sidebar_mounts_)mount.submitted=false;
        stack_presented_=false;
        presented_stacks_.clear();
        stack_windows_.fill(0);
        controller_.sync_context_keys(shell?&shell->workbench():nullptr,keyboard_focus(shell).view,
            editor_group_count_,editor_has_document_,blocked_);
        dock_=ImGui::GetID("Research workspace dockspace");
        const auto available=ImGui::GetContentRegionAvail();
        const auto activity_pos=views_.activity_bar_position();
        const auto sidebar_pos=views_.sidebar_position();
        const auto panel_pos=views_.panel_position();
        const auto palign=views_.panel_alignment();
        if(shell)shell->workbench().set_activity_position(activity_pos,sidebar_pos);
        const float scale=ui::design::scale(),rail=shell?shell->workbench().rail_width():ui::design::metrics.activity_width*scale;
        const auto origin=ImGui::GetCursorScreenPos();
        const float status=shell?ImGui::GetFrameHeight():ImGui::GetFrameHeightWithSpacing()+2*ui::design::spacing.sm*scale;
        const float command=std::max(0.f,origin.y-ImGui::GetCurrentWindow()->MenuBarRect().Min.y);
        if(sidebar_pos!=last_sidebar_position_ || panel_pos!=last_panel_position_ ||
           activity_pos!=last_activity_position_) {
            last_sidebar_position_=sidebar_pos;
            last_panel_position_=panel_pos;
            last_activity_position_=activity_pos;
            last_panel_alignment_=palign;
            portable_layout_=true;
            reset_=true;
        } else if(palign!=last_panel_alignment_) {
            const bool old_partial=last_panel_alignment_==rmlui_visual::PanelAlignment::Left ||
                last_panel_alignment_==rmlui_visual::PanelAlignment::Right;
            const bool new_partial=palign==rmlui_visual::PanelAlignment::Left ||
                palign==rmlui_visual::PanelAlignment::Right;
            last_panel_alignment_=palign;
            panel_dock_.clear();
            if(panel_pos==rmlui_visual::PanelPosition::Bottom && (old_partial || new_partial)) {
                portable_layout_=true;
                reset_=true;
            }
        }
        const bool custom_chrome=shell && (activity_pos!=rmlui_visual::ActivityBarPosition::Side ||
            sidebar_pos!=rmlui_visual::SideBarPosition::Left || panel_pos!=rmlui_visual::PanelPosition::Bottom);
        rmlui_visual::WorkbenchLayout layout=custom_chrome
            ?rmlui_visual::WorkbenchLayout::compose({origin.x,origin.y-command,std::max(1.f,available.x),
                command+std::max(status+1,available.y)},{command,rail,status},views_,scale,
                true,true,panel_.visible() && panel_pos!=rmlui_visual::PanelPosition::Bottom)
            :rmlui_visual::WorkbenchLayout({origin.x,origin.y-command,std::max(rail+1,available.x),
                command+std::max(status+1,available.y)},{command,rail,status});
        layout.sidebar_position=sidebar_pos;
        const auto activity=layout.activity_bar;
        if(!blocked)for(int i=0;i<4;++i)
            ui::action_shortcut(actions_,static_cast<ui::CommandId>(static_cast<int>(ui::CommandId::Header_ProjectPanel)+i));
        if(shell) {
            if(custom_chrome) {
                if(activity_pos==rmlui_visual::ActivityBarPosition::Hidden) shell->workbench().place_rail(0,0,0);
                else shell->workbench().place_rail({activity.x,activity.y,activity.width,activity.height});
            } else {
                shell->workbench().place_rail(activity.x,activity.y,activity.height);
                ImGui::Dummy({activity.width,activity.height});ImGui::SameLine(0,0);
            }
        } else {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::PushStyleColor(ImGuiCol_ChildBg,ui::design::color(ui::design::colors().bg_primary));
        ImGui::BeginChild("Activity rail",{activity.width,activity.height},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        rail_window_=ImGui::GetCurrentWindow()->ID;
        ImGui::BeginDisabled(blocked);
        ui::IconReason rail_reason(ImGui::GetTopMostPopupModal()?"Finish the current dialog first.":"Wait for the current work to finish.");
        constexpr ui::Icon icons[]={ui::Icon::Project,ui::Icon::Image,ui::Icon::Annotations,ui::Icon::Workflow};

        float y=0;
        for(const auto& item:activity_.present(extensions_.activity_destinations())) {
            const int i=pane_index_by_key(item.id);
            ImGui::SetCursorPos({0,y});y+=ui::design::metrics.activity_row*scale;
            if(i<0 || shared_pane(i)) {
                if(ui::ActivityButton(item.title.c_str(),ui::Icon::Project,item.selected))activate_extension_container(item.id);
                continue;
            }
            const bool pressed=ui::ActivityButton(activity_label(i),icons[i],item.selected,ui::command_chord(ui::shell_commands[i]));
            ui::trace_layout_command(ui::command(ui::shell_commands[i]).legacy_id);if(pressed)activate(panes[i]);
        }
        ImGui::SetCursorPos({0,std::max(y,activity.height-ui::design::metrics.activity_row*scale)});
        if(ui::ActivityButton(ui::command(ui::CommandId::Shell_Settings).caption,ui::Icon::Gear,false)) settings_requested_=true;
        ui::trace_layout_command(ui::command(ui::CommandId::Shell_Settings).legacy_id);
        ImGui::EndDisabled();ImGui::EndChild();ImGui::PopStyleColor();ImGui::PopStyleVar();ImGui::SameLine(0,0);
        }
        const auto work=layout.work_area;
        const ImVec2 work_origin{work.x,work.y},work_size{work.width,work.height};
        const auto size=work_size;
        const bool bottom=panel_pos==rmlui_visual::PanelPosition::Bottom;
        const bool supports_panel_dock=bottom && palign!=rmlui_visual::PanelAlignment::FullWidth;
        if(reset_)panel_dock_.forget();
        else if(!supports_panel_dock || !panel_.visible())panel_dock_.clear();
        if(reset_ || !ImGui::DockBuilderGetNode(dock_)) {
            ImGui::DockBuilderRemoveNode(dock_);
            ImGui::DockBuilderAddNode(dock_,ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodePos(dock_,{layout.dock_area.x,layout.dock_area.y});
            ImGui::DockBuilderSetNodeSize(dock_,{std::max(1.f,layout.dock_area.width),layout.dock_area.height});
            if(portable_layout_)build_portable_dock(dock_,layout);
            else {
                ImGuiID center=dock_,left=0;
                const float sidebar=std::min(size.x*.42f,ui::design::metrics.sidebar_width*ui::design::scale());
                ImGui::DockBuilderSplitNode(center,ImGuiDir_Left,sidebar/size.x,&left,&center);
                ImGui::DockBuilderDockWindow(project_pane,left);
                ImGui::DockBuilderDockWindow(image_pane,left);
                ImGui::DockBuilderDockWindow(objects_pane,left);
                if(default_placement(3,size.x)==Placement::Right)default_right(center,size.x-sidebar,size.y);
                else ImGui::DockBuilderDockWindow(workflow_pane,left);
                ImGui::DockBuilderGetNode(left)->SelectedTabId=ImHashStr("#TAB",0,ImHashStr(project_pane));
                ImGui::DockBuilderDockWindow("Slide",center);
            }
            ImGui::DockBuilderFinish(dock_);reset_=false;
            upgrade_=false;
        }
        if(upgrade_ && has_room_for_sides(size.x)) {
            const auto* project=ImGui::FindWindowByName(project_pane);
            const auto* slide=ImGui::FindWindowByName("Slide");
            bool old_default=project && project->DockNode && slide && slide->DockNode && leaf_count(ImGui::DockBuilderGetNode(dock_))==2 && project->Pos.x<slide->Pos.x;
            for(const auto* name:panes) {const auto* pane=ImGui::FindWindowByName(name);old_default=old_default && pane && pane->DockId==project->DockId;}
            if(old_default) {auto center=slide->DockId;default_right(center,slide->DockNode->Size.x,size.y);ImGui::DockBuilderFinish(dock_);upgrade_=false;}
        }
        if(rejoin_annotations_) {
            const auto target=docking_id(project_pane);
            if(target && ImGui::DockBuilderGetNode(target)) {
                ImGui::DockBuilderDockWindow(objects_pane,target);
                ImGui::DockBuilderFinish(dock_);
                rejoin_annotations_=false;
            } else if(place_panel(2,side_placement(Area::PrimarySideBar)))rejoin_annotations_=false;
        }
        if(pending_pane_>=0) {
            const auto pane=pending_pane_;
            const bool reset_location=pending_placement_==Placement::Default;
            const auto placement=reset_location?default_placement(pane,size.x):pending_placement_;
            if(place_panel(pane,placement)) {
                if(reset_location)views_.reset_view_location(keys[pane]);
                sync_view_placement();
                if(!reset_location || views_.visible(keys[pane]))select(panes[pane]);
            }
            pending_pane_=-1;
        }
        // Enforce the same rule after native drag/drop and when restoring older
        // preferences; disabling a menu alone leaves those routes unrestricted.
        const auto* image=ImGui::FindWindowByName(image_pane);const auto* slide=ImGui::FindWindowByName("Slide");
        if(image && slide && image->DockNode && slide->DockNode &&
            dock_area(image->DockNode,slide->DockNode)==Area::SecondarySideBar)
            place_panel(1,side_placement(Area::PrimarySideBar));
        sync_view_placement();
        sync_shared_docks();
        auto* dock_target=supports_panel_dock?panel_dock_target(editor_node(),palign):nullptr;
        if(!bottom) {
            panel_.measure(work_origin,work_size,scale,shell);
            if(layout.panel.width>0 && layout.panel.height>0)
                panel_.place({layout.panel.x,layout.panel.y},{layout.panel.width,layout.panel.height},scale);
        } else if(dock_target) {
            const auto* region=panel_dock_.region(dock_target);
            auto extent=size;
            if(region->Size.x>0)extent.x=region->Size.x;
            for(auto* parent=region->ParentNode;parent;parent=parent->ParentNode) {
                if(parent->SplitAxis!=ImGuiAxis_Y)continue;
                if(region->Size.y>0)extent.y=std::min(extent.y,region->Size.y);
                break;
            }
            extent.y=std::max(1.f,extent.y-ImGui::GetStyle().DockingSeparatorSize);
            layout.editor={region->Pos.x,region->Pos.y,extent.x,extent.y};
            const auto alignment=rmlui_visual::PanelAlignment::EditorWidth;
            layout.place_panel(alignment,panel_.measure(region->Pos,extent,scale,shell));
            if(layout.panel.height>0)panel_dock_.reserve(dock_target,layout.panel.height,extent.y,dock_);
            else panel_dock_.clear();
        } else {
            panel_dock_.clear();
            if(auto* ed=editor_node())
                layout.editor={ed->Pos.x,ed->Pos.y,std::max(1.f,ed->Size.x),std::max(1.f,ed->Size.y)};
            layout.place_panel(rmlui_visual::PanelAlignment::FullWidth,panel_.measure(work_origin,work_size,scale,shell));
            const auto box=layout.panel;
            if(box.height>0)panel_.place({box.x,box.y},{box.width,box.height},scale);
        }
        // Also migrate detached tool groups saved with the old hidden-tab rule.
        for(const auto& entry:ImGui::GetCurrentContext()->DockContext.Nodes.Data) {
            auto* node=static_cast<ImGuiDockNode*>(entry.val_p);
            if(node && !node->ParentNode)prepare_node(node);
        }
        if(custom_chrome)ImGui::SetCursorScreenPos({layout.dock_area.x,layout.dock_area.y});
        ImGui::DockSpace(dock_,{std::max(1.f,layout.dock_area.width),layout.dock_area.height},ImGuiDockNodeFlags_NoWindowMenuButton);
        if(auto* slot=panel_dock_.node()) {
            panel_dock_.finish(slot);
            panel_.place(slot->Pos,slot->Size,scale);
            layout.panel=*panel_.bounds();
        }
        measure_sidebars(size.x);
        if(shell) {
            publish_drop_zones(layout,dock_target?palign:rmlui_visual::PanelAlignment::FullWidth,scale);
            const auto items=present_activity_items();
            shell->workbench().set_activity(items);
            activity_badges_dirty_=false;
            if(ui::layout_trace) {
                ui::LayoutSurface surface("activity/extension");
                for(const auto& item:items)if(extensions_.sidebar_area(item.id)) {
                    const auto box=shell->workbench().bounds(item.id);
                    if(box.width<=0 || box.height<=0)continue;
                    const ImRect bounds{{box.x,box.y},{box.x+box.width,box.y+box.height}};
                    const auto before=ui::layout_trace->items.size();
                    ui::trace_layout(ui::LayoutKind::Icon,item.title.c_str(),ui::Icon::Project,&bounds);
                    if(ui::layout_trace->items.size()>before)ui::layout_trace->items.back().command=item.id;
                }
            }
        }
    }
    bool begin(const char* name,Rect& bounds,ImGuiWindowFlags flags=0) {
        const int index=pane_index(name);
        if(shell_ && stack_member(index))return begin_stack_body(index,bounds);
        if(index>=0 && !views_.visible(view_key(index)))return begin_inactive(index,bounds);
        return begin_docked(name,index,bounds,flags);
    }
    void end() {
        if(std::exchange(stack_body_,false))ImGui::EndChild();
        ImGui::End();
    }
    bool stacked_body() const {return stack_body_;}
private:
    bool begin_inactive(int index,Rect& bounds) {
            // Existing inspector bodies also poll native jobs. Keep that work
            // alive in a noninteractive, unsaved sink without submitting the
            // real pane: ImGui can reclaim its inactive dock's viewer space.
            const auto sink=std::string("##Inactive inspector ")+mount_key(index);
            ImGui::SetNextWindowPos({-10000,-10000});ImGui::SetNextWindowSize({320,240});
            ImGui::Begin(sink.c_str(),nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoInputs|ImGuiWindowFlags_NoDecoration);
            ImGui::SetWindowHiddenAndSkipItemsForCurrentFrame(ImGui::GetCurrentWindow());
            bounds={0,0,0,0};return false;
    }
    bool begin_docked(const char* name,int index,Rect& bounds,ImGuiWindowFlags flags) {
        const auto localized=ui::i18n::label(name);
        ui::design::Heading title;
        const bool slide=ImHashStr(name)==ImHashStr("Slide");
        if(slide) ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        bool open=true;
        const bool floating=index>=0 && !docking_id(name);
        if(shell_ && index>=0 && !floating && sidebar_area(views_.area(view_key(index))))
            flags|=ImGuiWindowFlags_NoBackground;
        if(floating) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,ui::design::metrics.panel_radius*ui::design::scale());
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,ui::design::metrics.border*ui::design::scale());
        }
        if(index>=0) {
            const auto* viewport=ImGui::GetMainViewport();
            ImGui::SetNextWindowSizeConstraints({240*ui::design::scale(),160*ui::design::scale()},viewport->WorkSize);
            if(place_floating_[index]) {
                ImGui::SetNextWindowPos(floating_position());
                ImGui::SetNextWindowSize(floating_size());
                place_floating_[index]=false;
            }
            if(focus_==index) {ImGui::SetNextWindowFocus();focus_=-1;}
        }
        const bool visible=ImGui::Begin(localized.c_str(),index>=0?&open:nullptr,flags|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoFocusOnAppearing);
        if(floating)ImGui::PopStyleVar(2);
        if(!open && index>=0)views_.close(view_key(index));
        if(slide) ImGui::PopStyleVar();
        const auto p=ImGui::GetWindowPos(),s=ImGui::GetWindowSize();
        bounds={p.x,p.y,s.x,s.y};
        return visible;
    }
    bool begin_stack_body(int index,Rect& bounds) {
        if(!views_.visible(view_key(0)) || (index!=0 && !stack_presented_))return begin_inactive(index,bounds);
        Rect parent;
        const auto flags=ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoMove;
        if(!begin_docked(project_pane,0,parent,flags)) {ImGui::End();return begin_inactive(index,bounds);}
        if(index==0) {
            title("Project");
            const auto at=ImGui::GetCursorScreenPos(),size=ImGui::GetContentRegionAvail();
            project_stack_.present(shell_->workbench(),{at.x,at.y,size.x,size.y},ui::design::scale(),
                [](std::string_view caption){return std::string(ui::i18n::text(caption.data()));},blocked_);
            stack_presented_=true;
            if(ui::layout_trace)trace_stack();
        }
        const auto& sections=project_stack_.sections();
        const auto section=std::find_if(sections.begin(),sections.end(),[&](const auto& section){return section.view==keys[index];});
        if(section==sections.end() || section->body.height<1 || section->body.width<1) {
            ImGui::End();return begin_inactive(index,bounds);
        }
        const auto& body=section->body;
        ImGui::SetCursorScreenPos({body.x,body.y});
        const bool visible=ImGui::BeginChild(section->mount.c_str(),{body.width,body.height},ImGuiChildFlags_None,
            ImGuiWindowFlags_NoBackground);
        stack_body_=true;
        stack_windows_[index]=ImGui::GetCurrentWindow()->ID;
        bounds={body.x,body.y,body.width,body.height};
        return visible;
    }
    void trace_stack() {
        ui::LayoutSurface surface("sidebar/stack");
        const auto record=[&](const rmlui_visual::Rect& box,const std::string& id) {
            if(box.width<=0 || box.height<=0)return;
            const ImRect bounds{{box.x,box.y},{box.x+box.width,box.y+box.height}};
            const auto count=ui::layout_trace->items.size();
            ui::trace_layout(ui::LayoutKind::TextButton,id.c_str(),ui::Icon::Info,&bounds);
            if(ui::layout_trace->items.size()>count)ui::layout_trace->items.back().command=id;
        };
        using Action=rmlui_visual::ViewHeaderAction;
        for(const auto& section:project_stack_.sections()) {
            for(const auto action:{Action::StackSection,Action::Earlier,Action::Later}) {
                const auto id=rmlui_visual::view_mount_control_id(section.mount,rmlui_visual::view_header_id(action,section.view));
                record(shell_->workbench().bounds(id),id);
            }
            record(section.sash,"sash/"+section.view);
            record(section.body,"body/"+section.view);
        }
    }
public:
    bool save() {
        if(!enabled_ || path_.empty() || !writable_) return false;
        try {
            sync_layout_preference();
            std::string stack_focus;
            const auto focused=keyboard_focus(shell_).view;
            if(views_.stacked(views_.container(focused))) {
                views_.prefer(focused);
                stack_focus=focused;
            }
            panel_dock_.clear();
            std::size_t size=0;const char* data=ImGui::SaveIniSettingsToMemory(&size);
            if(gene_preference.size()>16384 || gene_preference.find_first_of("\r\n")!=std::string::npos)throw std::invalid_argument("Invalid gene-view workspace preference");
            if(kept_result_preference.size()>65664 || kept_result_preference.find_first_of("\r\n")!=std::string::npos)
                throw std::invalid_argument("Invalid kept result workspace preference");
            std::string layout_preferences="; qupathxx view-layout="+views_.serialize()+"\n";
            layout_preferences += std::string("; qupathxx layout-preset=") + layout_preset_key(layout_preset_) + "\n";
            using rmlui_visual::ActivityBarPosition;
            if (views_.activity_bar_position() == ActivityBarPosition::Hidden &&
                    last_visible_activity_position_ == ActivityBarPosition::Top)
                layout_preferences += "; qupathxx activity-bar-last-visible=top\n";
            if(!stack_focus.empty())layout_preferences+="; qupathxx stack-focus="+stack_focus+"\n";
            layout_preferences+=preferences.workspace_header();
            for(const auto& record:slide_sessions)
                layout_preferences+=std::string(ui::SlideSession::preference_marker)+record+"\n";
            for(const auto& id:extensions_.disabled_ids())layout_preferences+="; qupathxx ui-extension-disabled="+id+"\n";
            for(int i=0;i<4;++i)if(!views_.open(keys[i]))layout_preferences+=std::string("; qupathxx pane-hidden=")+keys[i]+"\n";
            const auto primary=views_.preferred(Area::PrimarySideBar),secondary=views_.preferred(Area::SecondarySideBar);
            if(!primary.empty())layout_preferences+="; qupathxx primary-view="+std::string(primary)+"\n";
            if(!secondary.empty())layout_preferences+="; qupathxx secondary-view="+std::string(secondary)+"\n";
            if(views_.collapsed(Area::PrimarySideBar))layout_preferences+="; qupathxx sidebar-collapsed=primary\n";
            if(views_.collapsed(Area::SecondarySideBar))layout_preferences+="; qupathxx sidebar-collapsed=secondary\n";
            const std::string header=std::string("; qupathxx workspace layout v1\n; qupathxx language=")+ui::i18n::preference()+"\n; qupathxx panel-layout=2\n; qupathxx theme="+ui::design::name(ui::design::state.choice)+"\n; qupathxx sidebar="+keys[last_revealed_]+"\n"+layout_preferences+panel_.preferences()+"; qupathxx workflow="+ui::workflow_task_keys[static_cast<std::size_t>(task_)]+"\n"+
                (gene_preference.empty()?"":"; qupathxx gene-view="+gene_preference+"\n")+
                (kept_result_preference.empty()?"":"; qupathxx kept-result="+kept_result_preference+"\n")+
                "; qupathxx objects-visible="+(objects_visible?"1":"0")+"\n; qupathxx object-filter="+(annotations_only?"annotations":"all")+"\n"+projects.header();
            if(header.size()>limit || size>limit-header.size()) throw std::length_error("workspace layout exceeds 1 MiB");
            const auto parent=std::filesystem::u8path(path_).parent_path();
            if(!parent.empty()) std::filesystem::create_directories(parent);
            detail::AtomicExportFile file(path_,limit);file.write(header.data(),header.size());file.write(data,size);file.commit();return true;
        } catch(const std::exception& e) {error_=e.what();return false;}
    }
private:
    static const std::string& sidebar_overflow_command() {
        static const auto command=rmlui_visual::view_header_id(rmlui_visual::ViewHeaderAction::Overflow,{});
        return command;
    }
    bool select_sidebar_tab(int mount,std::string_view id,bool focus_tab=false) {
        const auto target=rmlui_visual::view_tab_target(sidebar_mounts_[mount].tabs,id);
        const auto pane=pane_index_by_key(target);
        if(pane<0 || !views_.visible(target) || sidebar_mount(docking_id(pane_name(pane)))!=mount)return false;
        select_view(target,pane);
        if(focus_tab)moved_view_focus_=target;
        return true;
    }
    static int pane_index(const char* name) {
        const auto id=ImHashStr(name);
        for(int i=0;i<native_panes;++i)if(id==ImHashStr(pane_name(i)))return i;
        return -1;
    }
    void focus_moved_view(std::string_view view) {
        moved_view_focus_=view;
        if(const int pane=pane_index_by_key(view);pane>=0 && sidebar_area(views_.area(view)))focus_=pane;
    }
    void select_view(std::string_view view,int pane) {
        views_.reveal(view);
        if(!shared_pane(pane))last_revealed_=pane;
        focus_=pane;
        ImGui::SetWindowFocus(pane_name(pane));
    }
    int pane_index_by_key(std::string_view key) const {return sidebar_pane(views_.container(key));}
    int sidebar_pane(std::string_view container) const {
        for(int i=0;i<native_panes;++i)if(container==mount_key(i))return i;
        if(const auto area=extensions_.sidebar_area(container))
            return *area==Area::PrimarySideBar?legacy_panes:legacy_panes+1;
        return -1;
    }
    static bool sidebar_area(Area area) {return area==Area::PrimarySideBar || area==Area::SecondarySideBar;}
    static bool contains(const ui::ShellRect& box,ImVec2 point) {
        return box.width>0 && box.height>0 && ImRect({box.x,box.y},{box.x+box.width,box.y+box.height}).Contains(point);
    }
    static int sidebar_mount(ImGuiID node) {
        if(!node)return -1;
        for(int i=0;i<native_panes;++i)if(docking_id(pane_name(i))==node)return i;
        return -1;
    }
    bool inactive_tab_at(int mount,ImVec2 point) const {
        for(const auto& item:sidebar_mounts_[mount].tabs)
            if(!item.selected && contains(shell_->workbench().bounds(rmlui_visual::view_mount_control_id(mount_key(mount),item.id)),point))return true;
        return false;
    }
    float mount_sidebar(int pane,int mount,ImVec2 at,float width,float height) {
        auto& state=sidebar_mounts_[mount];
        const auto* window=ImGui::GetCurrentWindow();
        const auto area=views_.area(view_key(pane));
        std::vector<std::string_view> members;
        for(const auto container:views_.containers(area)) {
            const int i=sidebar_pane(container);
            if(i>=0 && docking_id(pane_name(i))==window->DockId)
                for(auto member:views_.views(container))if(views_.visible(member) &&
                    (!views_.stacked(container) || member==views_.preferred_view(container)))members.push_back(member);
        }
        state.tabs=rmlui_visual::mounted_view_tabs(views_,members,view_key(pane),[](std::string_view title) {
            return std::string(ui::i18n::text(std::string(title).c_str()));
        },blocked_);
        for(auto& tab:state.tabs) {
            tab.draggable=shared_pane(pane_index_by_key(tab.view_tab()));
            const auto group=views_.container(tab.view_tab());
            if(views_.stacked(group))tab.title=ui::i18n::text(views_.container_title(group).data());
        }
        if(state.tabs.size()>1) {
            auto& more=state.tabs.emplace_back(rmlui_visual::ViewHeaderAction::Overflow,std::string_view{},
                ui::i18n::text("More views"),1,false,!blocked_);
            more.glyph="…";
            more.draggable=false;
        }
        const float maximum=std::min(3*height,window->ClipRect.Max.y-at.y);
        if(at.y<window->ClipRect.Min.y-.5f || maximum<=0 || state.tabs.empty())return 0;
        const auto measured=shell_->workbench().place_view_header(state.tabs,at.x,at.y,width,maximum,mount_key(mount),true);
        state.owner=pane;
        state.submitted=true;
        if(ui::layout_trace) {
            ui::LayoutSurface surface("sidebar/header");
            for(const auto& item:state.tabs) {
                const auto id=rmlui_visual::view_mount_control_id(mount_key(mount),item.id);
                const auto box=shell_->workbench().bounds(id);
                if(box.width<=0 || box.height<=0)continue;
                const ImRect rect{{box.x,box.y},{box.x+box.width,box.y+box.height}};
                const auto before=ui::layout_trace->items.size();
                ui::trace_layout(ui::LayoutKind::TextButton,item.title.c_str(),ui::Icon::Info,&rect);
                if(ui::layout_trace->items.size()>before)ui::layout_trace->items.back().command=id;
            }
        }
        return measured;
    }
    bool request_placement(const char* name,Placement placement) {
        if(!can_place(name,placement))return false;
        pending_pane_=pane_index(name);
        if(stack_member(pending_pane_))toggle_project_stack();
        pending_placement_=placement;
        return true;
    }
};
}
