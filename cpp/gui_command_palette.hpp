#pragma once

#include "gui_quick_pick.hpp"
#include <rmlui_visual/actions.hpp>

namespace qpx::ui {

class GuiActionPicker {
    GuiQuickPick picker_;
    std::vector<rmlui_visual::ActionTarget> targets_;

public:
    explicit GuiActionPicker(const char* popup):picker_(popup) {}
    void request(std::vector<rmlui_visual::ActionTarget> targets) {
        targets_=std::move(targets);
        picker_.request();
    }
    bool active() const {return picker_.active();}

    std::optional<rmlui_visual::ActionTarget> draw(RmlShell& shell,const rmlui_visual::ActionRegistry& actions,bool blocked,
            const char* hint="Search commands",const char* empty="No matching commands") {
        if(!picker_.active())return {};
        i18n::SurfaceTrace translation_surface("header menus");
        const auto rows=actions.present(targets_);
        std::vector<rmlui_visual::CommandContribution> commands;
        commands.reserve(rows.size());
        for(const auto& row:rows) {
            const auto& action=row.definition;
            commands.push_back({action.id,i18n::text(action.title.c_str()),i18n::text(action.category.c_str()),
                action.shortcut,row.status.enabled,action.keywords,i18n::text(row.status.disabled_reason.c_str())});
        }
        std::optional<rmlui_visual::ActionTarget> choice;
        if(const auto id=picker_.draw(shell,commands,blocked,hint,empty)) {
            const auto target=std::find_if(targets_.begin(),targets_.end(),[&](const auto& entry){return entry.id()==*id;});
            if(target!=targets_.end())choice=*target;
        }
        if(!picker_.active())targets_.clear();
        return choice;
    }
};

}
