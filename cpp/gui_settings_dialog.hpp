#pragma once

#include "gui_dialogs.hpp"
#include "gui_preferences.hpp"
#include "gui_quick_pick.hpp"
#include <rmlui_visual/preferences_editor.hpp>

namespace qpx::ui {

class GuiSettingsDialog {
    rmlui_visual::PreferencesEditor editor_;
    std::optional<bool> requested_;
    bool shortcuts_=false,foreground_=false;

public:
    void request(bool shortcuts) {requested_=shortcuts;}
    bool active() const {return requested_.has_value() || editor_.active();}
    bool owns_accessibility() const {return editor_.active() && foreground_;}

    void draw(RmlShell& shell,const GuiPreferences& preferences,const rmlui_visual::PreferencesEditor::Edit& edit) {
        constexpr auto kind=DialogKind::WorkbenchSettings;
        foreground_=false;
        if(const auto requested=std::exchange(requested_,{});requested && !shell.workbench().quick_pick_open()) {
            shortcuts_=*requested;
            ui::OpenDialog(kind);
        }
        DialogState state(true,false);
        const auto result=ui::RenderDialog(kind,state,{}, {},[&](DialogControls& controls) {
            foreground_=state.foreground;
            const bool opening=!editor_.active();
            if(opening)editor_.open(shell.workbench(),shortcuts_,preferences.error());
            if(!editor_.active())return;
            const auto start=ImGui::GetCursorScreenPos(),size=ImGui::GetContentRegionAvail();
            if(size.x<=0 || size.y<=0)return;
            if(editor_.recording() && state.foreground)
                if(const auto pressed=recorded_shortcut())editor_.record(chord_text(*pressed));
            const auto translate=[](std::string_view label) {return std::string(i18n::text(std::string(label).c_str()));};
            const auto language=[](std::string_view id,const SettingValue& value)->std::optional<std::string> {
                if(id!=language_setting)return {};
                if(const auto lang=i18n::exact_language(std::get<std::string>(value)))return i18n::languages[*lang].native_name;
                return i18n::text("Automatic (system)");
            };
            const auto chord=[&](std::string_view id) {return preferences.shortcut_label(id);};
            editor_.present(shell.workbench(),{start.x,start.y,size.x,size.y},preferences.values(),preferences.keys(),
                translate,language,chord,false);
            if(state.foreground && controls.intent()==DialogAction::None && !opening) {
                GuiQuickPick::input(shell,false,true);
                editor_.dispatch(shell.workbench(),edit);
            }
            if(!editor_.active()) {
                dialog_detail::ControlAccess::request(controls,DialogAction::Cancel);
                return;
            }
            GuiQuickPick::observe(shell,editor_.rows(),editor_.prompt().c_str(),false,"workbench settings",nullptr,&editor_.header());
            ImGui::Dummy(size);
            GuiQuickPick::render(shell);
        },[&](DialogAction) {editor_.close(shell.workbench());return DialogOutcome::Success;});
        if(result.dismissed || !ui::IsDialogOpen(kind))editor_.close(shell.workbench());
    }
};

}
