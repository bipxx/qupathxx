#pragma once

#include "gui_layout.hpp"
#include <cstdint>
#include <utility>

namespace qpx::ui {

struct CollectionFilterEdit {bool changed=false,accepted=false;};

template<std::size_t Size>
CollectionFilterEdit collection_filter(const char* label,const char* hint,char (&text)[Size]) {
    CollectionFilterEdit result;
    const bool has_text=text[0]!='\0';
    const auto input_id=field_input_id(label);
    result.accepted=field_with_actions(label,has_text?1:0,[&](const char* id) {
        const bool accepted=input_value_with_hint(id,hint,text,Size,
            ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_EscapeClearsAll);
        result.changed=ImGui::IsItemEdited();
        return accepted;
    },[&](ActionRow& row) {
        if(!has_text)return;
        row.next();
        if(IconButton("Clear",Icon::Close)) {
            text[0]='\0';
            result.changed=true;
            if(auto* input=ImGui::GetInputTextState(input_id))input->ReloadUserBufAndMoveToEnd();
        }
    });
    return result;
}

inline bool collection_menu_key() {
    const auto& io=ImGui::GetIO();
    return !io.KeyCtrl && !io.KeyAlt && !io.KeySuper &&
        (ImGui::IsKeyPressed(ImGuiKey_Menu,false) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10,false)));
}

inline bool collection_menu_on_item() {
    return (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ||
        (ImGui::IsItemFocused() && !ImGui::GetIO().WantTextInput && collection_menu_key());
}

class CollectionRowMenu {
    const char* popup_;
    std::uint64_t scope_=0,row_=0;
    ImRect bounds_;
    bool requested_=false;

public:
    explicit CollectionRowMenu(const char* popup):popup_(popup) {}

    void request(std::uint64_t scope,std::uint64_t row,const ImRect& bounds) {
        if(!row || bounds.GetWidth()<=0 || bounds.GetHeight()<=0)return;
        scope_=scope;
        row_=row;
        bounds_=bounds;
        requested_=true;
    }

    void request_for_item(std::uint64_t scope,std::uint64_t row) {
        request(scope,row,{ImGui::GetItemRectMin(),ImGui::GetItemRectMax()});
    }

    bool open_for(std::uint64_t scope,std::uint64_t row) const {
        return row_==row && scope_==scope;
    }

    template<class Draw>
    std::uint64_t draw(std::uint64_t scope,bool blocked,Draw&& draw_items) {
        if(!row_)return 0;
        const bool eligible=!blocked && scope==scope_;
        if(std::exchange(requested_,false) && eligible) {
            const bool above=bounds_.GetCenter().y>ImGui::GetMainViewport()->GetCenter().y;
            ImGui::SetNextWindowPos({bounds_.Min.x,above?bounds_.Min.y:bounds_.Max.y},
                ImGuiCond_Appearing,{0,above?1.f:0.f});
            ImGui::OpenPopup(popup_);
        }
        if(BeginPopupMenu(popup_)) {
            LayoutSurface surface(popup_);
            if(!eligible || !draw_items(row_))ClosePopupMenu();
            ImGui::EndPopup();
        }
        if(ImGui::IsPopupOpen(popup_))return 0;
        const auto closed=std::exchange(row_,0);
        return eligible?closed:0;
    }
};

}
