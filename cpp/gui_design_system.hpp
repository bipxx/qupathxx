#pragma once
#include "gui_design_tokens.hpp"
#include <imgui.h>
#include <rmlui_visual/contrast.hpp>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace qpx::ui::design {
inline ImVec4 color(std::uint32_t rgb,float alpha=1) {return {((rgb>>16)&255)/255.f,((rgb>>8)&255)/255.f,(rgb&255)/255.f,alpha};}
inline const char* name(Theme theme) {return theme==Theme::Light?"light":theme==Theme::System?"system":"dark";}
inline std::optional<Theme> parse(std::string_view value) {
    if(value=="dark") return Theme::Dark;if(value=="light") return Theme::Light;if(value=="system") return Theme::System;return std::nullopt;
}
inline bool system_light() {
#ifdef _WIN32
    DWORD value=0,size=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS && value!=0;
#elif defined(__APPLE__)
    const auto value=CFPreferencesCopyAppValue(CFSTR("AppleInterfaceStyle"),kCFPreferencesCurrentApplication);
    const bool is_dark=value && CFGetTypeID(value)==CFStringGetTypeID() && CFStringCompare(static_cast<CFStringRef>(value),CFSTR("Dark"),kCFCompareCaseInsensitive)==kCFCompareEqualTo;
    if(value) CFRelease(value);return !is_dark;
#else
    const char* value=std::getenv("GTK_THEME");if(!value) return false;
    const std::string_view theme(value);return theme.find("light")!=std::string_view::npos || theme.find("Light")!=std::string_view::npos;
#endif
}
inline Palette contrast_palette(const rmlui_visual::ContrastColors& colors) {
    const auto surface=colors.window,text=colors.text;
    const auto tint=[&](unsigned amount) {
        std::uint32_t rgb=0;
        for(unsigned shift:{0u,8u,16u}) {
            const auto bg=(surface>>shift)&255,fg=(text>>shift)&255;
            rgb|=((bg*(100-amount)+fg*amount)/100)<<shift;
        }
        return rgb;
    };
    return {surface,surface,surface,surface,tint(12),surface,tint(20),
        text,text,colors.disabled_text,text,text,text,text,text,text,text,text,text};
}
struct Appearance {
    Theme theme;
    std::optional<rmlui_visual::ContrastColors> contrast;
    bool operator!=(const Appearance& other) const {return theme!=other.theme || contrast!=other.contrast;}
};
struct State {
    Theme choice=Theme::Dark;
    bool forced=false;
    std::chrono::steady_clock::time_point sampled{};
    bool prefers_light=false;
    std::optional<rmlui_visual::ContrastColors> contrast;
    Palette contrast_chrome{};
};
inline thread_local State state;
inline thread_local auto read_contrast_colors=rmlui_visual::system_contrast_colors;
struct Session {
    State previous=state;
    Session(){state={};if(const auto* value=std::getenv("QUPATHXX_UI_THEME"))if(auto theme=parse(value)) {state.choice=*theme;state.forced=true;}}
    ~Session(){state=previous;}
    Session(const Session&)=delete;Session& operator=(const Session&)=delete;
};
inline Appearance read_appearance() {
    // Each frame uses one snapshot for both renderers. A Windows contrast
    // theme takes precedence over the stored appearance for its duration.
    const auto now=std::chrono::steady_clock::now();
    if(state.sampled.time_since_epoch().count()==0 || now-state.sampled>=std::chrono::seconds(1)) {
        state.sampled=now;
        state.prefers_light=system_light();
        state.contrast=read_contrast_colors();
        if(state.contrast)state.contrast_chrome=contrast_palette(*state.contrast);
    }
    return {resolve(state.choice,state.prefers_light),state.contrast};
}
inline const Palette& colors(){return state.contrast?state.contrast_chrome:palette(resolve(state.choice,state.prefers_light));}
inline void load_preference(std::string_view text) {
    if(state.forced) return;
    while(!text.empty() && text.front()==';') {
        const auto end=text.find('\n');auto line=text.substr(0,end);if(!line.empty() && line.back()=='\r') line.remove_suffix(1);
        constexpr std::string_view prefix="; qupathxx theme=";
        if(line.substr(0,prefix.size())==prefix) if(auto choice=parse(line.substr(prefix.size()))) state.choice=*choice;
        if(end==std::string_view::npos) break;text.remove_prefix(end+1);
    }
}
// Text roles may change inside a row; geometry follows the workspace scale.
inline thread_local std::optional<float> text_role_scale;
inline float scale(){return text_role_scale.value_or(ImGui::GetStyle().FontSizeBase/metrics.font_size);}
inline void apply(ImGuiStyle& s,Theme theme,const std::optional<rmlui_visual::ContrastColors>& contrast={}) {
    s=ImGuiStyle{};ImGui::StyleColorsDark(&s);const auto p=contrast?contrast_palette(*contrast):palette(theme);auto* c=s.Colors;
    s.FontSizeBase=metrics.font_size;s.WindowPadding={metrics.panel_inset_x,metrics.panel_inset_y};s.FramePadding={spacing.md,(metrics.control_height-metrics.font_size)/2};
    s.ItemSpacing={spacing.md,spacing.sm};s.ItemInnerSpacing={spacing.sm,spacing.sm};
    s.WindowRounding=s.ChildRounding=metrics.panel_radius;s.PopupRounding=6;
    s.FrameRounding=metrics.button_radius;s.GrabRounding=metrics.control_radius;
    s.TabRounding=0;s.TabBorderSize=0;s.TabBarBorderSize=1;s.TabBarOverlineSize=2;
    s.ScrollbarSize=8;s.ScrollbarRounding=4;
    s.WindowBorderSize=s.PopupBorderSize=metrics.border;
    s.ChildBorderSize=0;s.FrameBorderSize=0;s.DockingSeparatorSize=2;
    s.SeparatorTextBorderSize=0;s.SeparatorTextPadding={0,(metrics.section_height-metrics.font_size)/2};
    s.WindowMenuButtonPosition=ImGuiDir_None;
    s.DisabledAlpha=contrast?.8f:metrics.disabled_opacity;
    c[ImGuiCol_Text]=color(p.text_primary);c[ImGuiCol_TextDisabled]=color(p.text_muted);
    c[ImGuiCol_WindowBg]=color(p.bg_secondary);c[ImGuiCol_ChildBg]=color(p.bg_secondary);c[ImGuiCol_PopupBg]=color(contrast?p.bg_secondary:p.bg_elevated);
    c[ImGuiCol_Border]=color(contrast?p.border:p.border_light);c[ImGuiCol_BorderShadow]={0,0,0,0};
    c[ImGuiCol_FrameBg]=color(p.bg_input);c[ImGuiCol_FrameBgHovered]=color(p.bg_hover);c[ImGuiCol_FrameBgActive]=color(p.bg_elevated);
    c[ImGuiCol_TitleBg]=c[ImGuiCol_TitleBgActive]=c[ImGuiCol_TitleBgCollapsed]=color(p.bg_secondary);
    c[ImGuiCol_MenuBarBg]=color(p.bg_primary);
    c[ImGuiCol_Button]=color(p.bg_tertiary);c[ImGuiCol_ButtonHovered]=color(p.bg_hover);c[ImGuiCol_ButtonActive]=color(p.bg_elevated);
    c[ImGuiCol_Header]=color(contrast?p.bg_tertiary:p.accent,contrast?1.f:.14f);c[ImGuiCol_HeaderHovered]=color(p.bg_hover);c[ImGuiCol_HeaderActive]=color(p.bg_elevated);
    c[ImGuiCol_Tab]=c[ImGuiCol_TabDimmed]=color(p.bg_secondary);c[ImGuiCol_TabHovered]=color(p.bg_hover);
    c[ImGuiCol_TabSelected]=c[ImGuiCol_TabDimmedSelected]=color(p.bg_tertiary);
    c[ImGuiCol_TabSelectedOverline]=color(p.accent);c[ImGuiCol_TabDimmedSelectedOverline]={0,0,0,0};
    c[ImGuiCol_CheckMark]=c[ImGuiCol_SliderGrab]=color(p.accent);c[ImGuiCol_SliderGrabActive]=color(p.accent_hover);
    c[ImGuiCol_Separator]=color(p.border_subtle);c[ImGuiCol_SeparatorHovered]=c[ImGuiCol_SeparatorActive]=color(p.accent);
    c[ImGuiCol_ScrollbarBg]={0,0,0,0};c[ImGuiCol_ScrollbarGrab]=color(p.border_light,0.55f);
    c[ImGuiCol_ScrollbarGrabHovered]=color(p.text_muted,0.8f);
    c[ImGuiCol_ScrollbarGrabActive]=color(p.text_secondary,0.95f);
    c[ImGuiCol_ResizeGrip]=color(p.border_light,.4f);c[ImGuiCol_ResizeGripHovered]=c[ImGuiCol_ResizeGripActive]=color(p.accent);
    c[ImGuiCol_DockingEmptyBg]=color(p.bg_primary);c[ImGuiCol_DockingPreview]=color(p.accent,.25f);
    c[ImGuiCol_TextSelectedBg]=color(p.accent,.25f);c[ImGuiCol_NavCursor]=color(p.accent_hover);
    c[ImGuiCol_TableHeaderBg]=color(p.bg_tertiary);c[ImGuiCol_TableBorderStrong]=color(p.border);c[ImGuiCol_TableBorderLight]=color(p.border_subtle);
    c[ImGuiCol_TableRowBg]={0,0,0,0};c[ImGuiCol_TableRowBgAlt]=color(p.text_primary,.025f);
    c[ImGuiCol_ModalWindowDimBg]=color(p.bg_void,.5f);
    if(contrast) {
        // Contrast themes share one surface color for controls and panels.
        s.ChildBorderSize=s.FrameBorderSize=metrics.border;
        c[ImGuiCol_TabDimmedSelected]=color(p.bg_elevated);
        c[ImGuiCol_HeaderHovered]=color(p.bg_hover);
        c[ImGuiCol_ScrollbarGrab]=color(p.border_light);
        c[ImGuiCol_ScrollbarGrabHovered]=c[ImGuiCol_ScrollbarGrabActive]=color(p.text_muted);
        c[ImGuiCol_InputTextCursor]=color(p.text_primary);
        c[ImGuiCol_PlotHistogram]=color(p.text_primary,.30f);
        c[ImGuiCol_PlotHistogramHovered]=color(p.text_primary,.35f);
    }
}
inline thread_local bool compact_actions=false;
struct CompactActions {
    bool previous=compact_actions;CompactActions(){compact_actions=true;}~CompactActions(){compact_actions=previous;}
};
struct FontRole {
    std::optional<float> previous_scale=text_role_scale;
    FontRole(float logical_size,bool semibold) {
        const float workspace_scale=scale();
        // PushFont also changes ImGuiStyle::FontSizeBase; retain the outer scale.
        text_role_scale=workspace_scale;
        auto* atlas=ImGui::GetIO().Fonts;
        auto* face=semibold && atlas->Fonts.Size>1?atlas->Fonts[1]:atlas->Fonts.Size?atlas->Fonts[0]:ImGui::GetFont();
        ImGui::PushFont(face,logical_size*workspace_scale);
    }
    ~FontRole(){ImGui::PopFont();text_role_scale=previous_scale;}
    FontRole(const FontRole&)=delete;FontRole& operator=(const FontRole&)=delete;
};
struct Heading:FontRole {explicit Heading(float size=metrics.heading_size):FontRole(size,true){}};
struct Caption:FontRole {Caption():FontRole(metrics.caption_size,false){}};
struct ActionStyle {
    explicit ActionStyle(Action action) {
        const auto& p=colors();const auto primary=action==Action::Primary,danger=action==Action::Danger,ghost=action==Action::Ghost;
        const auto* contrast=state.contrast?&*state.contrast:nullptr;
        const auto emphasized=primary || danger;
        const auto base=contrast && emphasized?contrast->highlight:primary?p.accent:danger?p.error:p.bg_tertiary;
        ImGui::PushStyleColor(ImGuiCol_Button,color(base,ghost?0:1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,color(contrast && emphasized?base:primary?p.accent_hover:danger?p.error:p.bg_hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,color(emphasized?base:p.bg_elevated));
        ImGui::PushStyleColor(ImGuiCol_Text,color(contrast && emphasized?contrast->highlight_text:
            primary?p.bg_void:danger?0xffffff:ghost?p.text_secondary:p.text_primary));
        ImGui::PushStyleColor(ImGuiCol_Border,color(p.border_light));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,action==Action::Secondary?metrics.border*scale():0);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,metrics.button_radius*scale());
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(metrics.button_padding_x*scale(),ImGui::GetStyle().FramePadding.y));
    }
    ~ActionStyle(){ImGui::PopStyleVar(3);ImGui::PopStyleColor(5);}
};
}
