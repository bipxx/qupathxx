#pragma once

#include "gui_design_system.hpp"
#include "gui_icons.hpp"
#include "gui_layout.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace qpx::ui {

enum class Tone { Neutral, Accent, Success, Warning, Error, Info };

struct ToneColors {
    ImVec4 background;
    ImVec4 border;
    ImVec4 foreground;
    ImVec4 stripe;
};

namespace component_detail {

// --- Internal drawing & text helpers ---

inline ImU32 u32(ImVec4 c) { return ImGui::ColorConvertFloat4ToU32(c); }
inline ImU32 u32(std::uint32_t role) { return u32(design::color(role)); }

inline ImVec4 mix(ImVec4 a, ImVec4 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

inline ImVec2 calc_text(std::string_view text, float wrap = 0.f) {
    if (text.empty()) return {0.f, ImGui::GetFontSize()};
    return ImGui::CalcTextSize(text.data(), text.data() + text.size(), false, wrap);
}

inline void add_text(ImDrawList* draw, ImVec2 pos, ImU32 col, std::string_view text,
        const ImVec4* clip = nullptr, float wrap = 0.f) {
    if (text.empty()) return;
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, col,
        text.data(), text.data() + text.size(), wrap, clip);
}

inline void log_text(ImVec2 pos, std::string_view text) {
    if (!text.empty() && ImGui::GetCurrentContext()->LogEnabled)
        ImGui::LogRenderedText(&pos, text.data(), text.data() + text.size());
}

inline void draw_box(ImDrawList* draw, ImVec2 lo, ImVec2 hi, ImU32 fill, ImU32 border, float radius, float stroke) {
    draw->AddRectFilled(lo, hi, fill, radius);
    draw->AddRect(lo, hi, border, radius, 0, stroke);
}

inline std::uint32_t hover_fg(const design::Palette& p, bool highlighted) {
    if (highlighted && design::state.contrast) return design::state.contrast->highlight_text;
    return highlighted ? p.text_primary : p.text_secondary;
}

inline std::string ellipsize(std::string_view text, float max_width) {
    if (text.empty() || max_width <= 0.f || calc_text(text).x <= max_width) return std::string(text);
    constexpr std::string_view ellipsis = "\xe2\x80\xa6";
    if (calc_text(ellipsis).x > max_width) return std::string(ellipsis);
    std::vector<std::size_t> boundaries{0};
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t step = (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 1;
        i = std::min(text.size(), i + step);
        while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) ++i;
        boundaries.push_back(i);
    }
    std::size_t lo = 0, hi = boundaries.size() - 1, best = 0;
    while (lo <= hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        const std::string candidate = std::string(text.substr(0, boundaries[mid])) + std::string(ellipsis);
        if (calc_text(candidate).x <= max_width) {
            best = boundaries[mid];
            lo = mid + 1;
        } else {
            if (mid == 0) break;
            hi = mid - 1;
        }
    }
    return std::string(text.substr(0, best)) + std::string(ellipsis);
}

inline void clipped_property_text(ImDrawList* draw, ImVec2 at, float width, float height, float text_y,
        std::uint32_t role, std::string_view text) {
    const std::string shown = ellipsize(text, width);
    const ImVec4 clip{at.x, at.y, at.x + width, at.y + height};
    add_text(draw, {at.x, text_y}, u32(role), shown, &clip);
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy({std::max(1.f, width), height});
    if (calc_text(text).x > width && ImGui::IsItemHovered() && !text.empty()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::EndTooltip();
    }
}

inline bool icon_button(const char* id, const char* accessible_label, ImVec2 pos, ImVec2 size, Icon icon,
        float icon_scale, std::uint32_t hover_fg_role, const char* trace_id) {
    const float s = design::scale();
    const auto& p = design::colors();
    ImGui::SetCursorScreenPos(pos);
    const bool hit = accessible_button(accessible_label, ImGui::InvisibleButton(id, size));
    const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    auto* draw = ImGui::GetWindowDrawList();
    if (hovered) {
        draw->AddRectFilled(pos, {pos.x + size.x, pos.y + size.y},
            u32(p.bg_hover), design::metrics.button_radius * s);
    }
    const float icon_side = std::min(size.x, design::metrics.icon_canvas * s * icon_scale);
    const float inset_x = (size.x - icon_side) * .5f;
    const float inset_y = (size.y - icon_side) * .5f;
    const auto fg = hovered ? hover_fg_role : p.text_secondary;
    draw_icon(icon, {pos.x + inset_x, pos.y + inset_y}, {pos.x + size.x - inset_x, pos.y + size.y - inset_y}, u32(fg));
    trace_layout(LayoutKind::Icon, trace_id, icon);
    return hit;
}

inline bool literal_button(const char* id, std::string_view label, design::Action role, float min_width = 0.f) {
    design::ActionStyle style(role);
    const float s = design::scale();
    const float height = (design::compact_actions ? design::metrics.compact_height : design::metrics.action_height) * s;
    const auto padding = ImGui::GetStyle().FramePadding;
    const auto text_size = calc_text(label);
    const float width = std::min(std::max(min_width, text_size.x + 2.f * padding.x), available());
    const bool hit = ImGui::InvisibleButton(id, {std::max(1.f, width), height});
    const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const auto bg = ImGui::GetColorU32(active ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    auto* draw = ImGui::GetWindowDrawList();
    const float radius = design::metrics.button_radius * s;
    draw->AddRectFilled(lo, hi, bg, radius);
    if (role == design::Action::Secondary || design::state.contrast)
        draw->AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_Border), radius, 0, design::metrics.border * s);
    const ImVec4 clip{lo.x + padding.x * .5f, lo.y, hi.x - padding.x * .5f, hi.y};
    const ImVec2 text_pos{std::max(lo.x + padding.x, lo.x + (hi.x - lo.x - text_size.x) * .5f),
        lo.y + (hi.y - lo.y - text_size.y) * .5f};
    add_text(draw, text_pos, ImGui::GetColorU32(ImGuiCol_Text), label, &clip);
    log_text(text_pos, label);
    observe(id);
    const std::string visible_label(label.empty() ? std::string_view(id) : label);
    trace_layout(LayoutKind::TextButton, visible_label.c_str());
    return accessible_button(visible_label.c_str(), hit);
}

struct CardFrame {
    float start_x = 0.f, full_width = 0.f, work_max_x = 0.f, content_max_x = 0.f, padding = 0.f;
    bool open = true;
    std::unique_ptr<ImDrawListSplitter> splitter;
};

inline thread_local std::vector<CardFrame> card_stack;

} // namespace component_detail

// --- Semantic tones & inline indicators ---

inline ToneColors tone_colors(Tone tone) {
    const auto& p = design::colors();
    if (design::state.contrast) {
        const auto& hc = *design::state.contrast;
        const auto stripe = design::color(tone != Tone::Neutral ? hc.highlight : hc.text);
        return {design::color(hc.window), design::color(hc.text), design::color(hc.text), stripe};
    }
    const ImVec4 surface = design::color(p.bg_tertiary);
    std::uint32_t role = p.border_light;
    switch (tone) {
    case Tone::Neutral: return {surface, design::color(p.border_light), design::color(p.text_secondary), design::color(p.border_light)};
    case Tone::Accent: role = p.accent; break;
    case Tone::Success: role = p.success; break;
    case Tone::Warning: role = p.warning; break;
    case Tone::Error: role = p.error; break;
    case Tone::Info: role = p.info; break;
    }
    const ImVec4 semantic = design::color(role);
    return {component_detail::mix(surface, semantic, 0.12f),
        component_detail::mix(design::color(p.border_subtle), semantic, 0.45f), semantic, semantic};
}

inline void Badge(std::string_view text, Tone tone = Tone::Neutral) {
    if (ImGui::GetCurrentWindow()->SkipItems || text.empty()) return;
    const float s = design::scale();
    design::Caption caption;
    const auto colors = tone_colors(tone);
    const auto size = component_detail::calc_text(text);
    const float pad_x = design::spacing.lg * .5f * s;
    const float height = ImGui::GetFontSize() + design::spacing.sm * s;
    const float natural = size.x + 2.f * pad_x;
    if (ImGui::GetCurrentWindow()->DC.IsSameLine && natural > available()) ImGui::NewLine();
    const float width = std::min(natural, available());
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    auto* draw = ImGui::GetWindowDrawList();
    component_detail::draw_box(draw, at, {at.x + width, at.y + height},
        component_detail::u32(colors.background), component_detail::u32(colors.border),
        design::metrics.control_radius * s, design::metrics.border * s);
    const ImVec4 clip{at.x + pad_x * .5f, at.y, at.x + width - pad_x * .5f, at.y + height};
    component_detail::add_text(draw,
        {at.x + std::max(pad_x * .5f, (width - size.x) * .5f), at.y + (height - size.y) * .5f},
        component_detail::u32(colors.foreground), text, &clip);
    component_detail::log_text(at, text);
    observe("badge");
    const std::string traced(text);
    trace_layout(LayoutKind::Caption, traced.c_str());
}

inline void StatusPill(std::string_view text, Tone tone = Tone::Neutral) {
    if (ImGui::GetCurrentWindow()->SkipItems || text.empty()) return;
    const float s = design::scale();
    design::Caption caption;
    const auto colors = tone_colors(tone);
    const auto size = component_detail::calc_text(text);
    const float height = ImGui::GetFontSize() + design::spacing.sm * s;
    const float pad_x = design::spacing.md * s;
    const float dot = tone == Tone::Neutral ? 0.f : 6.f * s;
    const float dot_gap = tone == Tone::Neutral ? 0.f : design::spacing.sm * s;
    const float natural = size.x + 2.f * pad_x + dot + dot_gap;
    if (ImGui::GetCurrentWindow()->DC.IsSameLine && natural > available()) ImGui::NewLine();
    const float width = std::min(natural, available());
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    auto* draw = ImGui::GetWindowDrawList();
    component_detail::draw_box(draw, at, {at.x + width, at.y + height},
        component_detail::u32(colors.background), component_detail::u32(colors.border),
        height * .5f, design::metrics.border * s);
    float tx = at.x + pad_x;
    if (dot > 0.f && width > dot + 2.f * pad_x) {
        draw->AddCircleFilled({tx + dot * .5f, at.y + height * .5f}, dot * .5f, component_detail::u32(colors.stripe), 12);
        tx += dot + dot_gap;
    }
    const ImVec4 clip{tx, at.y, std::max(tx + 1.f, at.x + width - pad_x * .5f), at.y + height};
    component_detail::add_text(draw, {tx, at.y + (height - size.y) * .5f}, component_detail::u32(colors.foreground), text, &clip);
    component_detail::log_text(at, text);
    observe("status-pill");
    const std::string traced(text);
    trace_layout(LayoutKind::Caption, traced.c_str());
}

inline void Keycap(std::string_view shortcut) {
    if (ImGui::GetCurrentWindow()->SkipItems || shortcut.empty()) return;
    const float s = design::scale();
    const auto& p = design::colors();
    design::Caption caption;
    const float height = ImGui::GetFontSize() + design::spacing.sm * s;
    const float pad_x = 5.f * s;
    const float key_gap = design::spacing.xs * s;
    const float radius = design::metrics.control_radius * s;
    const ImU32 bg = component_detail::u32(p.bg_tertiary);
    const ImU32 border = component_detail::u32(p.border_light);
    const ImU32 fg = component_detail::u32(p.text_secondary);

    const std::string_view full_shortcut = shortcut;
    struct Part { std::string_view text; ImVec2 size; float width; };
    std::vector<Part> parts;
    float total_w = 0.f;
    while (!shortcut.empty()) {
        const auto plus = shortcut.find('+');
        const auto part = plus == std::string_view::npos ? shortcut : shortcut.substr(0, plus);
        shortcut = plus == std::string_view::npos ? std::string_view{} : shortcut.substr(plus + 1);
        if (part.empty()) continue;
        const auto size = component_detail::calc_text(part);
        const float w = std::max(height, size.x + 2.f * pad_x);
        if (!parts.empty()) total_w += key_gap;
        total_w += w;
        parts.push_back({part, size, w});
    }
    if (parts.empty()) return;
    if (ImGui::GetCurrentWindow()->DC.IsSameLine && total_w > available()) ImGui::NewLine();

    const auto group_pos = ImGui::GetCursorScreenPos();
    ImGui::BeginGroup();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) ImGui::SameLine(0.f, key_gap);
        const auto& part = parts[i];
        if (i > 0 && part.width > available()) ImGui::NewLine();
        const float cap_w = std::min(part.width, available());
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::Dummy({cap_w, height});
        auto* draw = ImGui::GetWindowDrawList();
        component_detail::draw_box(draw, at, {at.x + cap_w, at.y + height}, bg, border, radius, design::metrics.border * s);
        if (cap_w > 2.f * radius)
            draw->AddLine({at.x + radius, at.y + height - s}, {at.x + cap_w - radius, at.y + height - s}, border, s);
        const ImVec4 clip{at.x + 2.f * s, at.y, at.x + cap_w - 2.f * s, at.y + height};
        component_detail::add_text(draw,
            {at.x + std::max(2.f * s, (cap_w - part.size.x) * .5f), at.y + (height - part.size.y) * .5f},
            fg, part.text, &clip);
    }
    ImGui::EndGroup();
    component_detail::log_text(group_pos, full_shortcut);
    observe("keycap");
    trace_layout(LayoutKind::Caption, "keycap");
}

// --- Banners & containers ---

inline bool CalloutBanner(const char* id, Tone tone, std::string_view title, std::string_view body,
        std::string_view action_label = {}) {
    if (ImGui::GetCurrentWindow()->SkipItems) return false;
    const float s = design::scale();
    const float width = available();
    const float pad_x = design::spacing.lg * s;
    const float pad_y = design::spacing.md * s;
    const float stripe = 3.f * s;
    const float radius = design::metrics.button_radius * s;
    const float gap = design::spacing.md * s;
    const auto colors = tone_colors(tone);
    const auto& p = design::colors();

    float action_w = 0.f, action_h = 0.f;
    if (!action_label.empty()) {
        const auto action_text = component_detail::calc_text(action_label);
        action_w = std::min(std::max(design::metrics.button_min_width * s, action_text.x + 2.f * design::metrics.button_padding_x * s),
            std::max(1.f, width - 2 * pad_x - stripe));
        action_h = design::metrics.compact_height * s;
    }
    const bool inline_action = !action_label.empty() && action_w <= width * 0.35f;
    const float text_room = std::max(1.f, width - 2 * pad_x - stripe - (inline_action ? action_w + gap : 0.f));
    float title_h = 0.f, body_h = 0.f;
    if (!title.empty()) { design::Heading h; title_h = component_detail::calc_text(title, text_room).y; }
    if (!body.empty()) { design::Caption c; body_h = component_detail::calc_text(body, text_room).y; }

    float content_h = title_h + (title_h > 0 && body_h > 0 ? design::spacing.xs * s : 0.f) + body_h;
    if (!action_label.empty() && !inline_action) content_h += gap + action_h;
    if (inline_action) content_h = std::max(content_h, action_h);
    const float total_h = 2.f * pad_y + content_h;

    const auto at = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    component_detail::draw_box(draw, at, {at.x + width, at.y + total_h},
        component_detail::u32(colors.background), component_detail::u32(colors.border), radius, design::metrics.border * s);
    draw->AddRectFilled(at, {at.x + stripe, at.y + total_h}, component_detail::u32(colors.stripe), radius, ImDrawFlags_RoundCornersLeft);

    ImGui::PushID(id);
    ImGui::BeginGroup();
    float cursor_y = at.y + pad_y;
    const float text_x = at.x + stripe + pad_x;
    if (!title.empty()) {
        design::Heading h;
        const ImVec4 clip{text_x, cursor_y, text_x + text_room, cursor_y + title_h};
        component_detail::add_text(draw, {text_x, cursor_y}, component_detail::u32(p.text_primary), title, &clip, text_room);
        component_detail::log_text({text_x, cursor_y}, title);
        cursor_y += title_h + (body_h > 0 ? design::spacing.xs * s : 0.f);
    }
    if (!body.empty()) {
        design::Caption c;
        const ImVec4 clip{text_x, cursor_y, text_x + text_room, cursor_y + body_h};
        component_detail::add_text(draw, {text_x, cursor_y}, component_detail::u32(p.text_secondary), body, &clip, text_room);
        component_detail::log_text({text_x, cursor_y}, body);
    }
    bool clicked = false;
    if (!action_label.empty()) {
        const float clamped_w = std::min(action_w, std::max(1.f, width - 2.f * pad_x - stripe));
        const float bx = inline_action ? std::max(text_x, at.x + width - pad_x - clamped_w) : text_x;
        const float by = inline_action ? at.y + (total_h - action_h) * .5f : at.y + total_h - pad_y - action_h;
        ImGui::SetCursorScreenPos({bx, by});
        design::CompactActions compact;
        clicked = component_detail::literal_button("##action", action_label, design::Action::Secondary,
            std::min(design::metrics.button_min_width * s, clamped_w));
    }
    ImGui::SetCursorScreenPos({at.x, at.y + total_h});
    ImGui::Dummy({width, 0.f});
    ImGui::EndGroup();
    ImGui::PopID();
    observe(id);
    const ImRect rect{at, {at.x + width, at.y + total_h}};
    if (!title.empty()) {
        const std::string traced(title);
        trace_layout(LayoutKind::Caption, traced.c_str(), Icon::Info, &rect);
    }
    if (!body.empty()) {
        const std::string traced(body);
        trace_layout(LayoutKind::Caption, traced.c_str(), Icon::Info, &rect);
    }
    return clicked;
}

inline bool EmptyState(const char* id, Icon icon, std::string_view title, std::string_view description,
        std::string_view primary_action = {}) {
    if (ImGui::GetCurrentWindow()->SkipItems) return false;
    const float s = design::scale();
    const float width = available();
    const float pad = design::spacing.xl * s;
    const float icon_box = 36.f * s;
    const float text_max = std::max(1.f, width - 2.f * pad);
    const auto& p = design::colors();

    ImGui::PushID(id);
    ImGui::BeginGroup();
    const float start_x = ImGui::GetCursorScreenPos().x;
    const float local_start_x = ImGui::GetCursorPosX();
    ImGui::Dummy({width, pad * .5f});
    const auto icon_pos = ImGui::GetCursorScreenPos();
    const float ix = start_x + (width - icon_box) * .5f;
    ImGui::Dummy({icon_box, icon_box});
    draw_icon(icon, {ix, icon_pos.y}, {ix + icon_box, icon_pos.y + icon_box}, component_detail::u32(p.text_muted));

    auto draw_centered = [&](std::string_view text, float gap_y) {
        const auto sz = component_detail::calc_text(text, text_max);
        ImGui::SetCursorScreenPos({start_x + std::max(pad, (width - sz.x) * .5f), ImGui::GetCursorScreenPos().y + gap_y});
        ImGui::PushTextWrapPos(local_start_x + width - pad);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopTextWrapPos();
    };
    if (!title.empty()) { design::Heading h; draw_centered(title, design::spacing.sm * s); }
    if (!description.empty()) {
        design::Caption c;
        ImGui::PushStyleColor(ImGuiCol_Text, design::color(p.text_secondary));
        draw_centered(description, design::spacing.xs * s);
        ImGui::PopStyleColor();
    }
    bool clicked = false;
    if (!primary_action.empty()) {
        const float min_w = design::metrics.button_min_width * s;
        const float btn_w = std::min(std::max(min_w, component_detail::calc_text(primary_action).x + 2.f * design::metrics.button_padding_x * s), text_max);
        ImGui::SetCursorScreenPos({start_x + (width - btn_w) * .5f, ImGui::GetCursorScreenPos().y + design::spacing.md * s});
        clicked = component_detail::literal_button("##cta", primary_action, design::Action::Primary, min_w);
    }
    ImGui::SetCursorScreenPos({start_x, ImGui::GetCursorScreenPos().y});
    ImGui::Dummy({width, pad * .5f});
    ImGui::EndGroup();
    ImGui::PopID();
    observe(id);
    if (!title.empty()) {
        const std::string traced(title);
        trace_layout(LayoutKind::Caption, traced.c_str());
    }
    if (!description.empty()) {
        const std::string traced(description);
        trace_layout(LayoutKind::Caption, traced.c_str());
    }
    return clicked;
}

inline bool BeginSectionCard(const char* id, std::string_view title = {}, std::string_view subtitle = {}) {
    auto* window = ImGui::GetCurrentWindow();
    const bool visible = !window->SkipItems;
    const float s = design::scale();
    const float pad = design::spacing.lg * s;
    component_detail::CardFrame frame{};
    frame.open = visible;
    frame.padding = pad;
    frame.start_x = ImGui::GetCursorScreenPos().x;
    frame.full_width = available();
    frame.work_max_x = window->WorkRect.Max.x;
    frame.content_max_x = window->ContentRegionRect.Max.x;
    if (!visible) {
        component_detail::card_stack.push_back(std::move(frame));
        return false;
    }

    ImGui::PushID(id);
    ImGui::BeginGroup();
    frame.splitter = std::make_unique<ImDrawListSplitter>();
    frame.splitter->Split(ImGui::GetWindowDrawList(), 2);
    frame.splitter->SetCurrentChannel(ImGui::GetWindowDrawList(), 1);
    component_detail::card_stack.push_back(std::move(frame));
    window->WorkRect.Max.x = std::max(window->WorkRect.Min.x + 1.f, window->WorkRect.Max.x - pad);
    window->ContentRegionRect.Max.x = std::max(window->ContentRegionRect.Min.x + 1.f, window->ContentRegionRect.Max.x - pad);
    ImGui::Dummy({1.f, pad});
    ImGui::Indent(pad);
    auto wrapped = [](std::string_view text) {
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopTextWrapPos();
    };
    if (!title.empty()) { design::Heading h; wrapped(title); }
    if (!subtitle.empty()) {
        design::Caption c;
        ImGui::PushStyleColor(ImGuiCol_Text, design::color(design::colors().text_secondary));
        wrapped(subtitle);
        ImGui::PopStyleColor();
    }
    if (!title.empty() || !subtitle.empty()) ImGui::Dummy({1.f, design::spacing.xs * s});
    return true;
}

inline void EndSectionCard() {
    IM_ASSERT(!component_detail::card_stack.empty());
    auto frame = std::move(component_detail::card_stack.back());
    component_detail::card_stack.pop_back();
    if (!frame.open) return;

    auto* window = ImGui::GetCurrentWindow();
    const float s = design::scale();
    ImGui::Unindent(frame.padding);
    ImGui::Dummy({1.f, frame.padding});
    window->WorkRect.Max.x = frame.work_max_x;
    window->ContentRegionRect.Max.x = frame.content_max_x;
    ImGui::EndGroup();
    const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const ImVec2 card_lo{frame.start_x, lo.y};
    const ImVec2 card_hi{std::max(frame.start_x + frame.full_width, hi.x), hi.y};
    auto* draw = ImGui::GetWindowDrawList();
    frame.splitter->SetCurrentChannel(draw, 0);
    const auto& p = design::colors();
    component_detail::draw_box(draw, card_lo, card_hi, component_detail::u32(p.bg_tertiary),
        component_detail::u32(design::state.contrast ? p.border : p.border_subtle),
        design::metrics.panel_radius * s, design::metrics.border * s);
    frame.splitter->Merge(draw);
    ImGui::PopID();
    observe("section-card");
}

// --- Interactive controls & readouts ---

inline bool SegmentedControl(const char* id, const std::vector<std::string_view>& options, int* current) {
    if (ImGui::GetCurrentWindow()->SkipItems || options.empty() || !current) return false;
    const float s = design::scale();
    const auto& p = design::colors();
    const float height = design::metrics.control_height * s;
    const float outer_pad = 2.f * s;
    const float seg_h = std::max(1.f, height - 2.f * outer_pad);
    const float total_w = available();
    const float radius = design::metrics.button_radius * s;
    const float inner_radius = std::max(design::metrics.control_radius * s, radius - outer_pad * .5f);
    const float stroke = design::metrics.border * s;
    const auto at = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    component_detail::draw_box(draw, at, {at.x + total_w, at.y + height}, component_detail::u32(p.bg_input),
        component_detail::u32(design::state.contrast ? p.border : p.border_subtle), radius, stroke);

    bool changed = false;
    const float seg_w = std::max(1.f, total_w - 2.f * outer_pad) / static_cast<float>(options.size());
    ImGui::PushID(id);
    ImGui::BeginGroup();
    for (std::size_t i = 0; i < options.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const float x0 = at.x + outer_pad + static_cast<float>(i) * seg_w;
        const float x1 = i + 1 == options.size() ? at.x + total_w - outer_pad : x0 + seg_w;
        const float y0 = at.y + outer_pad, y1 = y0 + seg_h;
        ImGui::SetCursorScreenPos({x0, y0});
        const bool selected = *current == static_cast<int>(i);
        const std::string seg_label(options[i]);
        const bool hit = ImGui::InvisibleButton("##seg", {std::max(1.f, x1 - x0), seg_h});
        if (accessible_button(seg_label.c_str(), hit) && !selected) {
            *current = static_cast<int>(i);
            changed = true;
        }
        const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
        if (selected) {
            const auto fill = design::state.contrast ? design::state.contrast->highlight : p.bg_elevated;
            const auto edge = design::state.contrast ? design::state.contrast->highlight_text : p.border_light;
            component_detail::draw_box(draw, {x0, y0}, {x1, y1}, component_detail::u32(fill), component_detail::u32(edge), inner_radius, stroke);
        } else if (hovered) {
            draw->AddRectFilled({x0, y0}, {x1, y1}, component_detail::u32(p.bg_hover), inner_radius);
        }
        if (focused) draw->AddRect({x0, y0}, {x1, y1}, component_detail::u32(p.accent_hover), inner_radius, 0, stroke);
        const auto text_sz = component_detail::calc_text(options[i]);
        const ImVec4 clip{x0 + 4.f * s, y0, x1 - 4.f * s, y1};
        const ImVec2 label_pos{std::max(clip.x, x0 + (x1 - x0 - text_sz.x) * .5f), y0 + (seg_h - text_sz.y) * .5f};
        component_detail::add_text(draw, label_pos,
            component_detail::u32(component_detail::hover_fg(p, selected || hovered)), options[i], &clip);
        component_detail::log_text(label_pos, options[i]);
        trace_layout(LayoutKind::TextButton, seg_label.c_str());
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos({at.x, at.y + height});
    ImGui::Dummy({total_w, 0.f});
    ImGui::EndGroup();
    ImGui::PopID();
    observe(id);
    return changed;
}

inline bool PropertyRow(const char* id, std::string_view label, std::string_view value,
        bool copyable = false, bool wrap_value = false) {
    if (ImGui::GetCurrentWindow()->SkipItems) return false;
    const float s = design::scale();
    const auto& p = design::colors();
    const float room = available();
    const float gap = design::spacing.md * s;
    const float copy_w = copyable ? design::metrics.compact_height * s : 0.f;
    const float copy_reserve = copyable ? copy_w + design::spacing.xs * s : 0.f;
    const float col = std::min(design::metrics.label_width * s, room * 0.42f);
    const float height = std::max(design::metrics.compact_height * s, ImGui::GetFrameHeight());
    const float line_h = ImGui::GetFontSize();
    const auto at = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();

    ImGui::PushID(id);
    ImGui::BeginGroup();

    float total_h = height;
    const bool stack_multiline = wrap_value && (room < 220.f * s || component_detail::calc_text(label).x > col);
    if (!wrap_value) {
        const float text_y = at.y + (height - line_h) * .5f;
        const float val_x = at.x + col + gap;
        const float val_room = std::max(1.f, at.x + room - copy_reserve - val_x);
        component_detail::clipped_property_text(draw, at, col, height, text_y, p.text_secondary, label);
        component_detail::clipped_property_text(draw, {val_x, at.y}, val_room, height, text_y, p.text_primary, value);
        component_detail::log_text(at, label);
        component_detail::log_text({val_x, at.y}, value);
    } else if (stack_multiline) {
        const float key_wrap = std::max(1.f, room - copy_reserve);
        const float val_wrap = std::max(1.f, room);
        const ImVec2 key_sz = component_detail::calc_text(label, key_wrap);
        const ImVec2 val_sz = component_detail::calc_text(value, val_wrap);
        const float pad_top = std::max(0.f, (height - line_h) * .25f);
        const float key_row_h = std::max(key_sz.y + 2.f * pad_top, copyable ? height : line_h + 2.f * pad_top);
        const ImVec4 key_clip{at.x, at.y, at.x + key_wrap, at.y + key_row_h};
        component_detail::add_text(draw, {at.x, at.y + pad_top}, component_detail::u32(p.text_secondary), label, &key_clip, key_wrap);
        const float val_y = at.y + key_row_h + design::spacing.xs * s;
        const ImVec4 val_clip{at.x, val_y, at.x + val_wrap, val_y + val_sz.y + pad_top};
        component_detail::add_text(draw, {at.x, val_y}, component_detail::u32(p.text_primary), value, &val_clip, val_wrap);
        total_h = (val_y - at.y) + val_sz.y + pad_top;
        component_detail::log_text(at, label);
        component_detail::log_text({at.x, val_y}, value);
    } else {
        const float pad_top = std::max(0.f, (height - line_h) * .5f);
        const float key_wrap = std::max(1.f, col);
        const float val_x = at.x + col + gap;
        const float val_wrap = std::max(1.f, at.x + room - copy_reserve - val_x);
        const ImVec2 key_sz = component_detail::calc_text(label, key_wrap);
        const ImVec2 val_sz = component_detail::calc_text(value, val_wrap);
        total_h = std::max({height, key_sz.y + 2.f * pad_top, val_sz.y + 2.f * pad_top});
        const ImVec4 key_clip{at.x, at.y, at.x + key_wrap, at.y + total_h};
        const ImVec4 val_clip{val_x, at.y, val_x + val_wrap, at.y + total_h};
        component_detail::add_text(draw, {at.x, at.y + pad_top}, component_detail::u32(p.text_secondary), label, &key_clip, key_wrap);
        component_detail::add_text(draw, {val_x, at.y + pad_top}, component_detail::u32(p.text_primary), value, &val_clip, val_wrap);
        component_detail::log_text(at, label);
        component_detail::log_text({val_x, at.y + pad_top}, value);
    }

    bool copied = false;
    if (copyable && component_detail::icon_button("##copy", "Copy", {at.x + room - copy_w, at.y}, {copy_w, height},
            Icon::Copy, .8f, component_detail::hover_fg(p, true), "copy-property")) {
        const std::string null_terminated(value);
        ImGui::SetClipboardText(null_terminated.c_str());
        copied = true;
    }
    ImGui::SetCursorScreenPos({at.x, at.y + total_h});
    ImGui::Dummy({room, 0.f});
    ImGui::EndGroup();
    ImGui::PopID();
    observe(id);
    {
        const ImRect rect{at, {at.x + room, at.y + total_h}};
        const std::string traced = std::string(label) + ": " + std::string(value);
        trace_layout(LayoutKind::Caption, traced.c_str(), Icon::Info, &rect);
    }
    return copied;
}

inline bool InlineProgress(const char* id, std::string_view label, float fraction,
        std::string_view detail = {}, bool cancellable = false) {
    if (ImGui::GetCurrentWindow()->SkipItems) return false;
    const float s = design::scale();
    const auto& p = design::colors();
    const float width = available();
    const float cancel_w = cancellable ? design::metrics.compact_height * s : 0.f;
    const float track_h = 4.f * s;
    const float track_gap = design::spacing.sm * s;
    const float row_h = std::max(ImGui::GetFontSize(), cancel_w);
    const auto at = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();

    ImGui::PushID(id);
    ImGui::BeginGroup();
    const float text_end = at.x + width - (cancellable ? cancel_w + design::spacing.xs * s : 0.f);
    float detail_w = 0.f;
    if (!detail.empty()) {
        design::Caption c;
        const auto sz = component_detail::calc_text(detail);
        detail_w = std::min(sz.x, std::max(0.f, (text_end - at.x) * 0.45f));
        const float dx = text_end - detail_w;
        const ImVec4 clip{dx, at.y, text_end, at.y + row_h};
        const ImVec2 detail_pos{dx, at.y + (row_h - sz.y) * .5f};
        component_detail::add_text(draw, detail_pos, component_detail::u32(p.text_secondary), detail, &clip);
        component_detail::log_text(detail_pos, detail);
    }
    if (!label.empty()) {
        const float max_x = text_end - (detail_w > 0.f ? detail_w + design::spacing.md * s : 0.f);
        const ImVec4 clip{at.x, at.y, std::max(at.x + 1.f, max_x), at.y + row_h};
        const ImVec2 label_pos{at.x, at.y + (row_h - ImGui::GetFontSize()) * .5f};
        component_detail::add_text(draw, label_pos, component_detail::u32(p.text_primary), label, &clip);
        component_detail::log_text(label_pos, label);
    }

    const bool cancelled = cancellable && component_detail::icon_button("##cancel", "Cancel",
        {at.x + width - cancel_w, at.y}, {cancel_w, row_h}, Icon::Stop, .75f,
        design::state.contrast ? design::state.contrast->highlight_text : p.error, "cancel-progress");

    const float track_y = at.y + row_h + track_gap;
    const float track_radius = track_h * .5f;
    if (design::state.contrast) {
        component_detail::draw_box(draw, {at.x, track_y}, {at.x + width, track_y + track_h},
            component_detail::u32(design::state.contrast->window), component_detail::u32(design::state.contrast->text),
            track_radius, design::metrics.border * s);
    } else {
        draw->AddRectFilled({at.x, track_y}, {at.x + width, track_y + track_h}, component_detail::u32(p.border_subtle), track_radius);
    }
    const ImU32 fill_col = component_detail::u32(design::state.contrast ? design::state.contrast->highlight : p.accent);
    if (fraction >= 0.f) {
        const float clamped = std::clamp(fraction, 0.f, 1.f);
        if (clamped > 0.f) {
            draw->AddRectFilled({at.x, track_y}, {at.x + std::max(track_h, width * clamped), track_y + track_h},
                fill_col, track_radius);
        }
    } else {
        const float span = std::max(track_h * 3.f, width * 0.25f);
        const float phase = std::fmod(static_cast<float>(ImGui::GetTime()) * 0.65f, 1.f);
        const float x0 = at.x + (width - span) * phase;
        draw->AddRectFilled({x0, track_y}, {std::min(at.x + width, x0 + span), track_y + track_h}, fill_col, track_radius);
    }
    ImGui::SetCursorScreenPos({at.x, track_y + track_h});
    ImGui::Dummy({width, 0.f});
    ImGui::EndGroup();
    ImGui::PopID();
    observe(id);
    if (!label.empty()) {
        const ImRect rect{at, {at.x + width, track_y + track_h}};
        const std::string traced(label);
        trace_layout(LayoutKind::Caption, traced.c_str(), Icon::Info, &rect);
    }
    return cancelled;
}

inline bool DisclosureSection(const char* id, std::string_view title, bool* open, std::string_view badge = {}) {
    if (ImGui::GetCurrentWindow()->SkipItems || !open) return false;
    const float s = design::scale();
    const auto& p = design::colors();
    const float width = available();
    const float height = design::metrics.section_height * s;
    const auto at = ImGui::GetCursorScreenPos();

    ImGui::PushID(id);
    const std::string title_label(title);
    const bool hit = ImGui::InvisibleButton("##disclosure", {width, height});
    if (accessible_button(title_label.c_str(), hit)) *open = !*open;
    const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
    auto* draw = ImGui::GetWindowDrawList();
    const float radius = design::metrics.control_radius * s;
    if (hovered) draw->AddRectFilled(at, {at.x + width, at.y + height}, component_detail::u32(p.bg_hover), radius);
    if (focused) draw->AddRect(at, {at.x + width, at.y + height}, component_detail::u32(p.accent_hover), radius, 0, design::metrics.border * s);

    const float chev_sz = std::min(height - 4.f * s, 14.f * s);
    const float chev_x = at.x + design::spacing.xs * s;
    const float chev_y = at.y + (height - chev_sz) * .5f;
    const bool hc_hover = hovered && design::state.contrast.has_value();
    const auto sec_fg = hc_hover ? design::state.contrast->highlight_text : p.text_secondary;
    const auto pri_fg = hc_hover ? design::state.contrast->highlight_text : p.text_primary;
    draw_icon(*open ? Icon::ChevronDown : Icon::ChevronRight, {chev_x, chev_y}, {chev_x + chev_sz, chev_y + chev_sz},
        component_detail::u32(sec_fg));

    float badge_reserve = 0.f;
    if (!badge.empty()) {
        design::Caption c;
        const auto bsz = component_detail::calc_text(badge);
        const float bw = bsz.x + design::spacing.lg * s;
        const float bh = ImGui::GetFontSize() + design::spacing.xs * s;
        const float bx = at.x + width - bw - design::spacing.xs * s;
        const float by = at.y + (height - bh) * .5f;
        component_detail::draw_box(draw, {bx, by}, {bx + bw, by + bh},
            component_detail::u32(hc_hover ? design::state.contrast->highlight : p.bg_tertiary),
            component_detail::u32(hc_hover ? design::state.contrast->highlight_text : p.border_light),
            radius, design::metrics.border * s);
        component_detail::add_text(draw, {bx + (bw - bsz.x) * .5f, by + (bh - bsz.y) * .5f},
            component_detail::u32(sec_fg), badge);
        badge_reserve = bw + design::spacing.md * s;
    }

    {
        design::Heading h;
        const float tx = chev_x + chev_sz + design::spacing.sm * s;
        const ImVec4 clip{tx, at.y, std::max(tx + 1.f, at.x + width - badge_reserve), at.y + height};
        const ImVec2 title_pos{tx, at.y + (height - ImGui::GetFontSize()) * .5f};
        component_detail::add_text(draw, title_pos,
            component_detail::u32(pri_fg), title, &clip);
        component_detail::log_text(title_pos, title);
    }
    draw->AddLine({at.x, at.y + height - s}, {at.x + width, at.y + height - s}, component_detail::u32(p.border_subtle), s);
    trace_layout(LayoutKind::Separator, title_label.c_str());
    ImGui::PopID();
    return *open;
}

struct FindBarState {
    char query[256]{};
    bool case_sensitive = false;
    bool focus_requested = false;
};

enum class FindBarAction { None, QueryChanged, Next, Previous, Close };

inline FindBarAction FindBar(const char* id, FindBarState& state, int match_index = 0, int match_count = 0,
        std::string_view placeholder = "Find", std::string_view status_override = {},
        std::string_view no_results_label = "No results", std::string_view of_separator = " of ") {
    if (ImGui::GetCurrentWindow()->SkipItems) return FindBarAction::None;
    const float s = design::scale();
    const auto& p = design::colors();
    const float full_w = available();
    const float pad_x = std::min(design::spacing.md * s, full_w * 0.1f);
    const float pad_y = design::spacing.sm * s;
    const float gap = design::spacing.xs * s;
    const float avail_inner = std::max(1.f, full_w - 2.f * pad_x);
    const float eff_btn = std::clamp((avail_inner - 24.f * s - 4.f * gap) * 0.25f, 8.f * s, design::metrics.compact_height * s);
    const float row_h = std::max(eff_btn, ImGui::GetFrameHeight());
    const float total_h = row_h + 2.f * pad_y;
    const float stroke = design::metrics.border * s;
    const auto at = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();

    component_detail::draw_box(draw, at, {at.x + full_w, at.y + total_h}, component_detail::u32(p.bg_tertiary),
        component_detail::u32(design::state.contrast ? p.border : p.border_light), design::metrics.panel_radius * s, stroke);

    std::string readout;
    const bool has_query = state.query[0] != '\0';
    if (!status_override.empty()) readout = std::string(status_override);
    else if (match_count > 0) readout = std::to_string(std::max(1, match_index)) + std::string(of_separator) + std::to_string(match_count);
    else if (has_query) readout = std::string(no_results_label);

    float readout_w = 0.f;
    if (!readout.empty()) { design::Caption c; readout_w = component_detail::calc_text(readout).x; }

    const float controls_w = 4.f * eff_btn + 3.f * gap;
    const float readout_gap = design::spacing.md * s;
    const bool show_readout = !readout.empty() && (avail_inner - controls_w - readout_w - 2.f * readout_gap) >= 90.f * s;
    const bool show_controls = avail_inner >= controls_w + 16.f * s;
    const float reserved_right = show_controls ? controls_w + (show_readout ? readout_w + 2.f * readout_gap : gap) : 0.f;
    const float input_w = std::max(1.f, avail_inner - reserved_right);

    FindBarAction action = FindBarAction::None;
    ImGui::PushID(id);
    ImGui::BeginGroup();

    const float input_x = at.x + pad_x;
    const float input_y = at.y + pad_y + (row_h - ImGui::GetFrameHeight()) * .5f;
    ImGui::SetCursorScreenPos({input_x, input_y});
    if (state.focus_requested) {
        ImGui::SetKeyboardFocusHere();
        state.focus_requested = false;
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, design::color(p.bg_input));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, design::color(p.bg_input));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, design::color(p.bg_input));
    ImGui::PushStyleColor(ImGuiCol_Border, design::color(design::state.contrast ? p.border : p.border_light));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, design::metrics.control_radius * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, stroke);
    ImGui::SetNextItemWidth(input_w);
    const std::string ph(placeholder);
    const std::string before_query(state.query);
    const bool submitted = ImGui::InputTextWithHint("##query", ph.c_str(), state.query, sizeof(state.query),
        ImGuiInputTextFlags_EnterReturnsTrue);
    const bool a11y_changed = accessible_text_edit(ph.c_str(), state.query, sizeof(state.query), false,
        ImGuiInputTextFlags_EnterReturnsTrue, false, ph.c_str());
    if (submitted) {
        action = FindBarAction::Next;
    } else if (before_query != state.query || a11y_changed) {
        action = FindBarAction::QueryChanged;
    }
    if (ImGui::IsItemActive() || ImGui::IsItemFocused()) {
        draw->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
            component_detail::u32(design::state.contrast ? p.border : p.accent),
            design::metrics.control_radius * s, 0, stroke);
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);

    if (show_controls) {
        float cursor_x = input_x + input_w + (show_readout ? readout_gap : gap);
        if (show_readout) {
            design::Caption c;
            const auto sz = component_detail::calc_text(readout);
            const ImU32 col = component_detail::u32(match_count == 0 && has_query ? p.error : p.text_secondary);
            const ImVec4 clip{cursor_x, at.y + pad_y, cursor_x + readout_w, at.y + pad_y + row_h};
            component_detail::add_text(draw, {cursor_x, at.y + pad_y + (row_h - sz.y) * .5f}, col, readout, &clip);
            cursor_x += readout_w + readout_gap;
        }

        auto square_btn = [&](const char* btn_id, const char* accessible_label, bool active_toggle, auto&& render_glyph) {
            const float by = at.y + pad_y + (row_h - eff_btn) * .5f;
            ImGui::SetCursorScreenPos({cursor_x, by});
            const bool hit = accessible_button(accessible_label, ImGui::InvisibleButton(btn_id, {eff_btn, eff_btn}));
            const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
            const float r = design::metrics.button_radius * s;
            if (active_toggle) {
                const auto fill = design::state.contrast ? design::state.contrast->highlight : p.bg_elevated;
                const auto edge = design::state.contrast ? design::state.contrast->highlight_text : p.accent;
                component_detail::draw_box(draw, {cursor_x, by}, {cursor_x + eff_btn, by + eff_btn},
                    component_detail::u32(fill), component_detail::u32(edge), r, stroke);
            } else if (hovered) {
                draw->AddRectFilled({cursor_x, by}, {cursor_x + eff_btn, by + eff_btn}, component_detail::u32(p.bg_hover), r);
            }
            if (focused) draw->AddRect({cursor_x, by}, {cursor_x + eff_btn, by + eff_btn}, component_detail::u32(p.accent_hover), r, 0, stroke);
            render_glyph(cursor_x, by, component_detail::u32(component_detail::hover_fg(p, active_toggle || hovered)));
            cursor_x += eff_btn + gap;
            return hit;
        };

        if (square_btn("##case", "Match case", state.case_sensitive, [&](float bx, float by, ImU32 fg) {
            design::Caption c;
            const std::string_view aa = "Aa";
            const auto sz = component_detail::calc_text(aa);
            const ImVec4 clip{bx + 1.f, by, bx + eff_btn - 1.f, by + eff_btn};
            component_detail::add_text(draw, {bx + std::max(1.f, (eff_btn - sz.x) * .5f), by + (eff_btn - sz.y) * .5f}, fg, aa, &clip);
            trace_layout(LayoutKind::TextButton, "find-case");
        })) {
            state.case_sensitive = !state.case_sensitive;
            if (action == FindBarAction::None) action = FindBarAction::QueryChanged;
        }

        auto draw_icon_btn = [&](const char* btn_id, const char* accessible_label, Icon icon, const char* trace_id) {
            return square_btn(btn_id, accessible_label, false, [&](float bx, float by, ImU32 fg) {
                const float inset = (eff_btn - std::min(eff_btn, design::metrics.icon_canvas * s * .75f)) * .5f;
                draw_icon(icon, {bx + inset, by + inset}, {bx + eff_btn - inset, by + eff_btn - inset}, fg);
                trace_layout(LayoutKind::Icon, trace_id, icon);
            });
        };

        if (draw_icon_btn("##prev", "Previous match", Icon::Up, "find-prev")) action = FindBarAction::Previous;
        if (draw_icon_btn("##next", "Next match", Icon::Down, "find-next")) action = FindBarAction::Next;
        if (draw_icon_btn("##close", "Close", Icon::Close, "find-close")) action = FindBarAction::Close;
    }

    ImGui::SetCursorScreenPos({at.x, at.y + total_h});
    ImGui::Dummy({full_w, 0.f});
    ImGui::EndGroup();
    ImGui::PopID();
    observe(id);
    return action;
}

} // namespace qpx::ui
