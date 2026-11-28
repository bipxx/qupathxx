#pragma once

#include "gui_milestone4_refusal_checks.hpp"

namespace workbench_job_checks {
inline void batch(const std::filesystem::path& directory,bool cancel) {
    const std::string name=cancel?"batch-cancel":"batch-failure";
    auto project=refusal_checks::batch_fixture(cancel?1000:2);
    const auto source=directory/(name+".qpxproj");
    const auto output=directory/(name+"-output");
    project->save_new(source.u8string());
    const auto saved=read(source);
    auto settings=options(directory,name,"project","region",2);
    if(!cancel)settings.width=760;
    settings.settle_tiles=false;
    settings.batch_output_directory=output.u8string();
    auto batch_options=std::make_shared<ProjectBatchOptions>();
    if(!cancel)batch_options->materialize_budget=1;
    settings.batch_options=std::move(batch_options);
    settings.inputs={key(4,GuiInputKind::RunBatchKey),key(6,GuiInputKind::NextImageKey)};

    dispatch_checks::TraceScope observed;
    struct LayoutScope {
        ui::LayoutTrace trace;
        ui::LayoutTrace* previous=std::exchange(ui::layout_trace,&trace);
        bool names=std::exchange(ui::i18n::observe_surface_names,true);
        ~LayoutScope(){ui::layout_trace=previous;ui::i18n::observe_surface_names=names;}
    } layout;
    const auto item=[&](std::string_view surface,std::string_view caption) -> const ui::LayoutItem* {
        const auto& items=layout.trace.items;
        const auto match=std::find_if(items.begin(),items.end(),[&](const auto& entry) {
            return entry.surface==surface && entry.caption==caption;
        });
        return match==items.end()?nullptr:&*match;
    };
    constexpr auto status="status/Workbench",jobs="panel/Jobs",activity="panel/Notifications";
    const auto* terminal=cancel?"Cancelled":"Work failed";
    std::optional<ImVec2> click;
    bool down=false;
    int frame=0;
    const auto start=std::chrono::steady_clock::now();
    observed.workflow.trace.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!number) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        refusal_checks::limit(start,name);
        if(click) {
            io.AddMousePosEvent(click->x,click->y);
            down=!down;
            io.AddMouseButtonEvent(0,down);
            if(!down)click.reset();
        }
    };
    enum class Step {CloseTool, ShowJobs, JobRow, Terminal, OpenTask, ShowActivity, Dismiss, Done};
    auto step=Step::CloseTool;
    observed.trace.after_frame=[&](const auto&,const auto&) {
        if(click)return;
        const auto* tool=ImGui::FindWindowByName(ui::tool_window_label(ui::ToolId::Batch));
        const auto shown=tool && tool->Active;
        switch(step) {
        case Step::CloseTool:
            if(frame<8 || !shown)return;
            check(tool->HasCloseButton && !tool->DockNode,"Batch replay needs a floating task with a close control");
            click=ImVec2{tool->TitleBarRect().Max.x-ImGui::GetStyle().FramePadding.x-ImGui::GetFontSize()*.5f,
                tool->TitleBarRect().GetCenter().y};
            step=Step::ShowJobs;
            break;
        case Step::ShowJobs:
            if(shown || (!cancel && observed.trace.batch_busy))return;
            {
                const auto* button=item(status,cancel?"Jobs (1)":"Jobs");
                if(!button || button->command!="ShowJobs" || button->rect.GetWidth()<=0 ||
                        button->rect.Max.x>ImGui::GetIO().DisplaySize.x) {
                    std::string controls;
                    for(const auto& entry:layout.trace.items)if(entry.surface==status)
                        controls+=" / "+entry.caption+" "+entry.command+" "+std::to_string(entry.rect.GetWidth());
                    check(false,"Closed Panel did not expose the readable Jobs action"+controls);
                }
                check(!item(jobs,"Batch analysis"),"Jobs was open before its status action");
                click=button->rect.GetCenter();
            }
            step=Step::JobRow;
            break;
        case Step::JobRow:
            if(!item(jobs,"Batch analysis"))return;
            if(!item(jobs,"Source: "+project->path()) || !item(jobs,"Output: "+output.u8string())) {
                std::string details;
                for(const auto& entry:layout.trace.items)if(entry.surface==jobs)details+=" / "+entry.caption;
                check(false,"Jobs lost the submitted Batch source or output in the selected job details"+details);
            }
            if(cancel) {
                const auto* stop=item(jobs,"Cancel");
                check(observed.trace.batch_busy && stop,"Closing the Batch tool lost its live Cancel");
                click=stop->rect.GetCenter();
            }
            step=Step::Terminal;
            break;
        case Step::Terminal:
            if(observed.trace.batch_busy)return;
            {
                const auto* open=item(jobs,"Open task");
                check(item(status,"Jobs") && !item(status,"Jobs (1)") && item(jobs,terminal) &&
                    !item(jobs,"Cancel") && open,"Terminal Batch row lost its state, retained a count, or hid Open task");
                if(!cancel) {
                    const auto* alert=item(status,"Error");
                    const auto* dirty=item(status,"Unsaved project");
                    check(alert && alert->command=="Activity" && dirty &&
                        dirty->rect.GetWidth()+1>=ImGui::CalcTextSize("Unsaved project").x &&
                        !item(status,"Copy path") && !item(status,"Open folder") &&
                        item(jobs,"batch image exceeds materialization budget"),
                        "Failure or dirty state was hidden by status-bar actions at 200%");
                }
                click=open->rect.GetCenter();
            }
            step=Step::OpenTask;
            break;
        case Step::OpenTask: {
            const auto* focused=ImGui::GetCurrentContext()->NavWindow;
            if(!shown || !focused || focused->RootWindow!=tool)return;
            if(cancel) {step=Step::Done;observed.trace.end_session=true;break;}
            click=ImVec2{tool->TitleBarRect().Max.x-ImGui::GetStyle().FramePadding.x-ImGui::GetFontSize()*.5f,
                tool->TitleBarRect().GetCenter().y};
            step=Step::ShowActivity;
            break;
        }
        case Step::ShowActivity:
            if(!shown) {
                const auto* alert=item(status,"Error");
                check(alert,"Opening the original Batch task cleared its error");
                click=alert->rect.GetCenter();
                step=Step::Dismiss;
            }
            break;
        case Step::Dismiss:
            if(const auto* dismiss=item(activity,"Dismiss error")) {
                check(std::any_of(layout.trace.items.begin(),layout.trace.items.end(),[&](const auto& entry) {
                    return entry.surface==activity && entry.caption.find("batch image exceeds materialization budget")!=std::string::npos;
                }),
                    "Alert did not reveal the native Batch failure");
                click=dismiss->rect.GetCenter();
                step=Step::Done;
            }
            break;
        case Step::Done:
            check(item(status,"Activity") && !item(status,"Error"),"Dismissing an error did not clear the alert");
            observed.trace.end_session=true;
            break;
        }
    };
    const auto result=run_project_gui(project,100000,"",settings);
    check(step==Step::Done && result.replay_complete && result.image_switches==1 && result.active_image==2 &&
        result.batch_state==(cancel?"cancelled":"failed") && result.batch_result &&
        result.batch_result->source_identity==project->identity() && read(source)==saved,
        "Jobs did not finish the original Batch after switching slides, or source bytes changed");
    std::cout<<name<<": 200% status-to-exact-Job, captured source/output, terminal state and original task passed\n";
}

inline void run(const std::filesystem::path& directory,const std::string& part) {
    if(part=="all" || part=="cancel")batch(directory,true);
    if(part=="all" || part=="failure")batch(directory,false);
}
}
