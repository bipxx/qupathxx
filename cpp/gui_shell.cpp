#include "gui_shell.hpp"
#include "gui_fonts.hpp"
#include "gui_icon_coverage.hpp"
#include "gui_icons.hpp"
#include "gui_stylesheet.hpp"

#include <imgui_internal.h>
#include <rmlui_visual/workbench.hpp>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace qpx::ui {
namespace {
using rmlui_visual::Section;

struct ShellControl {
    const char* id;
    Icon icon;
    Section section = Section::Toolbar;
    unsigned required_since = 1;
};

constexpr ShellControl controls[] = {
    {"project", Icon::Project, Section::Activity},
    {"image", Icon::Image, Section::Activity},
    {"annotations", Icon::Annotations, Section::Activity},
    {"workflow", Icon::Workflow, Section::Activity},
    {"select", Icon::Select},
    {"rectangle", Icon::Rectangle},
    {"ellipse", Icon::Ellipse},
    {"polygon", Icon::Polygon},
    {"polyline", Icon::Polyline},
    {"points", Icon::Points},
    {"vertices", Icon::Vertices},
    {"hole", Icon::Hole},
    {"fit", Icon::Fit},
    {"undo", Icon::Undo},
    {"redo", Icon::Redo},
    {"spatial", Icon::Spatial},
    {"channels", Icon::Channels},
    {"objects", Icon::Eye, Section::Toolbar, 3},
    {"reset", Icon::Reset},
    {"settings", Icon::Gear, Section::Utility, 2},
};
static_assert(std::size(controls) == shell_command_count);
constexpr auto first_static_control = static_cast<std::size_t>(ShellCommand::Select);

const ShellControl* find_control(std::string_view id) {
    return std::find_if(std::begin(controls), std::end(controls),
        [&](const auto& control) { return control.id == id; });
}

std::uint64_t icon_revision() {
    const auto* atlas = ImGui::GetIO().Fonts->TexData;
    if (!atlas) return 0;
    return (std::uint64_t(atlas->UniqueID) << 32) |
        (std::uint64_t(atlas->Width) << 16) | std::uint64_t(atlas->Height);
}

rmlui_visual::IconMesh build_icon(std::string_view id, float width, float height, rmlui_visual::Color color) {
    const auto* control = find_control(id);
    if (control == std::end(controls)) return {};
    const auto* atlas = ImGui::GetIO().Fonts->TexData;
    if (!atlas) throw std::runtime_error("Icon coverage atlas is unavailable");

    ImDrawList draw(ImGui::GetDrawListSharedData());
    draw._ResetForNewFrame();
    draw._SetPixelDensity(1.f);
    draw.Flags = ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedFill;
    draw_icon_to(&draw, control->icon, {0,0}, {width,height}, IM_COL32(color[0],color[1],color[2],color[3]));
    auto coverage = icon_coverage(draw, *atlas);
    rmlui_visual::IconMesh mesh;
    mesh.texture_width = coverage.width;
    mesh.texture_height = coverage.height;
    mesh.premultiplied_rgba = std::move(coverage.pixels);
    mesh.vertices.reserve(draw.VtxBuffer.Size);
    for (int i = 0; i < draw.VtxBuffer.Size; ++i) {
        const auto& v = draw.VtxBuffer[i];
        const auto alpha = static_cast<std::uint8_t>((v.col >> IM_COL32_A_SHIFT) & 255);
        auto channel = [&](int shift) { return static_cast<std::uint8_t>(((v.col >> shift) & 255) * alpha / 255); };
        mesh.vertices.push_back({v.pos.x, v.pos.y, coverage.uv[i].x, coverage.uv[i].y,
            {channel(IM_COL32_R_SHIFT), channel(IM_COL32_G_SHIFT), channel(IM_COL32_B_SHIFT), alpha}});
    }
    mesh.triangles.assign(draw.IdxBuffer.begin(), draw.IdxBuffer.end());
    return mesh;
}

rmlui_visual::Options workbench_options(std::filesystem::path resources) {
    if (resources.empty()) resources = detail::gui_font_directory().parent_path() / "ui";
    rmlui_visual::Options options;
    options.controls.reserve(shell_command_count-first_static_control);
    for (std::size_t i=first_static_control;i<shell_command_count;++i) {
        const auto& control=controls[i];
        const auto command=static_cast<ShellCommand>(i);
        const bool common=command==ShellCommand::Select || command==ShellCommand::Rectangle ||
            command==ShellCommand::Objects || command==ShellCommand::Fit;
        options.controls.push_back({control.id, control.section, 0, {}, control.required_since, common?0u:1u});
    }
    options.document = rmlui_visual::DocumentFiles{
        resources / "workspace.rml", resources / "workspace.rcss", 3, design::resolve_stylesheet};
    options.icon_element = "qpx-icon";
    options.build_icon = build_icon;
    options.activity_tooltip_gap = design::spacing.md;
    options.toolbar_tooltip_gap = design::spacing.sm;
    options.render_drop_indicator = false;
    const auto& fonts = detail::gui_font_assets();
    options.fonts = {
        {fonts.sans.data(), fonts.sans.size(), "IBM Plex Sans"},
        {fonts.semibold.data(), fonts.semibold.size(), "IBM Plex Sans", false, true},
        {fonts.cjk.data(), fonts.cjk.size(), "Noto Sans CJK", true},
        {fonts.emoji.data(), fonts.emoji.size(), "Noto Emoji", true},
    };
    return options;
}
}

ShellSnapshot shell_snapshot(const rmlui_visual::ActionRegistry& actions,bool raw_channels,bool blocked) {
    ShellSnapshot snapshot;
    snapshot.blocked=blocked;
    for(std::size_t i=0;i<shell_command_count;++i) {
        const auto id=static_cast<ShellCommand>(i);
        const auto status=actions.status(command(shell_action(id)).legacy_id);
        snapshot.controls[i]={status.enabled && !blocked,status.checked,
            status.visible && (id!=ShellCommand::Channels || raw_channels)};
    }
    return snapshot;
}

struct RmlShell::Impl {
    rmlui_visual::Workbench workbench;
    bool toolbar_overflow_requested=false;
    std::vector<rmlui_visual::ControlState> states =
        std::vector<rmlui_visual::ControlState>(shell_command_count-first_static_control);

    Impl(GLFWwindow* window, std::filesystem::path resources)
        : workbench(window, workbench_options(std::move(resources))) {}
};

RmlShell::RmlShell(GLFWwindow* window, std::filesystem::path resources)
    : impl_(std::make_unique<Impl>(window, std::move(resources))) {}

RmlShell::~RmlShell() = default;
rmlui_visual::Workbench& RmlShell::workbench() {return impl_->workbench;}
const rmlui_visual::Workbench& RmlShell::workbench() const {return impl_->workbench;}

void RmlShell::update(int width, int height, float scale, bool light, const ShellSnapshot& snapshot,
        const std::array<std::string,shell_command_count>& labels, float framebuffer_scale,
        std::optional<rmlui_visual::ContrastColors> contrast) {
    auto& p = *impl_;
    for (std::size_t i = first_static_control; i < shell_command_count; ++i) {
        const auto& control=snapshot.controls[i];
        p.states[i-first_static_control] = {labels[i], control.enabled && !snapshot.blocked,control.selected,control.visible};
    }
    p.workbench.update({width,height,scale,framebuffer_scale,light,snapshot.blocked,icon_revision(),contrast}, p.states);
}

void RmlShell::input(const ShellInput& input,const rmlui_visual::ViewLayout* views) {
    impl_->workbench.input({input.x,input.y,input.wheel,input.down,input.up,
        input.tab,input.enter,input.space,input.shift,input.ctrl,input.collection_navigation,input.context_click,input.context_key,
        input.cancel_view_drag,input.middle_down,input.middle_up},views);
}

std::vector<ShellCommand> RmlShell::take_commands(const std::function<void(std::string_view)>& contributed) {
    const auto ids = impl_->workbench.take_commands();
    std::vector<ShellCommand> commands;
    commands.reserve(ids.size());
    for (const auto& id : ids) {
        if (id == rmlui_visual::toolbar_overflow_id) impl_->toolbar_overflow_requested = true;
        const auto* control = find_control(id);
        if (control != std::end(controls))
            commands.push_back(static_cast<ShellCommand>(control - std::begin(controls)));
        else if (contributed && id != rmlui_visual::toolbar_overflow_id) contributed(id);
    }
    return commands;
}

ShellRect RmlShell::bounds(ShellCommand command) const {
    if (static_cast<int>(command) < 0 || command >= ShellCommand::Count) return {};
    return impl_->workbench.bounds(controls[static_cast<std::size_t>(command)].id);
}

std::vector<ShellCommand> RmlShell::toolbar_overflow() const {
    std::vector<ShellCommand> commands;
    for(const auto& id:impl_->workbench.toolbar_overflow())
        if(const auto* control=find_control(id);control!=std::end(controls))
            commands.push_back(static_cast<ShellCommand>(control-std::begin(controls)));
    return commands;
}

bool RmlShell::take_toolbar_overflow_request() {
    return std::exchange(impl_->toolbar_overflow_requested,false);
}

bool RmlShell::focus_activity() {
    return impl_->workbench.focus_section(Section::Activity) || impl_->workbench.focus_section(Section::Utility);
}

bool RmlShell::focus_toolbar() { return impl_->workbench.focus_section(Section::Toolbar); }

bool RmlShell::focus_control(ShellCommand command) {
    if (static_cast<int>(command)<0 || command>=ShellCommand::Count) return false;
    return impl_->workbench.focus_control(controls[static_cast<std::size_t>(command)].id);
}

std::optional<ShellCommand> RmlShell::focused_control() const {
    const auto* control=find_control(impl_->workbench.focused_control());
    if (control==std::end(controls)) return {};
    return static_cast<ShellCommand>(control-std::begin(controls));
}
}
