#pragma once

#include "gui_quick_pick.hpp"
#include "gui_workspace.hpp"

namespace qpx::ui {

class GuiViewPlacement {
    GuiQuickPick picker_{"##Workspace view placement"};
    std::string view_;
    bool reset_=false;

public:
    bool active() const {return picker_.active();}

    void request(bool reset) {
        view_.clear();
        reset_=reset;
        picker_.request();
    }

    bool draw(RmlShell& shell,GuiWorkspace& workspace,bool blocked) {
        if(!picker_.active())return false;
        i18n::SurfaceTrace translation_surface("header menus");
        std::vector<rmlui_visual::CommandContribution> items;
        const auto& layout=workspace.view_layout();
        if(view_.empty()) {
            for(const auto view:layout.available_views()) {
                const auto title=layout.view_title(view);
                if(reset_ || GuiWorkspace::legacy_pane(view) || !layout.view_destinations(view).empty())
                    items.push_back({view,i18n::text(title.data()),{},{},true,title});
            }
            const auto selected=picker_.draw(shell,items,blocked,"Choose a view","No matches");
            if(!selected)return false;
            view_=*selected;
            if(reset_) {
                if(const auto* pane=GuiWorkspace::legacy_pane(view_))return workspace.reset_view_location(pane);
                return workspace.reset_workbench_view(view_);
            }
            picker_.request();
            return false;
        }

        const auto* pane=GuiWorkspace::legacy_pane(view_);
        if(!pane) {
            for(const auto container:layout.view_destinations(view_)) {
                const auto title=GuiWorkspace::destination_title(container,layout);
                items.push_back({container,i18n::text(title.data()),{},{},true,title});
            }
            const auto selected=picker_.draw(shell,items,blocked,"Choose a location","No matches");
            return selected && workspace.place_workbench_view({view_,*selected,{}});
        }

        for(const auto placement:GuiWorkspace::placements) {
            const auto* name=GuiWorkspace::placement_caption(placement);
            items.push_back({name,i18n::text(name),{},{},workspace.can_place(pane,placement),name});
        }
        const auto selected=picker_.draw(shell,items,blocked,"Choose a location","No matches");
        if(!selected)return false;
        for(const auto placement:GuiWorkspace::placements)
            if(*selected==GuiWorkspace::placement_caption(placement))return workspace.move_view(pane,placement);
        return false;
    }
};

}
