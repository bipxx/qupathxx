#pragma once

#include "gui_shell.hpp"
#include <imgui_internal.h>
#include <algorithm>
#include <cstring>

namespace qpx::ui {

// The native widgets still own their behavior and geometry. Expose the item
// just submitted to ImGui and consume requests at that same command boundary.
class GuiAccessibility {
    inline static thread_local GuiAccessibility* current_=nullptr;
    RmlShell* shell_ = nullptr;
    bool blocked_ = false;
    rmlui_visual::AccessibilityFrame frame_;
    std::vector<rmlui_visual::AccessibilityRequest> requests_;
    GuiAccessibility* previous_=nullptr;
    const ImGuiWindow* dialog_window_=nullptr;
    std::string dialog_;
    std::uint64_t field_owner_=0;

    static rmlui_visual::Rect bounds(const ImRect& r) {
        return {r.Min.x, r.Min.y, r.GetWidth(), r.GetHeight()};
    }

    bool foreground_dialog() const {
        if(!dialog_window_ || ImGui::GetTopMostPopupModal()!=dialog_window_)return false;
        const auto& open=ImGui::GetCurrentContext()->OpenPopupStack;
        return !open.empty() && open.back().Window==dialog_window_;
    }

    std::string widget_id() const {
        return dialog_+"/"+std::to_string(ImGui::GetItemID())+"/"+std::to_string(field_owner_);
    }

    static std::string name(const char* caption) {
        std::string text(caption);
        const auto hidden=text.find("##");
        if(hidden==0)text.erase(0,text.find_first_not_of('#'));
        else if(hidden!=std::string::npos)text.resize(hidden);
        return i18n::text(text.c_str());
    }

    bool admitted(std::string_view id) const {
        if(!shell_ || id.empty())return false;
        if(dialog_window_)return foreground_dialog() && id.substr(0,dialog_.size())==dialog_;
        return !blocked_ && !frame_.modal && !shell_->workbench().quick_pick_open() &&
            !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId);
    }

    void begin_dialog(const char* title,std::string_view context,std::uint64_t owner) {
        dialog_window_=ImGui::GetCurrentWindow();
        const auto& opening=ImGui::GetCurrentContext()->BeginPopupStack.back();
        dialog_="host/dialog/"+std::to_string(opening.PopupId)+"/"+
            std::to_string(opening.OpenFrameCount)+"/"+std::to_string(owner);
        frame_.controls.clear();
        frame_.modal=true;
        frame_.focused=dialog_;
        auto& root=frame_.controls.emplace_back(dialog_,"",name(title),Role::Dialog,bounds(dialog_window_->Rect()));
        root.help=context;
    }

public:
    using Action = rmlui_visual::AccessibleAction;
    using Role = rmlui_visual::AccessibleRole;

    ~GuiAccessibility(){if(current_==this)current_=previous_;}

    class DialogScope {
        GuiAccessibility* observer_=nullptr;
        const ImGuiWindow* window_=nullptr;
    public:
        DialogScope(const char* title,std::string_view context,bool foreground,std::uint64_t owner) {
            if(foreground && current_) {
                observer_=current_;
                window_=ImGui::GetCurrentWindow();
                observer_->begin_dialog(title,context,owner);
            }
        }
        ~DialogScope() {
            if(observer_ && observer_->dialog_window_==window_)observer_->dialog_window_=nullptr;
        }
    };

    class FieldOwnerScope {
        GuiAccessibility* observer_=form();
        std::uint64_t previous_=0;
    public:
        explicit FieldOwnerScope(std::uint64_t owner) {
            if(observer_)previous_=std::exchange(observer_->field_owner_,owner);
        }
        ~FieldOwnerScope(){if(observer_)observer_->field_owner_=previous_;}
    };

    static GuiAccessibility* form() {return current_ && current_->dialog_window_?current_:nullptr;}

    void begin(RmlShell& shell, bool blocked) {
        if (!shell.workbench().accessibility_observed()) return;
        shell_ = &shell;
        blocked_ = blocked;
        requests_ = shell.workbench().take_accessibility_requests();
        previous_=std::exchange(current_,this);
    }

    explicit operator bool() const { return shell_ && (dialog_window_ || (!frame_.modal && !shell_->workbench().quick_pick_open())); }

    bool take(std::string_view id, Action action) {
        if (!admitted(id)) return false;
        const auto found = std::find_if(requests_.begin(), requests_.end(), [&](const auto& request) {
            return request.id == id && request.action == action;
        });
        if (found == requests_.end()) return false;
        found->id.clear();
        return true;
    }

    bool group(std::string_view id, std::string_view name, Role role) {
        if (!*this || ImGui::GetCurrentWindow()->SkipItems) return false;
        const auto box = ImGui::GetCurrentWindow()->ClipRect;
        if (box.GetWidth() <= 0 || box.GetHeight() <= 0) return false;
        frame_.controls.emplace_back(std::string(id), "", std::string(name), role, bounds(box)).enabled = !blocked_;
        return true;
    }

    void focus_item() {
        shell_->workbench().clear_focus();
        auto* window=ImGui::GetCurrentWindow();
        ImGui::FocusWindow(window,ImGuiFocusRequestFlags_UnlessBelowModal);
        ImGui::SetFocusID(ImGui::GetItemID(),window);
        ImGui::SetNavCursorVisible(true);
    }

    rmlui_visual::AccessibleControl* item(std::string_view id, std::string_view parent, std::string_view name,
            Role role, bool enabled, bool focusable = true, bool invokable = true) {
        if (!*this || id.empty() || ImGui::GetCurrentWindow()->SkipItems || !ImGui::IsItemVisible()) return nullptr;
        ImRect box{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        box.ClipWith(ImGui::GetCurrentWindow()->ClipRect);
        if (box.GetWidth() <= 0 || box.GetHeight() <= 0) return nullptr;
        auto& item = frame_.controls.emplace_back(std::string(id), std::string(parent), std::string(name), role, bounds(box));
        item.enabled = enabled && (dialog_window_?foreground_dialog():!blocked_);
        item.focusable = focusable && item.enabled;
        item.invokable = invokable;
        if (item.focusable && take(id, Action::Focus)) {
            focus_item();
            if(role==Role::Edit) {
                ImGui::ActivateItemByID(ImGui::GetItemID());
                ImGui::GetCurrentContext()->NavNextActivateFlags=ImGuiActivateFlags_PreferInput;
            }
        }
        if (item.focusable && ImGui::IsItemFocused()) frame_.focused = item.id;
        return &item;
    }

    bool button(const char* caption) {
        const auto id=widget_id();
        const bool enabled=(ImGui::GetCurrentContext()->LastItemData.ItemFlags&ImGuiItemFlags_Disabled)==0;
        const auto* control=item(id,dialog_,name(caption),Role::Button,enabled);
        return control && control->enabled && take(id,Action::Invoke);
    }

    bool host_button(std::string_view id,const char* caption) {
        const bool enabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)==0;
        const auto* control=item(id,{},name(caption),Role::Button,enabled);
        if(!control || !control->enabled || !take(id,Action::Invoke))return false;
        focus_item();
        return true;
    }

    rmlui_visual::AccessibleControl* checkbox(const char* caption,bool& value,bool& changed) {
        const auto id=widget_id();
        const bool enabled=(ImGui::GetItemFlags()&ImGuiItemFlags_Disabled)==0;
        auto* control=item(id,dialog_,name(caption),Role::CheckBox,enabled,true,false);
        if(control)while(control->enabled && take(id,Action::Toggle)) {value=!value;changed=true;}
        return control;
    }

    std::string tab_list(const char* caption) {
        const auto& bar=*ImGui::GetCurrentTabBar();
        const auto id=dialog_+"/tabs/"+std::to_string(bar.ID);
        frame_.controls.emplace_back(id,dialog_,name(caption),Role::TabList,bounds(bar.BarRect));
        return id;
    }

    bool edit(const char* caption,char* buffer,std::size_t capacity,bool multiline,ImGuiInputTextFlags flags=0,
            const char* accessible_name=nullptr) {
        const auto id=widget_id();
        const bool enabled=(ImGui::GetCurrentContext()->LastItemData.ItemFlags&ImGuiItemFlags_Disabled)==0;
        auto* control=item(id,dialog_,accessible_name?std::string(accessible_name):name(caption),Role::Edit,enabled,true,false);
        if(!control)return false;
        constexpr auto filtered=ImGuiInputTextFlags_ReadOnly|ImGuiInputTextFlags_CharsDecimal|
            ImGuiInputTextFlags_CharsHexadecimal|ImGuiInputTextFlags_CharsScientific|
            ImGuiInputTextFlags_CharsUppercase|ImGuiInputTextFlags_CharsNoBlank|
            ImGuiInputTextFlags_CallbackCharFilter|ImGuiInputTextFlags_CallbackResize|ImGuiInputTextFlags_CallbackEdit;
        control->read_only=(flags&filtered)!=0;
        control->multiline=multiline;
        control->edit_bytes=capacity?capacity-1:0;
        bool changed=false;
        if(control->enabled && !control->read_only && admitted(id)) {
            const auto request=std::find_if(requests_.rbegin(),requests_.rend(),[&](const auto& candidate) {
                return candidate.id==id && candidate.action==Action::SetValue;
            });
            if(request!=requests_.rend() && request->value.size()<capacity && request->value!=buffer) {
                std::memcpy(buffer,request->value.c_str(),request->value.size()+1);
                if(auto* active=ImGui::GetInputTextState(ImGui::GetItemID()))active->ReloadUserBufAndMoveToEnd();
                changed=true;
            }
        }
        control->value=buffer;
        return changed;
    }

    void validation(std::string_view message) {
        if(auto* status=item(dialog_+"/validation",dialog_,message,Role::Text,true,false,false))status->live=true;
    }

    void publish(bool retained_dialog=false) {
        if (shell_) shell_->workbench().publish_accessibility(retained_dialog?rmlui_visual::AccessibilityFrame{}:std::move(frame_));
    }
};

}
