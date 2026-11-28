#pragma once

#include "gui_layout.hpp"
#include "gui_shell.hpp"
#include <rmlui_visual/workbench.hpp>
#include <utility>

namespace qpx::ui {

class GuiQuickPick {
    using Item=rmlui_visual::CommandContribution;
    using Key=rmlui_visual::QuickPickKey;
    const char* popup_;
    bool requested_=false,shown_=false;

public:
    static void input(RmlShell& shell,bool menu,bool tab_navigation=false,bool multiple=false) {
        constexpr std::pair<ImGuiKey,Key> keys[]={
            {ImGuiKey_LeftArrow,Key::Left},{ImGuiKey_RightArrow,Key::Right},
            {ImGuiKey_Home,Key::Home},{ImGuiKey_End,Key::End},
            {ImGuiKey_Backspace,Key::Backspace},{ImGuiKey_Delete,Key::Delete},
            {ImGuiKey_A,Key::A},{ImGuiKey_C,Key::C},{ImGuiKey_V,Key::V},{ImGuiKey_X,Key::X},
            {ImGuiKey_UpArrow,Key::Up},{ImGuiKey_DownArrow,Key::Down},
            {ImGuiKey_Enter,Key::Accept},{ImGuiKey_KeypadEnter,Key::Accept},{ImGuiKey_Escape,Key::Dismiss},
            {ImGuiKey_Tab,Key::Tab}
        };
        auto& io=ImGui::GetIO();
        const bool shortcut=io.ConfigMacOSXBehaviors?io.KeySuper:io.KeyCtrl;
        const bool hovered=ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        rmlui_visual::QuickPickInput events;
        events.pointer={io.MousePos.x,io.MousePos.y,hovered?io.MouseWheel:0.f,
            hovered && ImGui::IsMouseClicked(0),ImGui::IsMouseReleased(0)};
        events.pointer.ctrl=shortcut;
        events.pointer.shift=io.KeyShift;
        events.alt=io.KeyAlt;
        const bool toggle=multiple && shortcut && ImGui::IsKeyPressed(ImGuiKey_Space,false);
        std::u32string text;
        for(const auto codepoint:io.InputQueueCharacters)text.push_back(static_cast<char32_t>(codepoint));
        io.InputQueueCharacters.resize(0);
        events.text=text;
        for(const auto& [key,action]:keys) {
            const bool clipboard=action==Key::A || action==Key::C || action==Key::V || action==Key::X;
            if(action==Key::Tab && !menu && !tab_navigation && !multiple)continue;
            const bool repeat=action!=Key::Accept && action!=Key::Dismiss && action!=Key::Tab && !clipboard;
            if((!clipboard || shortcut) && ImGui::IsKeyPressed(key,repeat))events.keys.push_back(menu && action==Key::Tab?Key::Dismiss:action);
        }
        if(toggle)events.keys.push_back(Key::ToggleSelection);
        if(menu && ImGui::IsKeyPressed(ImGuiKey_Space,false))events.keys.push_back(Key::Accept);
        shell.workbench().input_quick_pick(events);
    }

    static void observe(RmlShell& shell,const std::vector<Item>& items,const char* hint,bool menu,const char* surface_name=nullptr,
            const char* selection_action=nullptr,const rmlui_visual::QuickPickHeader* header=nullptr) {
        if(!layout_trace)return;
        LayoutSurface surface(surface_name?surface_name:menu?"view menu":"quick pick");
        const auto record=[&](std::string_view id,const std::string& caption,LayoutKind kind,
                rmlui_visual::QuickPickPart part=rmlui_visual::QuickPickPart::Row) {
            const auto box=shell.workbench().quick_pick_bounds(id,part);
            if(box.width<=0 || box.height<=0)return;
            const ImRect bounds{{box.x,box.y},{box.x+box.width,box.y+box.height}};
            const auto before=layout_trace->items.size();
            trace_layout(kind,caption.c_str(),Icon::Info,&bounds);
            if(layout_trace->items.size()>before)layout_trace->items.back().command=id;
        };
        if(header) {
            for(const auto& control:header->controls)record(control.id,control.label,LayoutKind::TextButton);
            record(":message",header->message,LayoutKind::Caption);
        }
        if(!menu)record({},hint,LayoutKind::Input);
        if(selection_action)record("quick-pick-submit",selection_action,LayoutKind::TextButton,rmlui_visual::QuickPickPart::AcceptSelection);
        for(const auto& item:items) {
            record(item.id,std::string(item.title),LayoutKind::TextButton);
            if(!item.disabled_reason.empty() || (surface_name && !item.detail.empty()))
                record(item.id,std::string(item.disabled_reason.empty()?item.detail:item.disabled_reason),LayoutKind::Caption,rmlui_visual::QuickPickPart::Reason);
            if(!item.shortcut.empty()) {
                LayoutSurface shortcut("quick pick shortcut");
                record(item.id,std::string(item.shortcut),LayoutKind::Caption,rmlui_visual::QuickPickPart::Shortcut);
            }
        }
    }

    static void render(RmlShell& shell) {
        if(const auto caret=shell.workbench().quick_pick_caret()) {
            auto& ime=ImGui::GetCurrentContext()->PlatformImeData;
            ime.WantVisible=true;
            ime.WantTextInput=true;
            ime.InputPos={caret->x,caret->y};
            ime.InputLineHeight=caret->height;
            ime.ViewportId=ImGui::GetMainViewport()->ID;
        }
        auto* draw=ImGui::GetWindowDrawList();
        draw->AddCallback([](const ImDrawList*,const ImDrawCmd* command) {
            const auto& io=ImGui::GetIO();
            static_cast<RmlShell*>(command->UserCallbackData)->workbench().render_quick_pick(
                static_cast<int>(io.DisplaySize.x*io.DisplayFramebufferScale.x),
                static_cast<int>(io.DisplaySize.y*io.DisplayFramebufferScale.y));
        },&shell);
        draw->AddCallback(ImDrawCallback_ResetRenderState,nullptr);
    }

    static ShellRect centered_bounds() {
        const auto* viewport=ImGui::GetMainViewport();
        const auto scale=design::scale();
        const auto margin=design::spacing.md*scale;
        const auto width=std::min(620*scale,std::max(1.f,viewport->WorkSize.x-2*margin));
        return {viewport->WorkPos.x+(viewport->WorkSize.x-width)*.5f,viewport->WorkPos.y+viewport->WorkSize.y*.08f,
            width,std::max(1.f,viewport->WorkSize.y*.64f)};
    }

    static bool begin_popup(const char* id,const ShellRect& popup) {
        ImGui::SetNextWindowPos({popup.x,popup.y});
        ImGui::SetNextWindowSize({std::max(1.f,popup.width),std::max(1.f,popup.height)});
        return ui::BeginPopupMenu(id,ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoBackground|
            ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoNavInputs);
    }

    explicit GuiQuickPick(const char* popup):popup_(popup) {}
    void request() {requested_=true;}
    bool active() const {return requested_ || shown_;}

    std::optional<std::string> draw(RmlShell& shell,const std::vector<Item>& items,bool blocked,const char* hint,const char* empty,
            std::optional<ShellRect> anchor={},bool fuzzy=false) {
        auto result=draw_result(shell,items,blocked,hint,empty,anchor,fuzzy);
        if(result && !result->id.empty())return std::move(result->id);
        return {};
    }

    std::optional<rmlui_visual::QuickPickResult> draw_result(RmlShell& shell,const std::vector<Item>& items,bool blocked,
            const char* hint,const char* empty,std::optional<ShellRect> anchor,bool fuzzy,const char* selection_action=nullptr) {
        using Presentation=rmlui_visual::QuickPickPresentation;
        const bool menu=anchor.has_value();
        const bool multiple=selection_action && !menu;
        blocked=blocked || (menu && (anchor->width<=0 || anchor->height<=0));
        const bool opening=std::exchange(requested_,false) && !blocked && !shell.workbench().quick_pick_open();
        if(opening) {
            const auto presentation=menu?Presentation::Menu:fuzzy?Presentation::Search:Presentation::Picker;
            shell.workbench().open_quick_pick({i18n::text(hint),i18n::text(empty),presentation,
                multiple?std::string_view(i18n::text(selection_action)):std::string_view{}});
            ImGui::OpenPopup(popup_);
            shown_=true;
        }
        if(!shown_)return {};
        if(!ImGui::IsPopupOpen(popup_)) {
            shell.workbench().close_quick_pick();
            shown_=false;
            return {};
        }
        const auto* viewport=ImGui::GetMainViewport();
        const auto scale=design::scale();
        const auto margin=design::spacing.md*scale;
        const auto width=std::max(1.f,viewport->WorkSize.x-2*margin);
        ShellRect popup;
        if(menu) {
            const ShellRect limits{viewport->WorkPos.x+margin,viewport->WorkPos.y+margin,
                width,std::max(1.f,viewport->WorkSize.y-2*margin)};
            if(!blocked)popup=shell.workbench().place_view_menu(items,*anchor,limits);
        } else {
            popup=centered_bounds();
            popup.height=shell.workbench().place_quick_pick(items,popup);
        }
        if(!begin_popup(popup_,popup))return {};
        auto result=std::optional<rmlui_visual::QuickPickResult>{};
        if(blocked)result=rmlui_visual::QuickPickResult{};
        else if(opening)ImGui::GetIO().InputQueueCharacters.resize(0);
        else {
            input(shell,menu,false,multiple);
            result=shell.workbench().take_quick_pick_result();
        }
        if(result) {
            shell.workbench().close_quick_pick();
            ui::ClosePopupMenu();
            shown_=false;
        } else {
            observe(shell,items,i18n::text(hint),menu,nullptr,multiple?i18n::text(selection_action):nullptr);
            render(shell);
        }
        ImGui::EndPopup();
        return result;
    }
};

}
