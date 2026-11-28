#pragma once
#include <cstdint>

namespace qpx::ui::design {
// Dark Modern and Light Modern chrome with role geometry from colmap-webview at121bd73a.
// UI chrome only: scientific channels, classes, pixels and overlays have separate owners.
struct Palette {
    std::uint32_t bg_void,bg_primary,bg_secondary,bg_tertiary,bg_hover,bg_input,bg_elevated;
    std::uint32_t text_primary,text_secondary,text_muted,border,border_light,border_subtle;
    std::uint32_t accent,accent_hover,success,warning,error,info;
};
inline constexpr Palette dark{
    0x111214,0x181818,0x1f1f1f,0x252526,0x2a2d2e,0x222325,0x2b2d30,
    0xe6e7e9,0x9da3ab,0x6e747c,0x2b2d30,0x3c3f44,0x242629,
    0x72a4dc,0x8fb9e6,0x57ab5a,0xd29922,0xf47067,0x72a4dc
};
inline constexpr Palette light{
    0xffffff,0xf8f8f8,0xffffff,0xf3f3f3,0xe8eaed,0xffffff,0xeef0f3,
    0x1f2328,0x596069,0x7a828c,0xe2e5e9,0xc5cbd3,0xebedf0,
    0x005a9e,0x004578,0x1a7f37,0x9a6700,0xcf222e,0x005a9e
};
struct Spacing {float xs=2,sm=4,md=8,lg=12,xl=16,xxl=24,xxxl=32;};
inline constexpr Spacing spacing;
struct Metrics {
    float font_size=16,panel_radius=8,control_radius=2,border=1;
    float caption_size=14,heading_size=16,title_size=18;
    float control_height=28,action_height=28,dialog_action_height=32,compact_height=24,icon_size=28,sidebar_width=336;
    float icon_canvas=24;
    float project_row_height=40,project_thumbnail_width=40,project_thumbnail_height=30;
    float button_radius=4,button_padding_x=8,button_min_width=64,icon_stroke=1.35f;
    float dialog_width=560,overview_width=180,overview_margin=12;
    float dialog_padding=16,dialog_editor_width=760,dialog_editor_height=640,dialog_confirm_height=340,dialog_button_min_width=96;
    float dialog_min_height=320,dialog_error_max_height=64;
    float menu_row_height=28;
    float activity_width=48,activity_row=48,activity_icon_box=24,activity_indicator=2;
    float section_height=24,label_width=112,field_min_width=96,checkbox_size=18,number_width=256;
    float disabled_opacity=.5f;
    float panel_inset_x=8,panel_inset_y=8;
};
inline constexpr Metrics metrics;
inline constexpr float group_separator_width=2*spacing.sm+metrics.border;
enum class Theme {Dark,Light,System};
enum class Action {Secondary,Primary,Ghost,Danger};
inline constexpr Theme resolve(Theme theme,bool system_light) {return theme==Theme::System?(system_light?Theme::Light:Theme::Dark):theme;}
inline constexpr const Palette& palette(Theme theme) {return theme==Theme::Light?light:dark;}
}
