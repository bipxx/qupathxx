#pragma once

#include "gui_activity_collection.hpp"
#include "gui_jobs.hpp"
#include <cmath>
#include <cstdio>

namespace qpx::ui {

class JobView {
    static constexpr auto mount=BottomPanel::jobs;
    std::string requested_;

public:
    void select(std::string_view id) {requested_=id;}

    static const JobRow* status_job(const std::vector<JobRow>& rows,std::string_view current) {
        const auto failed=std::find_if(rows.begin(),rows.end(),[](const JobRow& row){return row.progress.failed;});
        if(failed!=rows.end())return &*failed;
        const auto active=std::find_if(rows.begin(),rows.end(),[](const JobRow& row){return row.progress.active;});
        if(active!=rows.end())return &*active;
        if(const auto* selected=find_job(rows,current))return selected;
        return rows.empty()?nullptr:&rows.front();
    }

    void draw(RmlShell& shell,const std::vector<JobRow>& rows,bool focus,bool blocked,rmlui_visual::ActionRegistry& actions,
            GuiAccessibility& accessibility) {
        using namespace rmlui_visual;
        const auto origin=ImGui::GetCursorScreenPos();
        const auto available=ImGui::GetContentRegionAvail();
        if(available.x<1 || available.y<1)return;
        const auto batch=action_id(CommandId::Tool_Batch);
        CollectionSnapshot snapshot{mount,i18n::text("Jobs"),rows.empty()?CollectionState::Empty:CollectionState::Ready};
        snapshot.scope=mount;
        if(rows.empty()) {
            snapshot.message=i18n::text("No jobs in this session.");
            const auto offer=actions.status(batch);
            if(offer.visible)snapshot.empty_action=CollectionEmptyAction{std::string(batch),
                i18n::text(command(CommandId::Tool_Batch).caption),offer.enabled && !blocked};
        } else for(const bool active:{true,false})for(const auto& row:rows) {
            const auto& progress=row.progress;
            if(progress.active!=active)continue;
            auto detail=progress.status;
            if(!progress.phase.empty())detail+=" / "+progress.phase;
            if(progress.total && progress.count) {
                char count[256]{};
                std::snprintf(count,sizeof(count),i18n::text(progress.count),
                    static_cast<unsigned long long>(progress.completed),static_cast<unsigned long long>(progress.total));
                detail+=" · ";
                detail+=count;
            }
            auto& entry=snapshot.rows.emplace_back(CollectionRow{row.key(),i18n::text(row.title),std::move(detail)});
            if(progress.active) {
                entry.progress=CollectionProgress{progress.completed,progress.total};
                if(progress.total>0) {
                    const auto pct=static_cast<int>(std::lround(100.0*std::clamp(double(progress.completed)/double(progress.total),0.0,1.0)));
                    entry.badge=std::to_string(pct)+"%";
                }
            }
        }

        const auto spacing=ImGui::GetStyle().ItemSpacing;
        const bool columns=!rows.empty() && available.x>=360.f*design::scale();
        const float width=columns?std::floor((available.x-spacing.x)*.36f):available.x;
        const float height=rows.empty() || columns?available.y:
            std::min(available.y*.48f,88.f*design::scale());
        if(width<1 || height<1)return;
        shell.workbench().place_collection(snapshot,{origin.x,origin.y,width,height},mount);
        if(!requested_.empty())shell.workbench().select_collection_row(std::exchange(requested_,{}),mount,true);
        if(focus)shell.workbench().focus_collection(mount);
        if(const auto event=shell.workbench().take_collection_interaction(mount);event && !blocked &&
                event->action==CollectionAction::ActivateEmpty && event->scope==snapshot.scope && snapshot.empty_action &&
                snapshot.empty_action->enabled && event->row==batch)actions.invoke(batch);
        trace_collection(shell,snapshot,mount);
        if(layout_trace && snapshot.empty_action) {
            const auto box=shell.workbench().bounds(collection_empty_action_id(mount,mount));
            if(box.width>0 && box.height>0) {
                const ImRect bounds{{box.x,box.y},{box.x+box.width,box.y+box.height}};
                const auto before=layout_trace->items.size();
                trace_layout(LayoutKind::TextButton,snapshot.empty_action->label.c_str(),Icon::Info,&bounds);
                if(layout_trace->items.size()>before)layout_trace->items.back().command=batch;
            }
        }
        ImGui::Dummy({width,height});
        const auto* selected=find_job(rows,shell.workbench().collection_selection(mount));
        if(!selected)return;
        if(columns)ImGui::SameLine();
        if(ImGui::GetContentRegionAvail().y<=1)return;
        if(ImGui::BeginChild("##Job details",{0,0},ImGuiChildFlags_None,ImGuiWindowFlags_NoSavedSettings))
            draw_job(*selected,blocked,&accessibility);
        ImGui::EndChild();
    }
};

inline void trace_status_bar(const RmlShell& shell,const rmlui_visual::StatusBarSnapshot& snapshot) {
    if(!layout_trace)return;
    i18n::SurfaceTrace surface("status/Workbench");
    for(const auto& item:snapshot.items) {
        const auto bounds=shell.workbench().bounds(rmlui_visual::status_control_id(item.id));
        if(bounds.width<=0 || bounds.height<=0)continue;
        const ImRect box{{bounds.x,bounds.y},{bounds.x+bounds.width,bounds.y+bounds.height}};
        const auto before=layout_trace->items.size();
        trace_layout(item.action?LayoutKind::TextButton:LayoutKind::Caption,item.label.c_str(),Icon::Info,&box);
        if(item.action && layout_trace->items.size()>before)
            layout_trace->items.back().command=item.id=="jobs"?action_id(CommandId::Header_ShowJobs):
                (item.id=="activity"?std::string("Activity"):item.id);
    }
}

}
