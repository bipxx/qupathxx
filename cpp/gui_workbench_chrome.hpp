#pragma once

#include "gui_notifications.hpp"
#include "gui_quick_pick.hpp"
#include "gui_slide_navigation.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qpx::ui {

namespace chrome_detail {

inline void record_shell_button(const RmlShell& shell, const std::string& control_id, std::string_view command_id,
        const char* caption) {
    const auto box = shell.workbench().bounds(control_id);
    if (box.width <= 0 || box.height <= 0) return;
    const ImRect rect{{box.x, box.y}, {box.x + box.width, box.y + box.height}};
    const auto before = layout_trace->items.size();
    trace_layout(LayoutKind::TextButton, caption, Icon::Info, &rect);
    if (layout_trace->items.size() > before) layout_trace->items.back().command = std::string(command_id);
}

} // namespace chrome_detail

// Owns slide-canvas breadcrumb placement, activation handling, and the slide/annotation Quick Pick.
class SlideBreadcrumbs {
    enum class MenuMode { None, Slide, Annotations };

    GuiQuickPick menu_{"##Breadcrumb slide menu"};
    ShellRect anchor_{};
    MenuMode mode_ = MenuMode::None;
    static constexpr const char* mount_ = "slide-canvas";

public:
    enum class Activation { Project, Image, Annotations };

    struct AnnotationChoice {
        std::uint64_t id = 0;
        std::string title;
        std::string detail;
        bool selected = false;
    };

    struct MenuAction {
        enum class Kind { OpenImagePane, SelectSlide, OpenAnnotationsPane, SelectAnnotation } kind = Kind::OpenImagePane;
        std::uint64_t target_id = 0;
    };

    bool annotations_menu_active() const { return menu_.active() && mode_ == MenuMode::Annotations; }

    void place(RmlShell& shell, const ShellRect& slot, std::string_view slide_label, std::size_t object_count) const {
        const std::string proj_label(i18n::text("Project"));
        const std::string ann_label = std::string(i18n::text("Annotations")) + " (" + std::to_string(object_count) + ")";
        shell.workbench().place_breadcrumbs(mount_, slot, {
            {"project", proj_label, proj_label, true},
            {"slide", std::string(slide_label), std::string(slide_label), true},
            {"annotations", ann_label, ann_label, true}
        });
        if (!layout_trace) return;
        LayoutSurface surface("slide/breadcrumbs");
        for (const char* seg : {"project", "slide", "annotations"})
            chrome_detail::record_shell_button(shell, rmlui_visual::breadcrumb_control_id(mount_, seg), seg, seg);
    }

    void hide(RmlShell& shell) const { shell.workbench().hide_breadcrumbs(mount_); }

    std::optional<Activation> handle_activation(RmlShell& shell, bool blocked,
            std::size_t image_count, std::size_t object_count) {
        const auto crumb = shell.workbench().take_breadcrumb_activation(mount_);
        if (!crumb || blocked) return {};
        if (*crumb == "project") return Activation::Project;
        if (*crumb == "annotations") {
            if (object_count > 0) {
                mode_ = MenuMode::Annotations;
                anchor_ = shell.workbench().bounds(rmlui_visual::breadcrumb_control_id(mount_, "annotations"));
                menu_.request();
                return {};
            }
            return Activation::Annotations;
        }
        if (*crumb == "slide") {
            if (image_count > 1) {
                mode_ = MenuMode::Slide;
                anchor_ = shell.workbench().bounds(rmlui_visual::breadcrumb_control_id(mount_, "slide"));
                menu_.request();
                return {};
            }
            return Activation::Image;
        }
        return {};
    }

    std::optional<MenuAction> draw_menu(RmlShell& shell, const std::vector<ProjectImage>& images,
            std::uint64_t active_image, const SlideSession& session,
            const std::vector<AnnotationChoice>& annotations, bool blocked) {
        if (!menu_.active()) {
            mode_ = MenuMode::None;
            anchor_ = {};
            return {};
        }

        const auto parse_target = [](std::string_view choice, std::string_view prefix) -> std::optional<std::uint64_t> {
            if (choice.rfind(prefix, 0) != 0) return {};
            std::uint64_t target = 0;
            const auto* first = choice.data() + prefix.size();
            const auto* last = choice.data() + choice.size();
            const auto parsed = std::from_chars(first, last, target);
            if (parsed.ec == std::errc{} && parsed.ptr == last) return target;
            return {};
        };

        if (mode_ == MenuMode::Annotations) {
            std::vector<rmlui_visual::CommandContribution> choices;
            choices.reserve(annotations.size() + 1);
            std::vector<std::string> ids(annotations.size());
            for (std::size_t i = 0; i < annotations.size(); ++i) {
                const auto& a = annotations[i];
                ids[i] = "annotation/" + std::to_string(a.id);
                choices.push_back({ids[i], a.title, {}, {}, true, {}, {}, a.detail,
                    a.selected ? std::size_t{1} : std::size_t{0}});
            }
            choices.push_back({"open-annotations-pane", i18n::text("Annotations"), {}, {}, true});

            const auto ann_id = rmlui_visual::breadcrumb_control_id(mount_, "annotations");
            auto anchor = shell.workbench().bounds(ann_id);
            if (anchor.width <= 0 || anchor.height <= 0) anchor = anchor_;
            else anchor_ = anchor;

            const auto choice = menu_.draw(shell, choices, blocked, "Annotations", "No matches", anchor);
            if (!menu_.active()) {
                mode_ = MenuMode::None;
                anchor_ = {};
            }
            if (!choice) return {};
            if (*choice == "open-annotations-pane") return MenuAction{MenuAction::Kind::OpenAnnotationsPane, 0};
            if (const auto target = parse_target(*choice, "annotation/"))
                return MenuAction{MenuAction::Kind::SelectAnnotation, *target};
            return {};
        }

        std::vector<rmlui_visual::CommandContribution> choices;
        choices.reserve(images.size() + 1);
        std::vector<std::string> ids(images.size()), titles(images.size()), details(images.size());
        for (std::size_t i = 0; i < images.size(); ++i) {
            const auto& img = images[i];
            ids[i] = "slide/" + std::to_string(img.id);
            titles[i] = img.name + " (#" + std::to_string(img.id) + ")";
            details[i] = img.id == active_image
                ? std::string(i18n::text("Current image"))
                : (img.embedded ? std::string(i18n::text("Embedded RGB")) : img.source_path);
            choices.push_back({ids[i], titles[i], {}, {}, img.available, {},
                img.available ? "" : i18n::text("Missing file"), details[i], session.priority(img.id)});
        }
        choices.push_back({"open-image-pane", i18n::text("Image"), {}, {}, true});

        const auto slide_id = rmlui_visual::breadcrumb_control_id(mount_, "slide");
        auto anchor = shell.workbench().bounds(slide_id);
        if (anchor.width <= 0 || anchor.height <= 0) anchor = anchor_;
        else anchor_ = anchor;

        const auto choice = menu_.draw(shell, choices, blocked, "Image", "No matches", anchor);
        if (!menu_.active()) {
            mode_ = MenuMode::None;
            anchor_ = {};
        }
        if (!choice) return {};
        if (*choice == "open-image-pane") return MenuAction{MenuAction::Kind::OpenImagePane, 0};
        if (const auto target = parse_target(*choice, "slide/"))
            return MenuAction{MenuAction::Kind::SelectSlide, *target};
        return {};
    }
};

// Presents bottom-right workbench notice toasts (sticky Error/Warning; auto-dismissing Info/Success).
class WorkbenchNoticeOverlay {
    std::uint64_t dismissed_sequence_ = 0;
    std::uint64_t shown_sequence_ = 0;
    std::chrono::steady_clock::time_point shown_since_{};
    static constexpr auto transient_duration_ = std::chrono::milliseconds(4500);
    static constexpr const char* overlay_id_ = "workbench-notice";

public:
    template <class Fn>
    void handle_event(RmlShell& shell, Notifications& notifications, bool blocked, Fn&& show_activity) {
        const auto ev = shell.workbench().take_overlay_event();
        if (!ev || ev->overlay_id != overlay_id_ || blocked) return;
        if (const auto* current = notifications.current()) dismissed_sequence_ = current->sequence;
        if (ev->dismissed) return;
        if (ev->action_id == "dismiss-error") notifications.dismiss_errors();
        else if (ev->action_id == "activity") std::forward<Fn>(show_activity)();
    }

    void present(RmlShell& shell, const Notifications::Entry* notice, bool show, float width, float height) {
        auto& wb = shell.workbench();
        if (!show || !notice || notice->sequence == dismissed_sequence_) {
            wb.hide_overlay(overlay_id_);
            return;
        }
        const bool sticky = notice->notice.severity == Severity::Error || notice->notice.severity == Severity::Warning;
        const auto now = std::chrono::steady_clock::now();
        if (notice->sequence != shown_sequence_) {
            shown_sequence_ = notice->sequence;
            shown_since_ = now;
        }
        if (!sticky && (now - shown_since_) >= transient_duration_) {
            dismissed_sequence_ = notice->sequence;
            wb.hide_overlay(overlay_id_);
            return;
        }
        rmlui_visual::OverlayWidgetSpec toast;
        toast.id = overlay_id_;
        toast.title = i18n::text(notice->notice.source.c_str());
        const auto prefix = toast.title + ": ";
        toast.message = notice->text.rfind(prefix, 0) == 0 ? notice->text.substr(prefix.size()) : notice->text;
        toast.severity = notice->notice.severity == Severity::Error
            ? rmlui_visual::OverlaySeverity::Error
            : (notice->notice.severity == Severity::Warning
                ? rmlui_visual::OverlaySeverity::Warning
                : rmlui_visual::OverlaySeverity::Info);
        toast.anchor = rmlui_visual::OverlayAnchor::BottomRight;
        toast.dismissible = true;
        toast.actions.push_back({"activity", std::string(i18n::text("Activity")), false, true});
        if (notice->notice.severity == Severity::Error)
            toast.actions.push_back({"dismiss-error", std::string(i18n::text("Dismiss error")), true, true});
        wb.place_overlay(toast, {0.f, 0.f, width, std::max(1.f, height)});

        if (!layout_trace) return;
        LayoutSurface surface("workbench/overlay");
        const auto dismiss_id = rmlui_visual::overlay_control_id(overlay_id_);
        const auto activity_id = rmlui_visual::overlay_control_id(overlay_id_, "activity");
        chrome_detail::record_shell_button(shell, dismiss_id, dismiss_id, "Close");
        chrome_detail::record_shell_button(shell, activity_id, activity_id, i18n::text("Activity"));
        if (notice->notice.severity == Severity::Error) {
            const auto err_id = rmlui_visual::overlay_control_id(overlay_id_, "dismiss-error");
            chrome_detail::record_shell_button(shell, err_id, err_id, i18n::text("Dismiss error"));
        }
    }
};

// Anchored Status Bar zoom preset picker ("Fit image", 25%..800%, "Center on object").
class SlideZoomMenu {
    GuiQuickPick menu_{"##Status zoom menu"};
    ShellRect anchor_{};

public:
    struct Action {
        enum class Kind { Fit, SetZoom, CenterOnSelection } kind = Kind::Fit;
        double zoom = 1.0;
    };

    void request(const RmlShell& shell) {
        anchor_ = shell.workbench().bounds(rmlui_visual::status_control_id("zoom"));
        menu_.request();
    }

    std::optional<Action> draw(RmlShell& shell, double current_zoom, bool has_selection, bool blocked) {
        if (!menu_.active()) {
            anchor_ = {};
            return {};
        }
        struct Preset { double scale; const char* id; const char* title; };
        static constexpr std::array<Preset, 6> presets{{
            {0.25, "zoom/25", "25%"},
            {0.50, "zoom/50", "50%"},
            {1.00, "zoom/100", "100%"},
            {2.00, "zoom/200", "200%"},
            {4.00, "zoom/400", "400%"},
            {8.00, "zoom/800", "800%"},
        }};
        std::vector<rmlui_visual::CommandContribution> choices;
        choices.reserve(presets.size() + 2);
        choices.push_back({"zoom/fit", i18n::text("Fit image"), {}, {}, true});
        for (const auto& preset : presets) {
            const bool active = std::abs(current_zoom - preset.scale) < 0.01;
            choices.push_back({preset.id, preset.title, {}, {}, true, {}, {}, {},
                active ? std::size_t{1} : std::size_t{0}});
        }
        if (has_selection)
            choices.push_back({"zoom/center", i18n::text("Center on object"), {}, {}, true});

        const auto zoom_id = rmlui_visual::status_control_id("zoom");
        auto anchor = shell.workbench().bounds(zoom_id);
        if (anchor.width <= 0 || anchor.height <= 0) anchor = anchor_;
        else anchor_ = anchor;

        const auto choice = menu_.draw(shell, choices, blocked, "Zoom", "No matches", anchor);
        if (!menu_.active()) anchor_ = {};
        if (!choice) return {};
        if (*choice == "zoom/fit") return Action{Action::Kind::Fit, 1.0};
        if (*choice == "zoom/center") return Action{Action::Kind::CenterOnSelection, 1.0};
        if (choice->rfind("zoom/", 0) == 0) {
            unsigned percent = 0;
            const auto* first = choice->data() + 5;
            const auto* last = choice->data() + choice->size();
            const auto parsed = std::from_chars(first, last, percent);
            if (parsed.ec == std::errc{} && parsed.ptr == last && percent > 0)
                return Action{Action::Kind::SetZoom, static_cast<double>(percent) / 100.0};
        }
        return {};
    }
};

} // namespace qpx::ui
