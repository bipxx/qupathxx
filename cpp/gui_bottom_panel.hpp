#pragma once

#include "gui_actions.hpp"
#include "gui_extension_ui.hpp"
#include "gui_quick_pick.hpp"
#include <rmlui_visual/extensions.hpp>
#include <rmlui_visual/workbench_layout.hpp>
#include <charconv>
#include <cmath>
#include <optional>
#include <utility>

namespace qpx::ui {

class BottomPanel {
    static constexpr auto area=rmlui_visual::ViewArea::Panel;
    rmlui_visual::ViewLayout& layout_;
    rmlui_visual::ActionRegistry& actions_;
    const rmlui_visual::Extensions& extensions_;
    rmlui_visual::PanelSize& size_;
    rmlui_visual::ViewHeader header_;
    rmlui_visual::ViewStack stack_{layout_,{}};
    std::vector<rmlui_visual::ViewHeaderItem> header_buttons_;
    GuiQuickPick header_menu_{"##Panel actions"};
    std::string header_menu_anchor_;
    RmlShell* shell_=nullptr;
    float header_height_=0;
    std::optional<rmlui_visual::Rect> bounds_;
    ImGuiID window_=0;
    float work_width_=0,work_height_=0;
    bool enabled_,blocked_=false;
    std::string focus_view_;

    rmlui_visual::ActionStatus availability(bool checked=false) const {
        return {enabled_,enabled_ && !blocked_,checked,blocked_?"Finish the current dialog first.":""};
    }

    void bind(CommandId id,int order,std::vector<rmlui_visual::ActionPlacement> placements,
            std::function<void()> handler,std::function<bool()> checked) {
        placements.push_back({"palette",1,order});
        placements.push_back({"view.layout",0,2+order});
        add_command_action(actions_,id,"View","",std::move(placements),
            std::move(handler),[this,checked=std::move(checked)]{return availability(checked());});
    }

    void bind_alignment(const char* id,const char* title,rmlui_visual::PanelAlignment alignment,int order) {
        actions_.add({id,title,"View",{}, {},{{"palette",1,order},{"view.layout",0,order}},"panelPosition == 'bottom'"},
            [this,alignment]{layout_.set_panel_alignment(alignment);},
            [this,alignment]{return availability(layout_.panel_alignment()==alignment);});
    }

    float place_header(ImVec2 origin,ImVec2 extent,float scale) {
        const float inset=design::spacing.sm*scale;
        const auto position=layout_.panel_position();
        const bool bottom=position==rmlui_visual::PanelPosition::Bottom;
        const float grip=size_.maximized?0.f:6.f*scale;
        const float side_grip=bottom?0.f:std::min(grip,extent.x);
        const float top_grip=bottom?grip:0.f;
        const float width=std::max(1.f,extent.x-2*inset-side_grip);
        const float maximum=std::max(1.f,extent.y-top_grip-2*inset-
            (header_.content_view().empty()?0.f:38.f*scale));
        return shell_->workbench().place_view_header(header_buttons_,
            origin.x+inset+(position==rmlui_visual::PanelPosition::Right?side_grip:0.f),
            origin.y+inset+top_grip,width,maximum,{},true);
    }

    static std::string_view preference(std::string_view header,std::string_view key) {
        const std::string marker="\n; qupathxx "+std::string(key)+"=";
        const auto start=header.find(marker);
        if(start==std::string_view::npos)return {};
        header.remove_prefix(start+marker.size());
        return header.substr(0,header.find_first_of("\r\n"));
    }

    float draw_splitter(const ImVec2& origin,ImVec2 extent) {
        if(size_.maximized) {
            ImGui::SetCursorScreenPos(origin);
            return 0.f;
        }
        const auto position=layout_.panel_position();
        const bool bottom=position==rmlui_visual::PanelPosition::Bottom;
        const bool left=position==rmlui_visual::PanelPosition::Left;
        const float s=design::scale();
        const auto grip=std::min(6.f*s,bottom?extent.y:extent.x);
        ImGui::SetCursorScreenPos({left?origin.x+extent.x-grip:origin.x,origin.y});
        ImGui::BeginDisabled(blocked_);
        ImGui::InvisibleButton("##Panel splitter",bottom?ImVec2{extent.x,grip}:ImVec2{grip,extent.y});
        ImGui::EndDisabled();
        const bool active=ImGui::IsItemActive(),hovered=ImGui::IsItemHovered();
        if(active || hovered)ImGui::SetMouseCursor(bottom?ImGuiMouseCursor_ResizeNS:ImGuiMouseCursor_ResizeEW);
        const auto seam_min=ImGui::GetItemRectMin(),seam_max=ImGui::GetItemRectMax();
        const auto& colors=design::colors();
        const float thickness=(active || hovered)?2.f*s:1.f*s;
        const auto col=ImGui::GetColorU32(design::color(active?colors.accent_hover:(hovered?colors.accent:colors.border_subtle)));
        auto* draw=ImGui::GetWindowDrawList();
        if(bottom)draw->AddRectFilled(seam_min,{seam_max.x,seam_min.y+thickness},col);
        else if(left)draw->AddRectFilled({seam_max.x-thickness,seam_min.y},seam_max,col);
        else draw->AddRectFilled(seam_min,{seam_min.x+thickness,seam_max.y},col);
        if(!blocked_ && active) {
            const auto delta=ImGui::GetIO().MouseDelta;
            if(bottom)size_.resize(extent.y-delta.y,work_height_);
            else size_.resize(extent.x+(left?delta.x:-delta.x),work_width_);
        }
        ImGui::SetCursorScreenPos({left || bottom?origin.x:origin.x+grip,origin.y+(bottom?grip:0.f)});
        return bottom?0.f:grip;
    }

public:
    static constexpr auto results="workbench.results";
    static constexpr auto jobs="workbench.jobs";
    static constexpr auto selection="workbench.selection";
    static constexpr auto activity="workbench.notifications";
    static constexpr auto container="workbench.bottom";
    static constexpr auto activity_container="workbench.activity";
    static constexpr auto focus_content_command="workbench.focusPanelContent";
    static constexpr auto editor_width_command="workbench.panelEditorWidth";
    static constexpr auto full_width_command="workbench.panelFullWidth";

    BottomPanel(rmlui_visual::ViewLayout& layout,rmlui_visual::ActionRegistry& actions,
            const rmlui_visual::Extensions& extensions,bool enabled)
        :layout_(layout),actions_(actions),extensions_(extensions),size_(layout.extent(area)),
         header_(layout,area,&actions,"panel.title",[&extensions](auto view){return extensions.action_context(view);}),enabled_(enabled) {
        layout_.add_container(activity_container,area,"Activity",{true});
        layout_.add_view({activity,area,true,"Notifications"},activity_container);
        reset();
        bind(CommandId::Header_TogglePanel,0,{{"panel.title",1,1}},
            [this]{layout_.set_collapsed(area,visible());},[this]{return visible();});
        bind(CommandId::Header_ShowResults,1,{},
            [this]{layout_.reveal(results);},[this]{return layout_.selected(layout_.area(results))==results;});
        bind(CommandId::Header_ShowJobs,2,{},
            [this]{layout_.reveal(jobs);},[this]{return selected()==jobs;});
        bind(CommandId::Header_MaximizePanel,3,{{"panel.title",1,0}},
            [this]{
                layout_.set_collapsed(area,false);
                size_.maximized=!size_.maximized;
            },[this]{return size_.maximized && visible();});
        bind_alignment(editor_width_command,"Align Panel to Editor",rmlui_visual::PanelAlignment::EditorWidth,6);
        bind_alignment(full_width_command,"Full-Width Panel",rmlui_visual::PanelAlignment::FullWidth,7);
        actions_.add({focus_content_command,"Focus panel content","View",{}, {},{{"panel.title",0,0}}},
            [this]{focus_view_=header_.content_view();},[this]{
                auto status=availability();
                status.enabled=status.enabled && !header_.content_view().empty();
                return status;
            });
    }
    BottomPanel(const BottomPanel&)=delete;
    BottomPanel& operator=(const BottomPanel&)=delete;

    void reset() {
        layout_.set_collapsed(area,true);
        size_={};
        focus_view_.clear();
    }
    void set_blocked(bool blocked) {blocked_=blocked;}
    bool visible() const {return enabled_ && !layout_.selected(area).empty();}
    bool maximized() const {return visible() && size_.maximized;}
    std::string_view selected() const {return layout_.selected(area);}
    rmlui_visual::ViewStack& stack() {return stack_;}
    const rmlui_visual::ViewStack& stack() const {return stack_;}
    ImGuiID window_id() const {return visible()?window_:0;}
    const std::optional<rmlui_visual::Rect>& bounds() const {return bounds_;}
    void invoke_view_control(std::string_view id) {
        if(blocked_ || !header_.invoke(id))return;
        if(shell_ && id==rmlui_visual::view_header_id(rmlui_visual::ViewHeaderAction::Menu,selected())) {
            header_menu_anchor_=id;
            header_menu_.request();
        } else if(shell_ && !header_menu_.active())header_.dismiss_options();
        if(!focus_view_.empty() && shell_)shell_->workbench().clear_focus();
    }
    std::optional<std::string> pick_header_control(RmlShell& shell,bool blocked,std::string& return_focus) {
        if(!header_menu_.active())return {};
        std::vector<rmlui_visual::CommandContribution> choices;
        for(const auto& item:header_.items()) {
            if(item.is_menu() || shell.workbench().bounds(item.id).width>0)continue;
            choices.push_back({item.id,item.title,{},{},item.enabled,{},item.disabled_reason});
        }
        const auto anchor=shell.workbench().bounds(header_menu_anchor_);
        auto chosen=header_menu_.draw(shell,choices,blocked || !visible() || choices.empty(),"View actions","No matches",anchor);
        if(!header_menu_.active()) {
            if(!chosen) {
                header_.dismiss_options();
                if(anchor.width>0)return_focus=header_menu_anchor_;
            }
            header_menu_anchor_.clear();
        }
        return chosen;
    }
    void show_activity() {if(enabled_ && !blocked_)layout_.reveal(activity);}

    void restore(std::string_view header,bool legacy_tables) {
        if(!enabled_)return;
        const auto view=preference(header,"panel-view");
        if(view=="jobs")layout_.prefer(jobs);
        else layout_.prefer(results);
        const auto open=preference(header,"panel-open");
        layout_.set_collapsed(area,open!="1" && !(open.empty() && legacy_tables));
        size_.maximized=preference(header,"panel-maximized")=="1";
        const auto extent=preference(header,"panel-height");
        if(!extent.empty()) {
            int height=0;
            const auto parsed=std::from_chars(extent.data(),extent.data()+extent.size(),height);
            if(parsed.ec==std::errc{} && parsed.ptr==extent.data()+extent.size() && height>=0 && height<=1000)
                size_.fraction=static_cast<float>(height)/1000.f;
        }
    }

    std::string preferences() const {
        return std::string("; qupathxx panel-open=")+(visible()?"1":"0")+"\n"+
            "; qupathxx panel-view="+(layout_.preferred(area)==jobs?"jobs":"results")+"\n"+
            "; qupathxx panel-maximized="+(size_.maximized?"1":"0")+"\n"+
            "; qupathxx panel-height="+std::to_string(static_cast<int>(std::lround(size_.fraction*1000)))+"\n";
    }

    float measure(ImVec2 origin,ImVec2 work,float scale,RmlShell* shell) {
        bounds_.reset();
        work_width_=work.x;
        work_height_=work.y;
        shell_=shell;
        if(!visible()) {
            focus_view_.clear();
            if(shell_)shell_->workbench().hide_view_header();
            return 0;
        }
        const auto& items=header_.present([this](std::string_view caption) {
            if(caption==command(CommandId::Header_TogglePanel).caption)caption="Close panel";
            if(size_.maximized && caption==command(CommandId::Header_MaximizePanel).caption)
                caption="Restore Panel";
            const std::string key(caption);
            return shell_?std::string(i18n::text(key.c_str())):key;
        },blocked_);
        header_buttons_.clear();
        if(shell_)for(const auto& item:items) {
            if(item.row>1)continue;
            if(item.is_command()) {
                using Action=rmlui_visual::ViewHeaderAction;
                const bool maximize=item.id==rmlui_visual::view_header_id(Action::Command,action_id(CommandId::Header_MaximizePanel));
                const bool close=item.id==rmlui_visual::view_header_id(Action::Command,action_id(CommandId::Header_TogglePanel));
                if(!maximize && !close)continue;
                auto& button=header_buttons_.emplace_back(item);
                button.glyph=close?"×":size_.maximized?"−":"□";
            } else {
                auto& button=header_buttons_.emplace_back(item);
                if(item.is_menu())button.glyph="…";
            }
        }
        float panel=rmlui_visual::workbench_panel_height(size_,work.y,scale);
        if(panel<=0) {
            if(shell_)shell_->workbench().hide_view_header();
            return 0;
        }
        if(layout_.panel_position()==rmlui_visual::PanelPosition::Bottom &&
                shell_ && header_.content_view().empty() && !layout_.stacked(layout_.selected_container(area))) {
            const float inset=design::spacing.sm*scale;
            const float grip=size_.maximized?0.f:6.f*scale;
            const auto height=place_header({origin.x,origin.y+work.y-panel},{work.x,panel},scale);
            panel=std::min(panel,height+grip+2*inset);
        }
        return panel;
    }

    void place(ImVec2 origin,ImVec2 extent,float scale) {
        bounds_=rmlui_visual::Rect{origin.x,origin.y,extent.x,extent.y};
        if(!shell_)return;
        header_height_=place_header(origin,extent,scale);
        if(!layout_trace)return;
        LayoutSurface surface("panel/header");
        for(const auto& item:header_buttons_) {
            const auto b=shell_->workbench().bounds(item.id);
            if(b.width<=0 || b.height<=0)continue;
            const ImRect rect{{b.x,b.y},{b.x+b.width,b.y+b.height}};
            const auto before=layout_trace->items.size();
            trace_layout(LayoutKind::TextButton,item.title.c_str(),Icon::Info,&rect);
            if(layout_trace->items.size()>before)layout_trace->items.back().command=item.id;
        }
    }

    template<class Draw>
    void draw(Draw content,bool results_collection=false,bool input_blocked=false) {
        if(!bounds_) {
            if(shell_)stack_.hide(shell_->workbench());
            return;
        }
        const auto after_dock=ImGui::GetCursorScreenPos();
        const auto box=*bounds_;
        const ImVec2 origin{box.x,box.y};
        const ImVec2 extent{box.width,box.height};
        const auto view=header_.content_view();
        const auto group=layout_.selected_container(area);
        const bool stacked=shell_ && layout_.stacked(group) && extensions_.has_view(selected());
        const bool full_collection=shell_ && (stacked || view==activity || extensions_.has_view(view));
        const bool retained_body=full_collection || (shell_ && results_collection && view==results);
        const float side_grip=draw_splitter(origin,extent);
        const float inset=design::spacing.sm*design::scale();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{inset,inset});
        ImGuiWindowFlags panel_flags=ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar;
        if(retained_body)panel_flags|=ImGuiWindowFlags_NoBackground;
        const bool drawn=ImGui::BeginChild("###Workbench Bottom Panel",
            {std::max(1.f,extent.x-side_grip),std::max(1.f,origin.y+extent.y-ImGui::GetCursorScreenPos().y)},
            ImGuiChildFlags_AlwaysUseWindowPadding,panel_flags);
        window_=ImGui::GetCurrentWindow()->ID;
        ImGui::PopStyleVar();
        if(drawn) {
            if(shell_)ImGui::Dummy({1,header_height_});
            else {
                std::optional<unsigned> line;
                for(const auto& item:header_.items()) {
                    if(line==item.row)ImGui::SameLine();
                    line=item.row;
                    ImGui::PushID(item.id.c_str());
                    ImGui::BeginDisabled(!item.enabled);
                    if(ui::Button(item.title.c_str(),{},item.selected?design::Action::Secondary:design::Action::Ghost))
                        invoke_view_control(item.id);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
            }
            if(stacked) {
                draw_extension_stack(stack_,*shell_,group,input_blocked,[&](auto view,const auto& box) {
                    const bool focus=!input_blocked && view==focus_view_;
                    content(view,focus,&box);
                    if(focus)focus_view_.clear();
                });
            } else if(const auto active=header_.content_view();!active.empty()) {
                ImGuiWindowFlags flags=ImGuiWindowFlags_NoSavedSettings;
                if(retained_body)flags|=ImGuiWindowFlags_NoBackground;
                if(full_collection)flags|=ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse;
                if(ImGui::BeginChild("##Panel body",{0,0},ImGuiChildFlags_None,flags)) {
                    const bool focus=active==focus_view_ && !input_blocked;
                    if(focus || active!=focus_view_)focus_view_.clear();
                    if(focus) {
                        const auto target=ImGui::GetCurrentWindow();
                        ImGui::FocusWindow(target,ImGuiFocusRequestFlags_UnlessBelowModal);
                        ImGui::NavInitWindow(target,false);
                        ImGui::SetNavCursorVisible(true);
                    }
                    ImGui::PushID(active.data(),active.data()+active.size());
                    content(active,focus,nullptr);
                    ImGui::PopID();
                }
                ImGui::EndChild();
            }
        }
        if(shell_ && (!drawn || !stacked))stack_.hide(shell_->workbench());
        ImGui::EndChild();
        // In editor alignment the DockSpace already consumed the full height.
        if(after_dock.y>origin.y) {
            ImGui::SetCursorScreenPos(after_dock);
            ImGui::Dummy({0.f,0.f});
        }
    }
};

}
