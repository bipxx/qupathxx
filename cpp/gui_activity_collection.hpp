#pragma once

#include "gui_bottom_panel.hpp"
#include "gui_notifications.hpp"
#include <charconv>

namespace qpx::ui {

inline void trace_collection(const RmlShell& shell,const rmlui_visual::CollectionSnapshot& snapshot,
        std::string_view mount={}) {
    if(!layout_trace)return;
    const auto observe=[&](std::string id,const char* caption,LayoutKind kind) {
        const auto bounds=shell.workbench().bounds(id);
        if(bounds.width<=0 || bounds.height<=0)return;
        const ImRect rect{{bounds.x,bounds.y},{bounds.x+bounds.width,bounds.y+bounds.height}};
        const auto before=layout_trace->items.size();
        trace_layout(kind,caption,Icon::Info,&rect);
        if(layout_trace->items.size()>before)layout_trace->items.back().command=std::move(id);
    };
    if(snapshot.rows.empty())
        observe(rmlui_visual::collection_control_id(snapshot.id,{},mount),snapshot.message.c_str(),LayoutKind::Caption);
    else {
        const auto range=shell.workbench().collection_viewport(mount);
        for(auto index=range.first;index<range.end;++index) {
            const auto& row=snapshot.rows[index];
            observe(rmlui_visual::collection_control_id(snapshot.id,row.id,mount),row.title.c_str(),LayoutKind::Row);
            if(row.expanded)
                observe(rmlui_visual::collection_disclosure_id(snapshot.id,row.id,mount),row.title.c_str(),LayoutKind::Icon);
        }
    }
}

inline bool mount_view_collection(RmlShell& shell,const std::shared_ptr<const rmlui_visual::CollectionSnapshot>& snapshot,
        bool focus,const rmlui_visual::Rect* body=nullptr) {
    const auto origin=body?ImVec2{body->x,body->y}:ImGui::GetCursorScreenPos();
    const auto available=body?ImVec2{body->width,body->height}:ImGui::GetContentRegionAvail();
    const auto clip=ImGui::GetCurrentWindow()->ClipRect;
    const ImVec2 start{std::max(origin.x,clip.Min.x),std::max(origin.y,clip.Min.y)};
    const ImVec2 end{std::min(origin.x+available.x,clip.Max.x),std::min(origin.y+available.y,clip.Max.y)};
    if(end.x<=start.x || end.y<=start.y)return false;
    const auto& mount=snapshot->id;
    shell.workbench().place_collection(snapshot,{start.x,start.y,end.x-start.x,end.y-start.y},mount);
    if(focus)shell.workbench().focus_collection(mount);
    trace_collection(shell,*snapshot,mount);
    if(!body)ImGui::Dummy(available);
    return true;
}

class ActivityCollection {
    rmlui_visual::CollectionSnapshot snapshot_;
    std::uint64_t posted_=0;
    int language_=-1;
    std::uint64_t focus_path_=0;
    std::string requested_;

    void refresh(const Notifications& notices) {
        const auto language=i18n::effective_language();
        if(posted_==notices.posted() && language_==language)return;
        snapshot_.id=BottomPanel::activity;
        snapshot_.label=i18n::text("Notifications");
        snapshot_.state=notices.size()?rmlui_visual::CollectionState::Ready:rmlui_visual::CollectionState::Empty;
        snapshot_.message=notices.size()?"":i18n::text("No notices in this session.");
        snapshot_.rows.clear();
        for(std::size_t i=0;i<notices.size();++i) {
            const auto& entry=notices.newest(i);
            snapshot_.rows.push_back({std::to_string(entry.sequence),entry.text,
                entry.time+"  "+i18n::text(Notifications::severity_key(entry.notice.severity))});
        }
        posted_=notices.posted();
        language_=language;
    }

    static std::shared_ptr<const Notifications::Entry> selected(const RmlShell& shell,const Notifications& notices) {
        const auto id=shell.workbench().collection_selection();
        if(id.empty())return {};
        std::uint64_t sequence=0;
        const auto end=id.data()+id.size();
        const auto parsed=std::from_chars(id.data(),end,sequence);
        if(parsed.ec!=std::errc{} || parsed.ptr!=end)return {};
        return notices.history_entry(sequence);
    }

public:
    void select(std::string_view sequence) {requested_=sequence;}

    bool focus_path_actions(const RmlShell& shell,const Notifications& notices) {
        const auto entry=selected(shell,notices);
        if(!entry || entry->notice.path.empty())return false;
        focus_path_=entry->sequence;
        return true;
    }

    void hide(RmlShell& shell) {
        focus_path_=0;
        shell.workbench().hide_collection();
    }

    bool draw(RmlShell& shell,Notifications& notices,bool focus) {
        const auto focus_path=std::exchange(focus_path_,0);
        const auto origin=ImGui::GetCursorScreenPos();
        const auto available=ImGui::GetContentRegionAvail();
        if(available.x<=1 || available.y<=1)return false;
        refresh(notices);
        const bool has_rows=!snapshot_.rows.empty();
        const bool columns=has_rows && available.x>=400.f*design::scale();
        const auto spacing=ImGui::GetStyle().ItemSpacing;
        const float list_width=columns?std::floor((available.x-spacing.x)*.55f):available.x;
        const float list_height=has_rows && !columns?std::max(1.f,std::floor((available.y-spacing.y)*.55f)):available.y;
        shell.workbench().place_collection(snapshot_,{origin.x,origin.y,list_width,list_height});
        if(!requested_.empty())shell.workbench().select_collection_row(std::exchange(requested_,{}),{},true);
        if(focus)shell.workbench().focus_collection();
        trace_collection(shell,snapshot_);
        ImGui::Dummy({list_width,list_height});
        const auto entry=selected(shell,notices);
        if(!entry)return true;
        if(columns)ImGui::SameLine();
        if(ImGui::GetContentRegionAvail().y<=1)return true;
        if(ImGui::BeginChild("##Notification details",{0,0},ImGuiChildFlags_None,ImGuiWindowFlags_NoSavedSettings)) {
            const auto id=shell.workbench().collection_selection();
            ImGui::PushID(id.data(),id.data()+id.size());
            const bool focus_details=focus_path==entry->sequence;
            if(focus_details) {
                ImGui::FocusWindow(ImGui::GetCurrentWindow(),ImGuiFocusRequestFlags_UnlessBelowModal);
                ImGui::SetNavCursorVisible(true);
            }
            notices.draw_activity_details(*entry,focus_details);
            ImGui::PopID();
        }
        ImGui::EndChild();
        return true;
    }
};

}
