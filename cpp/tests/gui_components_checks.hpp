#pragma once

#include "../gui_components.hpp"
#include "../gui_fonts.hpp"

#include <GLFW/glfw3.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace components_checks {
using namespace qpx;

inline void write_ppm(const std::filesystem::path& path, GLFWwindow* window) {
    int w = 0, h = 0;
    glfwGetFramebufferSize(window, &w, &h);
    std::vector<unsigned char> rgb(static_cast<std::size_t>(w) * h * 3);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << w << ' ' << h << "\n255\n";
    for (int y = h - 1; y >= 0; --y)
        file.write(reinterpret_cast<const char*>(rgb.data() + static_cast<std::size_t>(y) * w * 3), w * 3);
    check(bool(file), "Failed writing components capture");
}

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    check(glfwInit() != 0, "GLFW initialization failed for components check");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    auto* window = glfwCreateWindow(1280, 860, "Components showcase", nullptr, nullptr);
    check(window != nullptr, "Failed creating hidden window for components check");
    glfwMakeContextCurrent(window);
    glfwSwapInterval(0);

    const auto old_theme = ui::design::state;
    const auto old_language = ui::i18n::state;
    const auto old_trace = ui::layout_trace;

    auto* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ui::i18n::choose(0);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {1280, 860};
    io.DeltaTime = 1.f / 60.f;
    io.ConfigInputTrickleEventQueue = false;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    int max_tex = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    io.FontDefault = detail::configure_gui_fonts(*io.Fonts, max_tex);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    int segmented_choice = 0;
    bool disclosure_open = false;
    bool callout_clicked = false;
    bool empty_clicked = false;
    bool copied_clicked = false;
    bool cancel_clicked = false;
    ui::FindBarState find_state{};
    std::snprintf(find_state.query, sizeof(find_state.query), "nuclei");
    bool find_case_toggled = false;
    bool find_prev_clicked = false;
    bool find_next_clicked = false;
    bool find_close_clicked = false;

    ui::LayoutTrace trace;
    ui::layout_trace = &trace;

    ImVec2 banner_btn_pos{};
    ImVec2 seg_second_pos{};
    ImVec2 copy_btn_pos{};
    ImVec2 cancel_btn_pos{};
    ImVec2 disclosure_pos{};
    ImVec2 empty_cta_pos{};
    ImVec2 find_case_pos{};
    ImVec2 find_prev_pos{};
    ImVec2 find_next_pos{};
    ImVec2 find_close_pos{};

    auto draw_showcase = [&] {
        const auto& p = ui::design::colors();
        const float s = ui::design::scale();
        ImGui::SetNextWindowPos({0.f, 0.f}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({1280.f, 860.f}, ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::design::color(p.bg_primary));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24.f * s, 20.f * s});
        ImGui::Begin("Predesigned Building Blocks Showcase", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);

        {
            ui::design::Heading heading(18.f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("qupathxx Native Design Building Blocks");
        }
        ImGui::SameLine();
        ui::Badge("Dark/Light/HC", ui::Tone::Accent);
        ImGui::SameLine();
        ui::StatusPill("Native C++ Adapter", ui::Tone::Success);
        ImGui::SameLine();
        ui::Keycap("Ctrl+Shift+P");

        ImGui::Dummy({1.f, 6.f * s});
        const float col_w = (ImGui::GetContentRegionAvail().x - 20.f * s) * .5f;

        ImGui::BeginGroup();
        ImGui::PushItemWidth(col_w);
        ImGui::BeginChild("##left-col", {col_w, ImGui::GetContentRegionAvail().y}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
        if (ui::BeginSectionCard("card-badges", "Badges, Status Pills & Keycaps", "Single-token semantic surfaces with WCAG contrast")) {
            ui::Badge("Neutral", ui::Tone::Neutral);
            ImGui::SameLine();
            ui::Badge("Accent", ui::Tone::Accent);
            ImGui::SameLine();
            ui::Badge("Success", ui::Tone::Success);
            ImGui::SameLine();
            ui::Badge("Warning", ui::Tone::Warning);
            ImGui::SameLine();
            ui::Badge("Error", ui::Tone::Error);
            ImGui::SameLine();
            ui::Badge("Info", ui::Tone::Info);

            ImGui::Dummy({1.f, 4.f * s});
            ui::StatusPill("Ready", ui::Tone::Success);
            ImGui::SameLine();
            ui::StatusPill("Re-check", ui::Tone::Warning);
            ImGui::SameLine();
            ui::StatusPill("Failed", ui::Tone::Error);
            ImGui::SameLine();
            ui::Keycap("Ctrl+Alt+S");
            ImGui::SameLine();
            ui::Keycap("F1");
            ui::EndSectionCard();
        }

        ImGui::Dummy({1.f, 8.f * s});
        if (ui::BeginSectionCard("card-controls", "Segmented Control, Disclosure & Progress", "Interactive keyboard and pointer primitives")) {
            if (ui::SegmentedControl("mode-seg", {"Region", "Whole Slide", "Batch"}, &segmented_choice)) {
            }
            const auto seg_min = ImGui::GetItemRectMin(), seg_max = ImGui::GetItemRectMax();
            seg_second_pos = {seg_min.x + (seg_max.x - seg_min.x) * 0.5f, (seg_min.y + seg_max.y) * 0.5f};

            ImGui::Dummy({1.f, 4.f * s});
            ui::DisclosureSection("advanced-disc", "Advanced Sampling Options", &disclosure_open, "4");
            const auto disc_min = ImGui::GetItemRectMin(), disc_max = ImGui::GetItemRectMax();
            disclosure_pos = {disc_min.x + 40.f * s, (disc_min.y + disc_max.y) * 0.5f};
            if (disclosure_open) {
                ui::PropertyRow("prop-downsample", "Downsample", "1.00 px/um (native)");
                ui::PropertyRow("prop-overlap", "Tile overlap", "64 px");
            }

            ImGui::Dummy({1.f, 4.f * s});
            if (ui::InlineProgress("prog-tiles", "Computing cell intensity features", 0.64f, "64 / 100 tiles", true))
                cancel_clicked = true;
            const auto pmin = ImGui::GetItemRectMin(), pmax = ImGui::GetItemRectMax();
            cancel_btn_pos = {pmax.x - 10.f * s, pmin.y + 10.f * s};

            ImGui::Dummy({1.f, 4.f * s});
            ui::InlineProgress("prog-sync", "Indexing project sources", -1.f, "Scanning...");
            ui::EndSectionCard();
        }
        ImGui::EndChild();
        ImGui::PopItemWidth();
        ImGui::EndGroup();

        ImGui::SameLine(0.f, 20.f * s);

        ImGui::BeginGroup();
        ImGui::BeginChild("##right-col", {col_w, ImGui::GetContentRegionAvail().y}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
        if (ui::BeginSectionCard("card-banners", "Callouts & Metadata Rows", "Contextual guidance and clipboard-ready readouts")) {
            if (ui::CalloutBanner("callout-info", ui::Tone::Info, "Stain separation available",
                    "H&E matrix matches the saved project profile without altering source pixels.", "Apply profile"))
                callout_clicked = true;
            const auto cmin = ImGui::GetItemRectMin(), cmax = ImGui::GetItemRectMax();
            banner_btn_pos = {cmax.x - 52.f * s, (cmin.y + cmax.y) * 0.5f};

            ImGui::Dummy({1.f, 4.f * s});
            ui::CalloutBanner("callout-warn", ui::Tone::Warning, "Stale kept classification",
                "Annotation geometry changed after the last saved run; re-run or dismiss.");

            ImGui::Dummy({1.f, 4.f * s});
            if (ui::PropertyRow("prop-slide", "Active slide", "CMU-1-Small-Region.svs", true))
                copied_clicked = true;
            const auto rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
            copy_btn_pos = {rmax.x - 12.f * s, (rmin.y + rmax.y) * 0.5f};

            ui::PropertyRow("prop-long", "Source URI with very long key", "C:/datasets/histology/cohort_a/very_long_slide_identifier_0042.ome.tif");
            ui::PropertyRow("prop-sha", "Engine source SHA-256",
                "fa36994c3baf83a47b6ece38292529481446cd58ebbeebefe7660b550e800195", false, true);

            ImGui::Dummy({1.f, 4.f * s});
            switch (ui::FindBar("find-inline", find_state, 2, 14, "Find annotations", {}, "Aucun", " / ")) {
            case ui::FindBarAction::QueryChanged: find_case_toggled = true; break;
            case ui::FindBarAction::Previous: find_prev_clicked = true; break;
            case ui::FindBarAction::Next: find_next_clicked = true; break;
            case ui::FindBarAction::Close: find_close_clicked = true; break;
            case ui::FindBarAction::None: break;
            }
            const auto fmin = ImGui::GetItemRectMin(), fmax = ImGui::GetItemRectMax();
            const float fbtn = ui::design::metrics.compact_height * s;
            const float fgap = ui::design::spacing.xs * s;
            const float fpad = ui::design::spacing.md * s;
            const float fy = (fmin.y + fmax.y) * 0.5f;
            const float fclose_x = fmax.x - fpad - fbtn * 0.5f;
            find_close_pos = {fclose_x, fy};
            find_next_pos = {fclose_x - (fbtn + fgap), fy};
            find_prev_pos = {fclose_x - 2.f * (fbtn + fgap), fy};
            find_case_pos = {fclose_x - 3.f * (fbtn + fgap), fy};
            if (ImGui::BeginChild("##narrow-find", {120.f * s, 38.f * s}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
                ui::FindBarState narrow{};
                ui::FindBar("find-narrow", narrow, 1, 9, "Find");
            }
            ImGui::EndChild();
            ui::EndSectionCard();
        }

        ImGui::Dummy({1.f, 8.f * s});
        if (ui::BeginSectionCard("card-empty", "Empty State Welcome", "Focused zero-data entry point")) {
            if (ui::EmptyState("empty-annotations", ui::Icon::Annotations, "No annotations in this slide",
                    "Select a drawing tool from the slide toolbar or import GeoJSON / QuPath regions.", "New annotation"))
                empty_clicked = true;
            const auto emin = ImGui::GetItemRectMin(), emax = ImGui::GetItemRectMax();
            empty_cta_pos = {(emin.x + emax.x) * 0.5f, emax.y - 26.f * s};
            ui::EndSectionCard();
        }
        ImGui::EndChild();
        ImGui::EndGroup();

        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
    };

    auto step_frame = [&](int render_pass = 1) {
        for (int i = 0; i < render_pass; ++i) {
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            ui::begin_frame();
            ui::reset_workflow_trace();
            draw_showcase();
            ImGui::Render();
            check(ui::layout_stats.overflow_items == 0,
                "Components showcase overflow: " + ui::layout_stats.first_overflow);
            glViewport(0, 0, 1280, 860);
            const auto bg = ui::design::color(ui::design::colors().bg_primary);
            glClearColor(bg.x, bg.y, bg.z, 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
    };

    auto click_at = [&](ImVec2 pos) {
        io.AddMousePosEvent(pos.x, pos.y);
        step_frame(1);
        io.AddMouseButtonEvent(0, true);
        step_frame(1);
        io.AddMouseButtonEvent(0, false);
        step_frame(1);
    };

    // 1. Dark Modern showcase + interactive behavior checks
    ui::design::state.choice = ui::design::Theme::Dark;
    ui::design::state.contrast.reset();
    ui::design::apply(ImGui::GetStyle(), ui::design::Theme::Dark);
    step_frame(3);
    const auto has_trace = [&](ui::LayoutKind kind, std::string_view caption) {
        return std::any_of(trace.items.begin(), trace.items.end(), [&](const ui::LayoutItem& item) {
            return item.kind == kind && item.caption == caption;
        });
    };
    check(has_trace(ui::LayoutKind::TextButton, "Apply profile"), "CalloutBanner CTA trace missing visible label");
    check(has_trace(ui::LayoutKind::TextButton, "New annotation"), "EmptyState CTA trace missing visible label");
    check(has_trace(ui::LayoutKind::TextButton, "Region") &&
          has_trace(ui::LayoutKind::TextButton, "Whole Slide") &&
          has_trace(ui::LayoutKind::TextButton, "Batch"), "SegmentedControl trace missing segment labels");
    check(has_trace(ui::LayoutKind::Separator, "Advanced Sampling Options"), "DisclosureSection trace missing title");
    check(!has_trace(ui::LayoutKind::TextButton, "##action") &&
          !has_trace(ui::LayoutKind::TextButton, "##cta") &&
          !has_trace(ui::LayoutKind::TextButton, "segment"), "Hidden ID leaked into LayoutTrace");
    write_ppm(directory / "components-dark.ppm", window);
    glfwSwapBuffers(window);

    click_at(seg_second_pos);
    check(segmented_choice == 1, "SegmentedControl did not switch to second segment on click");
    click_at(disclosure_pos);
    check(disclosure_open, "DisclosureSection did not expand on click");
    click_at(banner_btn_pos);
    check(callout_clicked, "CalloutBanner action button did not fire");
    click_at(copy_btn_pos);
    check(copied_clicked && std::string(ImGui::GetClipboardText()) == "CMU-1-Small-Region.svs",
        "PropertyRow copy button did not copy exact property value");
    click_at(cancel_btn_pos);
    check(cancel_clicked, "InlineProgress cancel action did not fire");
    click_at(empty_cta_pos);
    check(empty_clicked, "EmptyState CTA button did not fire");
    click_at(find_case_pos);
    check(find_state.case_sensitive && find_case_toggled, "FindBar Aa toggle did not flip case sensitivity");
    click_at(find_prev_pos);
    check(find_prev_clicked, "FindBar previous match button did not fire");
    click_at(find_next_pos);
    check(find_next_clicked, "FindBar next match button did not fire");
    click_at(find_close_pos);
    check(find_close_clicked, "FindBar close button did not fire");
    io.AddMousePosEvent(-100.f, -100.f);

    // 2. Light Modern showcase
    segmented_choice = 0;
    disclosure_open = true;
    ui::design::state.choice = ui::design::Theme::Light;
    ui::design::state.contrast.reset();
    ui::design::apply(ImGui::GetStyle(), ui::design::Theme::Light);
    step_frame(3);
    write_ppm(directory / "components-light.ppm", window);
    glfwSwapBuffers(window);

    // 3. Windows High Contrast showcase
    const rmlui_visual::ContrastColors hc{0x0d1017, 0xffffff, 0x1e66f5, 0xffffff, 0xa0a8b8};
    ui::design::state.contrast = hc;
    ui::design::state.contrast_chrome = ui::design::contrast_palette(hc);
    ui::design::apply(ImGui::GetStyle(), ui::design::Theme::Dark, hc);
    step_frame(3);
    write_ppm(directory / "components-contrast.ppm", window);
    glfwSwapBuffers(window);

    // 4. Scaled 200% layout overflow sanity check
    ImGui::GetStyle().ScaleAllSizes(2.f);
    ImGui::GetStyle().FontSizeBase = ui::design::metrics.font_size * 2.f;
    ui::design::state.contrast.reset();
    ui::design::apply(ImGui::GetStyle(), ui::design::Theme::Dark);
    ImGui::GetStyle().ScaleAllSizes(2.f);
    ImGui::GetStyle().FontSizeBase = ui::design::metrics.font_size * 2.f;
    step_frame(2);

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext(ctx);
    glfwDestroyWindow(window);
    glfwTerminate();

    ui::layout_trace = old_trace;
    ui::i18n::state = old_language;
    ui::design::state = old_theme;
    std::cout << "Predesigned building blocks: all 11 primitives, interactive state, clipboard copy, Dark/Light/HighContrast, 200% DPI zero-overflow passed\n";
}

} // namespace components_checks
