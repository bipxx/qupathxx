#pragma once

#include "gui_header.hpp"
#include "gui_macro_recorder.hpp"
#include "gui_shell.hpp"
#include "gui_tool_catalog.hpp"
#include "gui_workflow.hpp"

#include <algorithm>

namespace qpx::ui {

struct TableExportAction {
    CommandId id;
    const char* title;
    bool measurements;
    int scope;

    bool kept_cell_run() const {return id==CommandId::Action_Export_cell_table_Ctrl_Alt_X;}
};

inline constexpr std::array table_export_actions={
    TableExportAction{CommandId::Action_Export_image_cells_Ctrl_Alt_X,"Export cells for current image",false,0},
    TableExportAction{CommandId::Action_Export_project_cells_Ctrl_Shift_X,"Export cells for project",false,1},
    TableExportAction{CommandId::Action_Export_all_kept_image_cells,"Export all kept cell runs for current image",false,2},
    TableExportAction{CommandId::Action_Export_image_Ctrl_Alt_Q,"Export measurements for current image",true,0},
    TableExportAction{CommandId::Action_Export_project_Ctrl_Shift_Q,"Export measurements for project",true,1},
    TableExportAction{CommandId::Action_Export_cell_table_Ctrl_Alt_X,"Export kept cell run for selection",false,0},
};

inline const TableExportAction* table_export_action(CommandId id) {
    for(const auto& row:table_export_actions)if(row.id==id)return &row;
    return nullptr;
}

inline CommandId results_export_command(int kind,int scope) {
    for(const auto& row:table_export_actions)
        if(!row.kept_cell_run() && row.measurements==(kind!=0) && row.scope==scope)return row.id;
    throw std::logic_error("Invalid Results export scope");
}

struct AnalysisTaskCommands {
    WorkflowTask task;
    const char* title;
    const char* menu;
    CommandId run,stop,keep,recheck;

    constexpr std::array<CommandId,4> all() const {return {run,stop,keep,recheck};}
    constexpr bool contains(CommandId id) const {return id==run || id==stop || id==keep || id==recheck;}
};

inline constexpr AnalysisTaskCommands region_commands{
    WorkflowTask::Region,"Region analysis","analyze.region",
    CommandId::Action_Analyze_region_Ctrl_M,CommandId::Action_Cancel_analysis,
    CommandId::Action_Keep_result_Ctrl_K,CommandId::Action_Recheck_saved_Ctrl_Shift_K};
inline constexpr AnalysisTaskCommands tissue_commands{
    WorkflowTask::Tissue,"Tissue","analyze.tissue",
    CommandId::Action_Detect_tissue_Ctrl_D,CommandId::Action_Cancel_tissue,
    CommandId::Action_Keep_tissue_mask_Ctrl_U,CommandId::Action_Recheck_saved_mask_Ctrl_Shift_U};
inline constexpr AnalysisTaskCommands cell_commands{
    WorkflowTask::Cells,"Cells","analyze.cells",
    CommandId::Action_Detect_cells_Ctrl_G,CommandId::Action_Cancel_cells_Ctrl_Alt_G,
    CommandId::Action_Keep_cell_run_Ctrl_Shift_C,CommandId::Action_Recheck_cells_Ctrl_Alt_C};
inline constexpr std::array analysis_tasks={&region_commands,&tissue_commands,&cell_commands};
inline constexpr auto selection_analysis_actions="analysis.selection";
inline constexpr std::array stain_commands={CommandId::Action_Estimate_stains_F3,
    CommandId::Action_Cancel_estimate_Ctrl_F3,CommandId::Action_Use_estimated_stains_Shift_F3};
inline constexpr std::array tissue_publication_commands={CommandId::Action_Trace_contours_Ctrl_J,
    CommandId::Action_Add_annotations_Ctrl_Shift_J};
inline constexpr std::array cell_publication_commands={CommandId::Action_Add_cells_Ctrl_Shift_G,
    CommandId::Action_Add_kept_cells};

inline WorkflowTask publication_task(CommandId id) {
    return std::find(tissue_publication_commands.begin(),tissue_publication_commands.end(),id)
        !=tissue_publication_commands.end()?WorkflowTask::Tissue:WorkflowTask::Cells;
}

class GuiWorkbenchActions {
public:
    struct CommandHandlers {
        std::function<void(CommandId)> invoke;
        std::function<rmlui_visual::ActionStatus(CommandId)> status;
    };
    struct AnalysisHandlers {
        std::function<void(CommandId,const rmlui_visual::ActionContext&)> invoke;
        std::function<rmlui_visual::ActionStatus(CommandId,const rmlui_visual::ActionContext&)> status;
    };
    struct Frame {
        ToolContext tools;
        HeaderDispatch header;
        std::function<rmlui_visual::ActionStatus(HeaderCommand)> header_status;
        std::function<void(WorkflowTask)> focus_task;
        CommandHandlers project,viewer,exchange;
        AnalysisHandlers analysis;
        CommandHandlers stains,publication;
    };
private:
    const Frame* frame_=nullptr;
    GuiMacroRecorder owned_recorder_;
    GuiMacroRecorder* recorder_ = &owned_recorder_;
    rmlui_visual::ActionRegistry* actions_ = nullptr;

    void bind_macro_actions() {
        enum class Control { Start, Stop, Clear, Validate, Run };
        struct Entry { Control control; const char* id; const char* title; };
        constexpr Entry entries[] = {
            {Control::Start, "workbench.macro.start", "Start Macro Recording"},
            {Control::Stop, "workbench.macro.stop", "Stop Macro Recording"},
            {Control::Clear, "workbench.macro.clear", "Clear Recorded Macro"},
            {Control::Validate, "workbench.macro.validate", "Validate Recorded Macro"},
            {Control::Run, "workbench.macro.run", "Run Recorded Macro"}
        };
        int order = 0;
        for (const auto& entry : entries) {
            actions_->add({entry.id,entry.title,"Analyze",{}, {},{{"palette",5,order++}}},
                [this,control=entry.control] {
                    switch (control) {
                    case Control::Start: recorder_->start(); break;
                    case Control::Stop: recorder_->stop(); break;
                    case Control::Clear: recorder_->clear(); break;
                    case Control::Validate: recorder_->validate(*actions_); break;
                    case Control::Run: recorder_->replay(*actions_); break;
                    }
                }, [this,control=entry.control] {
                    const bool recording = recorder_->recording();
                    const char* reason = nullptr;
                    if (!frame_) reason = "Open the workbench to use macro controls.";
                    else if (frame_->tools.blocked) reason = "Finish the current dialog first.";
                    else if (recorder_->replaying()) reason = "A macro is already running.";
                    else {
                        switch (control) {
                        case Control::Start:
                            if (recording) reason = "Macro recording is already active.";
                            break;
                        case Control::Stop:
                            if (!recording) reason = "Macro recording is stopped.";
                            break;
                        case Control::Clear:
                            if (recorder_->step_count() == 0) reason = "Record a macro first.";
                            break;
                        case Control::Validate:
                        case Control::Run:
                            if (recording) reason = "Stop macro recording first.";
                            else if (recorder_->step_count() == 0) reason = "Record a macro first.";
                            break;
                        }
                    }
                    return rmlui_visual::ActionStatus{true,!reason,control == Control::Start && recording,reason ? reason : ""};
                });
        }
    }

public:
    GuiWorkbenchActions(const GuiWorkbenchActions&)=delete;
    GuiWorkbenchActions& operator=(const GuiWorkbenchActions&)=delete;

    GuiWorkbenchActions(rmlui_visual::ActionRegistry& actions,const ToolLauncher& tools,
            GuiMacroRecorder* external_recorder = nullptr) : actions_(&actions) {
        set_macro_recorder(external_recorder);
        bind_header_actions(actions,[this](HeaderCommand id) {
            frame_->header(id);
            recorder_->record_command(command_id(id), {}, {}, "Header");
        },[this](HeaderCommand id) {
            return frame_?frame_->header_status(id):rmlui_visual::ActionStatus{false,false,false,{}};
        });
        tools.contribute(actions,[this]{return frame_?frame_->tools:ToolContext{false,false,false,true};});
        using Id=CommandId;
        const auto bind=[&](Id id,const char* category,CommandHandlers Frame::* owner,
                std::vector<rmlui_visual::ActionPlacement> placements,const char* title=nullptr,bool show_shortcut=true) {
            const auto& info=command(id);
            actions.add({info.legacy_id,title?title:info.caption,category,"","",std::move(placements)},
                [this,id,owner,category] {
                    (frame_->*owner).invoke(id);
                    recorder_->record_command(id, {}, {}, category);
                },
                [this,id,owner] {
                    if(!frame_)return rmlui_visual::ActionStatus{false,false,false,{}};
                    return (frame_->*owner).status(id);
                },[id,show_shortcut]{return show_shortcut?std::string(command_chord(id)):std::string{};});
        };
        const auto palette=[](Id id,int group) {
            return std::vector<rmlui_visual::ActionPlacement>{{"palette",group,static_cast<int>(id)}};
        };
        for(const auto id:{Id::Key_NewProject,Id::Key_RelinkImage,Id::Key_RemoveImage,Id::Key_NextImage,
                Id::Key_PreviousImage,Id::Project_Settings,Id::Project_RefreshCatalog})
            bind(id,"Project",&Frame::project,palette(id,1));
        for(const auto id:{Id::Key_Recover,Id::Key_ReviewCheckpoint,Id::Key_FindRecoveries,
                Id::Key_Autosave,Id::Key_StopRecoveryMaintenance})
            bind(id,"Recovery",&Frame::project,palette(id,1));
        for(const auto id:{Id::Project_SubmitOpen,Id::Project_SubmitSaveAs,Id::Project_SubmitAdd,
                Id::Project_SubmitRelink,Id::Project_RefreshReview})
            bind(id,"Project",&Frame::project,{});
        for(std::size_t i=0;i<shell_command_count;++i) {
            const auto id=static_cast<ShellCommand>(i);
            if(shell_action(id)==command_id(id))
                bind(command_id(id),"View",&Frame::viewer,id>=ShellCommand::Select && id<=ShellCommand::Hole?
                    palette(command_id(id),2):std::vector<rmlui_visual::ActionPlacement>{});
        }
        for(const auto id:{Id::Key_PasteCurrentPlane,Id::Viewer_ResetDisplay,Id::Viewer_ShowAnnotations,Id::Viewer_ShowAllObjects})
            bind(id,"View",&Frame::viewer,palette(id,2));
        for(const auto id:{Id::Action_Import_GeoJSON_F7,Id::Action_Export_GeoJSON_F6,Id::Action_Export_object_measurements_csv}) {
            auto placements=palette(id,3);
            placements.push_back({"file.exchange",0,static_cast<int>(id)});
            bind(id,"Annotations",&Frame::exchange,std::move(placements));
        }
        for(std::size_t i=0;i<table_export_actions.size();++i) {
            const auto& row=table_export_actions[i];
            const int order=static_cast<int>(i);
            const bool context_shortcut=!row.measurements && row.scope==0;
            bind(row.id,"Results",&Frame::exchange,{{"palette",4,order},{"file.exchange",1,order}},row.title,!context_shortcut);
        }
        bind(Id::Action_Cancel_table_Ctrl_Alt_Shift_X,"Jobs",&Frame::exchange,
            palette(Id::Action_Cancel_table_Ctrl_Alt_Shift_X,4),"Cancel cell table export");
        bind(Id::Action_Export_linked_result,"Results",&Frame::exchange,
            palette(Id::Action_Export_linked_result,4),"Export kept result");
        bind(Id::Action_Cancel_export_Ctrl_Alt_Shift_Q,"Jobs",&Frame::exchange,
            palette(Id::Action_Cancel_export_Ctrl_Alt_Shift_Q,4),"Cancel measurement export");
        for(std::size_t i=0;i<analysis_tasks.size();++i) {
            const auto* commands=analysis_tasks[i];
            int order=0;
            for(const auto id:commands->all()) {
                const bool region_run=id==region_commands.run;
                auto placements=palette(id,3);
                if(region_run) {
                    placements.front().order=0;
                    placements.push_back({"analyze.run",0,0});
                } else placements.push_back({commands->menu,0,order++});
                if(id==commands->run)placements.push_back({selection_analysis_actions,0,static_cast<int>(i)});
                const auto& info=command(id);
                actions.add_contextual({info.legacy_id,info.caption,region_run?"Analyze":commands->title,"",
                        region_run?"region roi preview stain intensity":"",std::move(placements)},
                    [this,id,region_run,commands](const auto& context) {
                        frame_->analysis.invoke(id,context);
                        recorder_->record_command(id, context, {}, region_run ? "Analyze" : commands->title);
                    },
                    [this,id](const auto& context) {
                        return frame_?frame_->analysis.status(id,context):rmlui_visual::ActionStatus{false,false,false,{}};
                    },[id]{return std::string(command_chord(id));});
            }
        }
        const auto bind_task_tools=[&](const auto& ids,const char* title,const char* surface,CommandHandlers Frame::* owner) {
            for(std::size_t i=0;i<ids.size();++i) {
                const auto id=ids[i];
                bind(id,title,owner,{{"palette",3,static_cast<int>(id)},{surface,1,static_cast<int>(i)}});
            }
        };
        bind_task_tools(stain_commands,"Stain estimation","analyze.stains",&Frame::stains);
        bind_task_tools(tissue_publication_commands,tissue_commands.title,tissue_commands.menu,&Frame::publication);
        bind_task_tools(cell_publication_commands,cell_commands.title,cell_commands.menu,&Frame::publication);
        constexpr std::array keywords={"object measurements properties","roi region analysis",
            "tissue segmentation threshold mask","cell detection nuclei segmentation",
            "result tables export csv","analysis tools","source files relink fingerprint"};
        static_assert(keywords.size()==workflow_task_keys.size());
        for(std::size_t i=0;i<workflow_task_keys.size();++i) {
            const auto task=static_cast<WorkflowTask>(i);
            actions.add({workflow_action_id(task),task==WorkflowTask::Tables?"Export tables":workflow_task_labels[i],"Analyze","",keywords[i],
                    {{"analyze.workflow",0,static_cast<int>(i)},{"palette",2,static_cast<int>(i)}}},
                [this,i,task] {
                    frame_->focus_task(task);
                    recorder_->record(workflow_action_id(task), {}, {{"task", std::string(workflow_task_keys[i])}}, "Analyze");
                },[this] {
                    if(!frame_)return rmlui_visual::ActionStatus{false,false,false,{}};
                    return rmlui_visual::ActionStatus{true,!frame_->tools.blocked,false,
                        frame_->tools.blocked?"Finish the current dialog first.":""};
                });
        }
        bind_macro_actions();
    }

    GuiMacroRecorder& macro_recorder() { return *recorder_; }
    const GuiMacroRecorder& macro_recorder() const { return *recorder_; }
    void set_macro_recorder(GuiMacroRecorder* external) { recorder_ = external ? external : &owned_recorder_; }

    // All callbacks execute on the drawing thread. The frame owns the currently
    // active document, selection and dispatch targets and expires before they do.
    class Scope {
        GuiWorkbenchActions& owner_;
    public:
        Scope(GuiWorkbenchActions& owner,const Frame& frame):owner_(owner) {owner_.frame_=&frame;}
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
        ~Scope() {owner_.frame_=nullptr;}
    };
};

}
