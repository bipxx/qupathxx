#pragma once

#include "gui_import_picker.hpp"
#include "gui_quick_pick.hpp"
#include "qupathxx/core.hpp"
#include <rmlui_visual/extension_manager.hpp>
#include <rmlui_visual/extensions.hpp>
#include <rmlui_visual/view_stack.hpp>
#include <cstdlib>
#include <filesystem>
#include <memory>

namespace qpx::ui {

template<class Draw>
void draw_extension_stack(rmlui_visual::ViewStack& stack,RmlShell& shell,std::string_view group,
        bool blocked,Draw draw) {
    stack.select_container(shell.workbench(),group);
    const auto start=ImGui::GetCursorScreenPos(),available=ImGui::GetContentRegionAvail();
    const auto clip=ImGui::GetCurrentWindow()->ClipRect;
    const auto x=std::max(start.x,clip.Min.x),y=std::max(start.y,clip.Min.y);
    const rmlui_visual::Rect bounds{x,y,std::min(start.x+available.x,clip.Max.x)-x,
        std::min(start.y+available.y,clip.Max.y)-y};
    for(const auto& section:stack.present(shell.workbench(),bounds,design::scale(),{},blocked))
        if(section.body.width>0 && section.body.height>0)draw(section.view,section.body);
}

inline std::filesystem::path ui_extension_directory() {
#ifdef _WIN32
    wchar_t* value=nullptr;std::size_t length=0;
    const auto error=_wdupenv_s(&value,&length,L"QUPATHXX_UI_EXTENSIONS_DIR");
    const std::unique_ptr<wchar_t,decltype(&std::free)> owned(value,&std::free);
    if(!error && value && *value)return std::filesystem::path(value);
#else
    if(const auto* value=std::getenv("QUPATHXX_UI_EXTENSIONS_DIR");value && *value)
        return std::filesystem::u8path(value);
#endif
    const auto profile=default_workspace_layout_path();
    return profile.empty()?std::filesystem::path{}:std::filesystem::u8path(profile).parent_path()/"ui-extensions";
}

class GuiExtensionManager {
    static constexpr auto popup_="##Manage UI extensions";
    rmlui_visual::ExtensionManager manager_;
    std::unique_ptr<detail::GuiImportPicker> picker_;
    bool requested_=false;
    std::string folder_;

    void choose_manifest() {
        auto start=folder_;
        std::error_code error;
        const auto directory=ui_extension_directory();
        if(start.empty() && std::filesystem::is_directory(directory,error))start=directory.u8string();
        picker_=std::make_unique<detail::GuiImportPicker>();
        picker_->open(start,{".json"},detail::PickerMode::OpenFile);
    }

public:
    void request() {requested_=true;}

    void draw(RmlShell& shell,const rmlui_visual::Extensions& extensions,bool blocked) {
        if(picker_) {
            if(const auto path=picker_->draw()) {
                auto manifest=std::filesystem::u8path(*path);
                folder_=manifest.parent_path().u8string();
                manager_.queue_install(std::move(manifest));
            }
            if(!picker_->active()) {picker_.reset();requested_=true;}
            return;
        }
        const bool opening=!blocked && !shell.workbench().quick_pick_open() && std::exchange(requested_,false);
        if(opening) {
            manager_.open(shell.workbench());
            ImGui::OpenPopup(popup_);
        }
        if(!manager_.active())return;
        if(!ImGui::IsPopupOpen(popup_)) {manager_.close(shell.workbench());return;}
        auto popup=GuiQuickPick::centered_bounds();
        const auto translate=[](std::string_view label) {return std::string(i18n::text(std::string(label).c_str()));};
        popup.height=manager_.present(shell.workbench(),{popup.x,popup.y,popup.width,popup.height},extensions,translate);
        if(!GuiQuickPick::begin_popup(popup_,popup))return;
        if(blocked)manager_.close(shell.workbench());
        else if(opening)ImGui::GetIO().InputQueueCharacters.resize(0);
        else {
            GuiQuickPick::input(shell,false,true);
            manager_.dispatch(shell.workbench());
        }
        if(manager_.active()) {
            GuiQuickPick::observe(shell,manager_.rows(),manager_.prompt().c_str(),false,"ui extension management",nullptr,&manager_.header());
            GuiQuickPick::render(shell);
        } else ui::ClosePopupMenu();
        ImGui::EndPopup();
        if(manager_.take_install_request())choose_manifest();
    }

    std::optional<rmlui_visual::ExtensionChange> apply(rmlui_visual::Extensions& extensions) {
        if(!extensions.can_manage())return {};
        return manager_.apply(extensions);
    }
};

class GuiExtensionRowActions {
    GuiQuickPick picker_{"##Extension row actions"};
    std::optional<rmlui_visual::ExtensionRowContext> row_;

public:
    void capture(const rmlui_visual::Extensions& extensions,std::string_view view,
            const rmlui_visual::CollectionInteraction& interaction) {
        if(auto target=extensions.capture_row(view,interaction)) {
            row_=std::move(target);
            picker_.request();
        }
    }

    bool draw(RmlShell& shell,const rmlui_visual::Extensions& extensions,bool blocked) {
        if(!picker_.active() || !row_)return false;
        const auto commands=extensions.row_actions(*row_);
        std::vector<rmlui_visual::CommandContribution> items;
        items.reserve(commands.size());
        for(const auto& action:commands) {
            const auto& definition=action.definition;
            items.push_back({definition.id,definition.title,row_->title(),definition.shortcut,
                action.status.enabled,definition.keywords,action.status.disabled_reason});
        }
        const auto id=picker_.draw(shell,items,blocked,"Search commands","No matching commands");
        const bool invoked=id && extensions.invoke_row(*id,*row_);
        if(!picker_.active())row_.reset();
        return invoked;
    }
};

}
