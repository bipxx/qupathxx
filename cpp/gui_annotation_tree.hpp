#pragma once

#include "gui_activity_collection.hpp"
#include "gui_collection_controls.hpp"
#include "gui_tool_scope.hpp"
#include "selection_ranges.hpp"

namespace qpx::ui {

inline constexpr auto annotation_tree_mount="annotations";

inline void select_object_row(ObjectSelection& selection,const std::vector<std::uint64_t>& order,
        std::uint64_t& anchor,std::uint64_t id,bool shift,bool ctrl) {
    if(shift) {
        detail::select_ordered_range(selection,order,anchor,id,ctrl);
        if(std::find(order.begin(),order.end(),anchor)==order.end())anchor=id;
    } else {
        if(ctrl)selection.toggle(id);
        else selection.replace({id});
        anchor=id;
    }
}

class AnnotationTree {
    rmlui_visual::CollectionTree tree_{annotation_tree_mount,true};
    std::weak_ptr<const char> owner_;
    std::uint64_t workspace_scope_=0;
    std::string scope_;
    std::uint64_t document_revision_=~0ULL,visibility_revision_=~0ULL;
    int language_=-1;
    bool annotations_only_=false;
    std::shared_ptr<const rmlui_visual::CollectionSnapshot> snapshot_;
    std::vector<std::uint64_t> order_, sorted_;

    static std::uint64_t object_id(std::string_view row) {
        if(row.empty())return 0;
        std::uint64_t out=0;
        const auto end=row.data()+row.size();
        const auto parsed=std::from_chars(row.data(),end,out);
        return parsed.ec==std::errc{} && parsed.ptr==end?out:0;
    }

    bool project() {
        const auto next=tree_.snapshot(filter,i18n::text("Objects"),
            i18n::text("No objects. Draw an annotation to fill this list."),i18n::text("No matches"),true,scope_);
        if(snapshot_==next)return false;
        snapshot_=next;
        order_.clear();
        order_.reserve(snapshot_->rows.size());
        for(const auto& row:snapshot_->rows)order_.push_back(object_id(row.id));
        sorted_=order_;
        std::sort(sorted_.begin(),sorted_.end());
        return true;
    }

public:
    char filter[256]{};

    bool refresh(const Document& document,const std::vector<std::uint64_t>& eligible,bool annotations_only) {
        const auto owner=detail::tool_document_identity(document);
        const bool changed_owner=owner_.owner_before(owner) || owner.owner_before(owner_);
        const auto language=i18n::effective_language();
        if(changed_owner || document_revision_!=document.revision() ||
                visibility_revision_!=document.object_visibility_revision() || annotations_only_!=annotations_only ||
                language_!=language) {
            if(changed_owner) {
                tree_=rmlui_visual::CollectionTree(annotation_tree_mount,true);
                scope_=std::to_string(++workspace_scope_);
            }
            std::vector<rmlui_visual::CollectionRow> rows;
            rows.reserve(eligible.size());
            const auto& objects=document.objects();
            const auto& classes=document.classes();
            for(const auto id:eligible) {
                const auto& object=objects.at(id);
                auto parent=object.parent_id;
                while(parent && !std::binary_search(eligible.begin(),eligible.end(),parent))
                    parent=objects.at(parent).parent_id;
                const auto* kind=i18n::text(object.kind==ObjectKind::Cell?"Cell":
                    object.kind==ObjectKind::Detection?"Detection":"Annotation");
                auto detail=object.class_name.empty()?std::string(kind):object.class_name+" / "+kind;
                const auto entry=classes.find(object.class_name);
                const auto color=object.color_rgb().value_or(entry==classes.end()?0x41e1be:entry->second.color);
                rmlui_visual::CollectionRow row{std::to_string(id),object.name,std::move(detail),
                    parent?std::to_string(parent):std::string{}};
                row.color=color;
                rows.push_back(std::move(row));
            }
            tree_.replace(std::move(rows));
            owner_=owner;
            document_revision_=document.revision();
            visibility_revision_=document.object_visibility_revision();
            annotations_only_=annotations_only;
            language_=language;
        }
        return project();
    }

    const std::vector<std::uint64_t>& displayed_ids() const {return sorted_;}
    bool filtering() const {return snapshot_ && snapshot_->filtering;}
    std::uint64_t scope() const {return workspace_scope_;}
    bool contains(std::uint64_t id) const {return std::binary_search(sorted_.begin(),sorted_.end(),id);}

    void draw(RmlShell& shell,ImVec2& offset,ImVec2& extent,ObjectSelection& selection,
            std::uint64_t& anchor,bool focus,CollectionRowMenu& menu) {
        const auto at=ImGui::GetCursorScreenPos(), available=ImGui::GetContentRegionAvail();
        const auto clip=ImGui::GetCurrentWindow()->ClipRect;
        offset={std::max(at.x,clip.Min.x),std::max(at.y,clip.Min.y)};
        extent={std::min(at.x+available.x,clip.Max.x)-offset.x,std::min(at.y+available.y,clip.Max.y)-offset.y};
        if(extent.x<=0 || extent.y<=0)return;

        const ShellRect box{offset.x,offset.y,extent.x,extent.y};
        shell.workbench().place_collection(snapshot_,box,annotation_tree_mount);
        if(const auto action=shell.workbench().take_collection_interaction(annotation_tree_mount)) {
            const auto id=object_id(action->row);
            if(contains(id)) {
                ImGui::FocusWindow(ImGui::GetCurrentWindow(),ImGuiFocusRequestFlags_UnlessBelowModal);
                if(action->action==rmlui_visual::CollectionAction::Select)
                    select_object_row(selection,order_,anchor,id,action->shift,action->ctrl);
                else if(action->action==rmlui_visual::CollectionAction::ToggleBranch && tree_.toggle(action->row)) {
                    project();
                    shell.workbench().place_collection(snapshot_,box,annotation_tree_mount);
                } else if(action->action==rmlui_visual::CollectionAction::ShowActions && action->scope==scope_) {
                    const auto bounds=shell.workbench().bounds(rmlui_visual::collection_control_id(
                        annotation_tree_mount,action->row,annotation_tree_mount));
                    menu.request(scope(),id,{{bounds.x,bounds.y},{bounds.x+bounds.width,bounds.y+bounds.height}});
                }
            }
        }
        shell.workbench().select_collection_rows(selection.primary()?std::to_string(selection.primary()):std::string{},
            [&](std::string_view row){return selection.contains(object_id(row));},annotation_tree_mount);
        if(focus)shell.workbench().focus_collection(annotation_tree_mount);
        trace_collection(shell,*snapshot_,annotation_tree_mount);
        ImGui::Dummy(available);
        if(ImGui::IsItemHovered())
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY,ImHashStr("RmlUi Annotations scroll"));
    }

    void draw_native(ImVec2& offset,ImVec2& extent,ObjectSelection& selection,std::uint64_t& anchor,
            bool focus,bool blocked,CollectionRowMenu& menu) {
        offset=ImGui::GetCursorScreenPos();
        extent=ImGui::GetContentRegionAvail();
        if(order_.empty()) {DataTextWrapped("%s",snapshot_->message.c_str());return;}
        int index=-1;
        if(focus) {
            const auto selected=std::find(order_.begin(),order_.end(),selection.primary());
            index=selected==order_.end()?0:static_cast<int>(selected-order_.begin());
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(order_.size()));
        if(index>=0)clipper.IncludeItemByIndex(index);
        auto& io=ImGui::GetIO();
        std::string toggle;
        while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            const auto& row=snapshot_->rows[i];
            const auto id=order_[i];
            if(i==index)ImGui::SetKeyboardFocusHere();
            const auto label="###Object/"+row.id;
            const auto line=ImGui::GetTextLineHeight();
            const bool picked=Selectable(label.c_str(),selection.contains(id),0,{0,line});
            const ImRect bounds{ImGui::GetItemRectMin(),ImGui::GetItemRectMax()};
            const float x=bounds.Min.x+std::min(row.depth*line*.6f,bounds.GetWidth()*.4f);
            const ImVec2 disclosure{x,bounds.Min.y};
            if(i==index)ImGui::SetScrollHereY();
            if(!blocked && collection_menu_on_item())menu.request(scope(),id,bounds);
            const bool branch=row.expanded.has_value() && !filtering();
            const bool hit_branch=branch && ImGui::IsItemHovered() && ImGui::IsMouseReleased(0) &&
                io.MousePos.x>=x && io.MousePos.x<x+line;
            if(!blocked && hit_branch && picked)toggle=row.id;
            else if(picked && !blocked)select_object_row(selection,order_,anchor,id,io.KeyShift,io.KeyCtrl);
            if(branch && !blocked && ImGui::IsItemFocused() && !io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper) {
                if(ImGui::IsKeyPressed(*row.expanded?ImGuiKey_LeftArrow:ImGuiKey_RightArrow,false))toggle=row.id;
            }
            if(row.expanded)draw_icon(*row.expanded?Icon::ChevronDown:Icon::ChevronRight,
                disclosure,{x+line,bounds.Max.y},ImGui::GetColorU32(ImGuiCol_Text));
            const auto color=row.color.value_or(0x41e1be);
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddRectFilled({x+line,bounds.Min.y+line*.3f},{x+line*1.4f,bounds.Min.y+line*.7f},
                IM_COL32((color>>16)&255,(color>>8)&255,color&255,255));
            draw->PushClipRect({x+line*1.7f,bounds.Min.y},bounds.Max,true);
            draw->AddText({x+line*1.7f,bounds.Min.y},ImGui::GetColorU32(ImGuiCol_Text),row.title.c_str());
            draw->PopClipRect();
            if(ImGui::IsItemHovered() && ImGui::BeginTooltip()) {
                DataText(row.title.c_str());
                DataTextWrapped("%s",row.detail.c_str());
                ImGui::EndTooltip();
            }
            if(layout_trace)trace_layout_command(rmlui_visual::collection_control_id(
                annotation_tree_mount,row.id,annotation_tree_mount).c_str());
        }
        if(!toggle.empty() && tree_.toggle(toggle))project();
    }
};

}
