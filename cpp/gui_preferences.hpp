#pragma once

#include "atomic_export.hpp"
#include "gui_commands.hpp"
#include "gui_design_system.hpp"
#include "gui_i18n.hpp"
#include <rmlui_visual/extensions.hpp>
#include <fstream>
#ifndef _WIN32
#include <sys/file.h>
#endif

namespace qpx::ui {

using rmlui_visual::SettingScope;
using rmlui_visual::SettingValue;
inline constexpr auto language_setting="appearance.language";
inline constexpr auto layout_preset_setting="workbench.layoutPreset";

inline const char* shortcut_context(KeyScope scope) {
    switch(scope) {
    case KeyScope::Global:return "Global";
    case KeyScope::NotInText:return "Outside text";
    case KeyScope::Canvas:return "Canvas";
    }
    return "";
}

// These palette actions have an independent registry route even without a default chord.
inline constexpr std::array unbound_action_shortcuts{CommandId::Header_KeyboardShortcuts,
    CommandId::Viewer_ResetDisplay,CommandId::Viewer_ShowAnnotations,CommandId::Viewer_ShowAllObjects,
    CommandId::Project_Settings,CommandId::Project_RefreshCatalog};

inline bool editable_shortcut(const CommandInfo& row) {
    const bool assignable=row.chord || std::find(unbound_action_shortcuts.begin(),unbound_action_shortcuts.end(),row.id)!=unbound_action_shortcuts.end();
    return assignable && row.chord_owner==CommandId::Count &&
        row.id!=CommandId::Key_EscapeCanvas && row.id!=CommandId::Key_FinishDraft;
}

inline std::optional<ImGuiKeyChord> parse_shortcut(std::string_view text) {
    if(text.empty())return ImGuiKeyChord{};
    ImGuiKeyChord mods=0;
    for(auto [prefix,mod]:{std::pair{"Ctrl+",ImGuiMod_Ctrl},std::pair{"Alt+",ImGuiMod_Alt},
            std::pair{"Shift+",ImGuiMod_Shift},std::pair{"Super+",ImGuiMod_Super}}) {
        const std::string_view token=prefix;
        if(text.substr(0,token.size())==token) {mods|=mod;text.remove_prefix(token.size());}
    }
    for(int i=ImGuiKey_LeftArrow;i<=ImGuiKey_Oem102;++i) {
        const auto key=static_cast<ImGuiKey>(i);
        if(shortcut_key(key) && text==ImGui::GetKeyName(key))return mods|key;
    }
    return {};
}

inline bool admitted_shortcut(const CommandInfo& row,ImGuiKeyChord chord) {
    if(!chord || chord==row.chord)return true;
    const auto key=static_cast<ImGuiKey>(chord&~ImGuiMod_Mask_);
    const auto mods=chord&ImGuiMod_Mask_;
    if(chord==(ImGuiMod_Shift|ImGuiKey_F10) || chord==(ImGuiMod_Alt|ImGuiKey_F4) ||
        chord==(ImGuiMod_Ctrl|ImGuiMod_Alt|ImGuiKey_Delete))return false;
    if(key>=ImGuiKey_F1 && key<=ImGuiKey_F24)return true;
    return shortcut_key(key) && ((mods&(ImGuiMod_Ctrl|ImGuiMod_Alt|ImGuiMod_Super)) ||
        (row.scope!=KeyScope::Global && key>=ImGuiKey_0 && key<=ImGuiKey_GraveAccent));
}

class GuiPreferences {
    using Settings=rmlui_visual::Settings;
    static constexpr std::string_view values_prefix="; qupathxx settings=";
    static constexpr std::string_view keys_prefix="; qupathxx shortcuts=";
    static constexpr std::string_view user_header="; qupathxx user settings v1\n";
    static constexpr auto file_limit=2*Settings::max_bytes+128;
    std::filesystem::path user_file_;
    Settings values_,keys_;
    const rmlui_visual::Extensions* extensions_;
    CommandShortcuts shortcuts_;
    std::string error_;
    std::optional<std::string> rejected_workspace_keys_;

    class UserWriteLock {
        int fd_=-1;
    public:
        explicit UserWriteLock(std::filesystem::path path) {
            path+=std::filesystem::u8path(".lock");
#ifdef _WIN32
            if(_wsopen_s(&fd_,path.c_str(),_O_CREAT|_O_RDWR|_O_BINARY|_O_NOINHERIT,
                    _SH_DENYRW,_S_IREAD|_S_IWRITE)!=0)fd_=-1;
#else
            fd_=::open(path.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);
            if(fd_>=0 && ::flock(fd_,LOCK_EX|LOCK_NB)!=0) {::close(fd_);fd_=-1;}
#endif
            if(fd_<0)throw std::runtime_error("User settings are in use");
        }
        UserWriteLock(const UserWriteLock&)=delete;
        ~UserWriteLock() {
#ifdef _WIN32
            _close(fd_);
#else
            ::close(fd_);
#endif
        }
    };

    static std::vector<rmlui_visual::SettingDefinition> make_values(
            const std::vector<rmlui_visual::SettingDefinition>& contributed) {
        auto definitions=rmlui_visual::appearance_settings();
        std::vector<std::string> choices{"auto"};
        for(const auto& language:i18n::languages)choices.emplace_back(language.code);
        definitions.push_back({language_setting,"Display Language","Appearance",std::string("auto"),
            std::move(choices),{},"language locale translation"});
        definitions.push_back({layout_preset_setting,"Layout Preset","Appearance",std::string("default"),
            std::vector<std::string>{"default","analysis-focus","full-width-tables"},{},"layout preset workspace panels"});
        definitions.insert(definitions.end(),contributed.begin(),contributed.end());
        return definitions;
    }
    static std::vector<rmlui_visual::SettingDefinition> make_keys(const rmlui_visual::Extensions* extensions) {
        std::vector<rmlui_visual::SettingDefinition> definitions;
        for(const auto& row:command_table)if(editable_shortcut(row)) {
            auto key=chord_text(row.chord);
            definitions.push_back({row.legacy_id,row.caption,shortcut_context(row.scope),
                key,{},{},key});
        }
        if(extensions)for(const auto& row:extensions->shortcut_definitions())definitions.push_back(row.setting);
        return definitions;
    }
    static std::optional<std::string_view> field(std::string_view text,std::string_view prefix) {
        while(!text.empty()) {
            const auto end=text.find('\n');
            auto row=text.substr(0,end);
            if(!row.empty() && row.back()=='\r')row.remove_suffix(1);
            if(row.substr(0,prefix.size())==prefix)return row.substr(prefix.size());
            if(end==std::string_view::npos || (!row.empty() && row.front()=='['))break;
            text.remove_prefix(end+1);
        }
        return {};
    }
    static std::string payload(SettingScope scope,const Settings& values,const Settings& keys) {
        return std::string(values_prefix)+values.serialize(scope)+"\n"+
            std::string(keys_prefix)+keys.serialize(scope)+"\n";
    }
    bool conflict(std::string_view title,std::string_view category,std::string_view chord) {
        error_=std::string(i18n::text("Shortcut already assigned"))+" · "+i18n::text(std::string(title).c_str())+
            " ("+std::string(chord)+") · "+i18n::text(std::string(category).c_str());
        return false;
    }

    bool admit_extension_keys(const Settings& keys,bool workspace,std::string_view changed,
            const std::map<ImGuiKeyChord,const CommandInfo*>& claimed) {
        if(!extensions_)return true;
        const auto entries=extensions_->shortcut_definitions();
        for(const auto& entry:entries) {
            const auto& id=entry.setting.id;
            const auto current=rmlui_visual::configured_shortcut(entry,&keys,workspace);
            if(current.chord.empty())continue;
            const auto parsed=parse_shortcut(current.chord);
            if(!parsed || !rmlui_visual::valid_contributed_shortcut(current.chord)) {
                error_=std::string(i18n::text("This shortcut is reserved or unavailable."))+" "+entry.setting.title;
                return false;
            }
            if(!entry.active || changed.empty())continue;
            const auto at=claimed.find(*parsed);
            if(id==changed && current.overridden) {
                if(at!=claimed.end())return conflict(at->second->caption,shortcut_context(at->second->scope),current.chord);
                if(const auto* other=rmlui_visual::shortcut_conflict(entry,entries,keys,workspace))
                    return conflict(other->setting.title,other->setting.category,current.chord);
            } else if(at!=claimed.end() && changed==at->second->legacy_id) {
                const bool customized=keys.override_value(SettingScope::User,changed) ||
                    (workspace && keys.override_value(SettingScope::Workspace,changed));
                if(customized || current.overridden)return conflict(entry.setting.title,entry.setting.category,current.chord);
            }
        }
        return true;
    }
    std::optional<CommandShortcuts> compile(const Settings& keys,bool workspace,
            std::string_view changed={}) {
        CommandShortcuts result;
        std::map<ImGuiKeyChord,const CommandInfo*> claimed;
        for(const auto& row:command_table) {
            if(row.chord_owner!=CommandId::Count)continue;
            auto chord=row.chord;
            if(editable_shortcut(row)) {
                const auto* value=workspace?keys.override_value(SettingScope::Workspace,row.legacy_id):nullptr;
                if(!value)value=keys.override_value(SettingScope::User,row.legacy_id);
                if(value) {
                    const auto parsed=parse_shortcut(std::get<std::string>(*value));
                    if(!parsed || !admitted_shortcut(row,*parsed)) {
                        error_=std::string(i18n::text("This shortcut is reserved or unavailable."))+" "+i18n::text(row.caption);
                        return {};
                    }
                    chord=*parsed;
                }
            }
            if(chord) {
                const auto [at,added]=claimed.emplace(chord,&row);
                if(!added) {
                    const auto* other=changed==at->second->legacy_id?&row:at->second;
                    conflict(other->caption,shortcut_context(other->scope),chord_text(chord));
                    return {};
                }
            }
            const auto index=static_cast<std::size_t>(row.id);
            result.chords[index]=chord;
            result.labels[index]=chord_text(chord);
        }
        if(!admit_extension_keys(keys,workspace,changed,claimed))return {};
        return result;
    }
    static std::string read_file(const std::filesystem::path& file) {
        if(file.empty() || !std::filesystem::exists(file))return {};
        std::ifstream stream(file,std::ios::binary);
        if(!stream)throw std::runtime_error("Cannot read user settings");
        std::string bytes(file_limit+1,'\0');
        stream.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        bytes.resize(static_cast<std::size_t>(stream.gcount()));
        if(stream.bad() || bytes.size()>file_limit || bytes.substr(0,user_header.size())!=user_header)
            throw std::runtime_error("Invalid user settings file");
        return bytes;
    }
    bool read_user(Settings& values,Settings& keys) {
        const auto data=read_file(user_file_);
        const auto a=field(data,values_prefix),b=field(data,keys_prefix);
        return (data.empty() || (a && b)) &&
            values.restore(SettingScope::User,a.value_or("settings-v1")) &&
            keys.restore(SettingScope::User,b.value_or("settings-v1"));
    }
    void publish(CommandShortcuts next) {
        if(shortcuts_.chords!=next.chords) {shortcuts_=std::move(next);++shortcut_revision;}
    }

public:
    explicit GuiPreferences(std::filesystem::path user_file={},
            const std::vector<rmlui_visual::SettingDefinition>& contributed={},const rmlui_visual::Extensions* extensions=nullptr)
        : user_file_(std::move(user_file)),values_(make_values(contributed)),keys_(make_keys(extensions)),extensions_(extensions) {
        shortcuts_=*compile(keys_,true);
        if(user_file_.empty())return;
        try {
            auto values=values_,keys=keys_;
            if(!read_user(values,keys))throw std::runtime_error("Invalid user settings file");
            auto next=compile(keys,true);
            values_=std::move(values);
            if(next) {keys_=std::move(keys);publish(std::move(*next));}
        } catch(const std::exception& e) {error_=e.what();}
    }
    Settings& values() {return values_;}
    const Settings& values() const {return values_;}
    Settings& keys() {return keys_;}
    const Settings& keys() const {return keys_;}
    std::string shortcut_label(std::string_view id) const {
        if(id.substr(0,rmlui_visual::contributed_shortcut_prefix.size())==rmlui_visual::contributed_shortcut_prefix)
            return extensions_?extensions_->bound_shortcut(id):std::string{};
        return keys_.find(id)?std::get<std::string>(keys_.value(id)):std::string{};
    }
    const CommandShortcuts& shortcuts() const {return shortcuts_;}
    const std::string& error() const {return error_;}
    const std::string& theme() const {return std::get<std::string>(values_.value(rmlui_visual::theme_setting));}
    const std::string& language() const {return std::get<std::string>(values_.value(language_setting));}
    const std::string& layout_preset() const {return std::get<std::string>(values_.value(layout_preset_setting));}
    double scale() const {return std::get<double>(values_.value(rmlui_visual::scale_setting));}
    void read_workspace(std::string_view header) {
        constexpr auto scope=SettingScope::Workspace;
        if(const auto values=field(header,values_prefix)) {
            if(!values_.restore(scope,*values))error_="Invalid workspace settings";
        } else {
            if(auto theme=field(header,"; qupathxx theme="))values_.set(scope,rmlui_visual::theme_setting,std::string(*theme));
            if(auto language=field(header,"; qupathxx language="))values_.set(scope,language_setting,std::string(*language));
            if(auto preset=field(header,"; qupathxx layout-preset="))values_.set(scope,layout_preset_setting,std::string(*preset));
        }
        if(const auto keys=field(header,keys_prefix)) {
            auto proposed=keys_;
            if(!proposed.restore(scope,*keys))error_="Invalid workspace shortcuts";
            else if(auto next=compile(proposed,true)) {
                keys_=std::move(proposed);publish(std::move(*next));
                return;
            }
            if(keys->size()<=Settings::max_bytes)rejected_workspace_keys_=std::string(*keys);
        }
    }
    std::string workspace_header() const {
        constexpr auto scope=SettingScope::Workspace;
        if(!rejected_workspace_keys_)return payload(scope,values_,keys_);
        return std::string(values_prefix)+values_.serialize(scope)+"\n"+
            std::string(keys_prefix)+*rejected_workspace_keys_+"\n";
    }
    bool change(SettingScope scope,bool key,std::string_view id,std::optional<SettingValue> value) {
        error_.clear();
        auto values=values_,keys=keys_;
        try {
            const bool write_user=scope==SettingScope::User && !user_file_.empty();
            std::optional<UserWriteLock> lock;
            if(write_user) {
                if(!user_file_.parent_path().empty())std::filesystem::create_directories(user_file_.parent_path());
                lock.emplace(user_file_);
                if(!read_user(values,keys))throw std::runtime_error("Invalid user settings file");
            }
            auto& layer=key?keys:values;
            if(value && !layer.set(scope,id,std::move(*value))) {
                error_=i18n::text("Invalid setting value.");
                return false;
            }
            if(!value)layer.reset(scope,id);
            const auto changed=key?id:std::string_view{};
            if(scope==SettingScope::User && !compile(keys,false,changed))return false;
            auto next=compile(keys,true,changed);
            if(!next)return false;
            if(write_user) {
                const auto data=std::string(user_header)+payload(scope,values,keys);
                detail::AtomicExportFile file(user_file_.u8string(),file_limit);
                file.write(data.data(),data.size());
                file.commit();
            } else {
                values.serialize(scope);
                keys.serialize(scope);
            }
            values_=std::move(values);keys_=std::move(keys);
            if(scope==SettingScope::Workspace && key)rejected_workspace_keys_.reset();
            publish(std::move(*next));
            return true;
        } catch(const std::exception& e) {error_=e.what();return false;}
    }
};

inline bool reserved_extension_shortcut(std::string_view key) {
    const auto parsed=parse_shortcut(key);
    if(!parsed || !*parsed)return true;
    return std::any_of(command_table.begin(),command_table.end(),[&](const auto& row) {
        return effective_chord(row.id)==*parsed;
    });
}

inline void extension_shortcut(const rmlui_visual::Extensions& extensions,std::string_view view) {
    if(extensions.has_shortcuts())
        if(const auto pressed=recorded_shortcut())extensions.invoke_shortcut(chord_text(*pressed),view);
}

}
