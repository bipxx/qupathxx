#pragma once

#include "gui_workflow_ui.hpp"
#include <rmlui_visual/actions.hpp>

namespace qpx::ui {

inline std::string_view action_id(CommandId id) {return command(id).legacy_id;}

inline void add_command_action(rmlui_visual::ActionRegistry& actions,CommandId id,
        const char* category,const char* keywords,std::vector<rmlui_visual::ActionPlacement> placements,
        std::function<void()> invoke,std::function<rmlui_visual::ActionStatus()> status) {
    const auto& info=command(id);
    actions.add({info.legacy_id,info.caption,category,"",keywords,std::move(placements)},
        std::move(invoke),std::move(status),[id]{return std::string(command_chord(id));});
}

inline Availability action_availability(const rmlui_visual::ActionStatus& status) {
    return {status.visible && status.enabled,status.disabled_reason.empty()?nullptr:status.disabled_reason.c_str()};
}

inline bool action_shortcut(const rmlui_visual::ActionRegistry& actions,CommandId shortcut,CommandId target) {
    return chord_pressed(shortcut,frame_commands()) && actions.invoke(action_id(target));
}
inline bool action_shortcut(const rmlui_visual::ActionRegistry& actions,CommandId id) {return action_shortcut(actions,id,id);}

inline bool action_menu_item(const rmlui_visual::ActionPresentation& action,const char* label=nullptr) {
    const auto& row=action.definition;
    const bool pressed=MenuItem(label?label:row.title.c_str(),row.shortcut.c_str(),action.status.checked,action.status.enabled);
    trace_layout_command(row.id.c_str());
    WorkflowTooltip(row.title.c_str(),nullptr,action_availability(action.status));
    return pressed;
}

inline void action_workflow_button(const rmlui_visual::ActionRegistry& actions,CommandId id,
        design::Action role=design::Action::Secondary,bool inline_reason=false,const rmlui_visual::ActionContext& context={}) {
    const auto& info=command(id);
    const auto status=actions.status(info.legacy_id,context);
    if(!status.visible)return;
    const auto availability=action_availability(status);
    if(workflow_action_button(info.legacy_id,command_label(id),info.caption,command_chord(id),role,availability))
        actions.invoke(info.legacy_id,context);
    if(inline_reason)WorkflowReason(info.legacy_id,availability);
}

inline void action_workflow_icon(const rmlui_visual::ActionRegistry& actions,CommandId id,Icon icon) {
    const auto status=actions.status(action_id(id));
    if(status.visible && workflow_icon_button(id,icon,action_availability(status)))actions.invoke(action_id(id));
}

}
