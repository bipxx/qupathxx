#pragma once

#include "gui_components.hpp"
#include "gui_result_state.hpp"
#include "gui_workflow_ui.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace qpx::ui {

struct JobProgress {
    std::string status,phase,source,output,error;
    const char* count=nullptr;
    std::uint64_t completed=0,total=0;
    bool active=false,cancelling=false;
    bool failed=false;
    std::uint64_t generation=0;
};

inline JobProgress run_job_progress(std::string_view state,bool active,std::uint64_t generation) {
    JobProgress progress;
    const auto parsed=parse_run_state(state);
    if(parsed!=RunState::Idle || active)progress.status=caption(parsed==RunState::Idle?RunState::Running:parsed,state);
    progress.active=active;
    progress.cancelling=parsed==RunState::Cancelling;
    progress.failed=parsed==RunState::Failed || parsed==RunState::Partial;
    progress.generation=generation;
    return progress;
}

struct JobAction {
    const char* label=nullptr;
    std::function<void()> invoke;
    bool enabled=true;
    std::string reason;
};

// A frame borrows the actions of its live controllers. The Jobs view never
// owns the worker, and changing workbench views does not retire its origin.
struct JobRow {
    const char* id;
    const char* title;
    JobProgress progress;
    std::array<JobAction,3> actions{};
    std::function<void()> detail;

    std::string key() const {return std::string(id)+"/"+std::to_string(progress.generation);}
};

inline std::size_t active_job_count(const std::vector<JobRow>& rows) {
    return std::count_if(rows.begin(),rows.end(),[](const JobRow& row){return row.progress.active;});
}

inline const JobRow* find_job(const std::vector<JobRow>& rows,std::string_view key) {
    const auto row=std::find_if(rows.begin(),rows.end(),[&](const JobRow& item){return item.key()==key;});
    return row==rows.end()?nullptr:&*row;
}

inline void draw_job(const JobRow& row,bool blocked,GuiAccessibility* accessibility=nullptr) {
    const auto& progress=row.progress;
    LayoutRegion region(row.id);
    ImGui::PushID(row.id);
    PaneTitle(row.title);
    for(const auto& action:row.actions) {
        if(!action.invoke)continue;
        const auto width=ImGui::CalcTextSize(i18n::text(action.label)).x+2*ImGui::GetStyle().FramePadding.x;
        if(ImGui::GetItemRectMax().x+ImGui::GetStyle().ItemSpacing.x+width<=ImGui::GetCurrentWindow()->WorkRect.Max.x)
            ImGui::SameLine();
        const auto available=blocked?WorkflowBlocked():Availability{action.enabled,action.reason.empty()?nullptr:action.reason.c_str()};
        ImGui::BeginDisabled(!available.enabled);
        if(SmallButton(action.label))action.invoke();
        WorkflowTooltip(action.label,nullptr,available);
        ImGui::EndDisabled();
    }
    const Tone status_tone=progress.failed?Tone::Error:progress.cancelling?Tone::Warning:progress.active?Tone::Accent:Tone::Success;
    if(!progress.status.empty())StatusPill(progress.status,status_tone);
    if(!progress.phase.empty()) {
        if(!progress.status.empty())ImGui::SameLine();
        Badge(progress.phase,Tone::Neutral);
    }
    std::string count_text;
    if(progress.total && progress.count) {
        char count[256]{};
        std::snprintf(count,sizeof(count),i18n::text(progress.count),
            static_cast<unsigned long long>(progress.completed),static_cast<unsigned long long>(progress.total));
        count_text=count;
    }
    if(progress.active) {
        const float fraction=progress.total>0
            ?std::clamp(static_cast<float>(progress.completed)/static_cast<float>(progress.total),0.f,1.f)
            :-1.f;
        const std::string pct=progress.total>0
            ?std::to_string(static_cast<int>(std::lround(100.f*fraction)))+"%"
            :std::string{};
        InlineProgress("job-progress",count_text.empty()?std::string_view(progress.status):std::string_view(count_text),fraction,pct);
    } else if(!count_text.empty()) DataTextWrapped("%s",count_text.c_str());
    if(accessibility && *accessibility) {
        using Role=GuiAccessibility::Role;
        const bool measured=progress.total && progress.completed<=progress.total;
        auto name=std::string(i18n::text(row.title))+" · "+progress.status;
        if(!progress.phase.empty())name+=" · "+progress.phase;
        if(auto* node=accessibility->item(std::string("host/jobs/")+row.id+"/progress",{},name,
                measured?Role::ProgressBar:Role::Text,true,false,false)) {
            node->live=true;
            if(measured)node->range=rmlui_visual::AccessibleRange{
                static_cast<double>(progress.completed),static_cast<double>(progress.total)};
        }
    }
    if(!progress.source.empty())PropertyRow("job-source",i18n::text("Source"),progress.source,true,true);
    if(row.detail)row.detail();
    if(!progress.error.empty()) {
        CalloutBanner("job-error",Tone::Error,{},progress.error);
        if(accessibility && *accessibility)
            if(auto* node=accessibility->item(std::string("host/jobs/")+row.id+"/error",{},progress.error,
                    GuiAccessibility::Role::Text,true,false,false))node->live=true;
    }
    if(!progress.output.empty())PropertyRow("job-output",i18n::text("Output"),progress.output,true,true);
    Separator();
    ImGui::PopID();
}

}
