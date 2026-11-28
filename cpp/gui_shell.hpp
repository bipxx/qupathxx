#pragma once
#include <array>
#include "gui_commands.hpp"
#include "gui_i18n.hpp"
#include <rmlui_visual/workbench.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>
struct GLFWwindow;
namespace qpx::ui {
// Presentation contract only. Neither renderer receives a Document, Project,
// image server, job or mutable workflow pointer.
enum class ShellCommand { Project, Image, Annotations, Workflow, Select, Rectangle,
    Ellipse, Polygon, Polyline, Points, Vertices, Hole, Fit, Undo, Redo, Spatial,
    Channels, Objects, ResetLayout, Settings, Count };
inline constexpr std::size_t shell_command_count=static_cast<std::size_t>(ShellCommand::Count);
inline constexpr std::array shell_commands={CommandId::Shell_Project,CommandId::Shell_Image,CommandId::Shell_Annotations,CommandId::Shell_Workflow,CommandId::Shell_Select,CommandId::Shell_Rectangle,CommandId::Shell_Ellipse,CommandId::Shell_Polygon,CommandId::Shell_Polyline,CommandId::Shell_Points,CommandId::Shell_Vertices,CommandId::Shell_Hole,CommandId::Shell_Fit,CommandId::Shell_Undo,CommandId::Shell_Redo,CommandId::Shell_Spatial,CommandId::Shell_Channels,CommandId::Shell_Objects,CommandId::Shell_ResetLayout,CommandId::Shell_Settings};
static_assert(shell_commands.size()==shell_command_count);
inline constexpr CommandId command_id(ShellCommand id) {return shell_commands.at(static_cast<std::size_t>(id));}
inline constexpr CommandId shell_action(ShellCommand id) {
    switch(id) {
    case ShellCommand::Fit:return CommandId::Header_FitImage;
    case ShellCommand::Undo:return CommandId::Header_Undo;
    case ShellCommand::Redo:return CommandId::Header_Redo;
    case ShellCommand::Spatial:return CommandId::Tool_Spatial;
    case ShellCommand::Channels:return CommandId::Tool_Channels;
    case ShellCommand::Objects:return CommandId::Header_ShowObjects;
    case ShellCommand::ResetLayout:return CommandId::Header_ResetLayout;
    default:return command_id(id);
    }
}
inline constexpr auto shell_names=[] {std::array<const char*,shell_command_count> values{};for(std::size_t i=0;i<values.size();++i)values[i]=command(shell_commands[i]).caption;return values;}();
inline const auto shell_chords=[] {std::array<const char*,shell_command_count> values{};for(std::size_t i=0;i<values.size();++i)values[i]=default_chord_text(shell_commands[i]);return values;}();
inline const std::array<std::string,shell_command_count>& shell_labels() {
    i18n::SurfaceTrace translation_surface("shell");
    static thread_local std::array<std::string,shell_command_count> labels;
    static thread_local int language=-1;
    static thread_local std::uint64_t revision=0;
    if(language!=i18n::state.effective || revision!=shortcut_revision) {
        for(std::size_t i=0;i<labels.size();++i) {
            labels[i]=i18n::text(command(shell_commands[i]).caption);
            const auto* chord=command_chord(shell_commands[i]);
            if(*chord)labels[i]+=" ("+std::string(chord)+")";
        }
        language=i18n::state.effective;
        revision=shortcut_revision;
    }
    return labels;
}
struct ShellControlState {
    bool enabled=false,selected=false,visible=true;
};
struct ShellSnapshot {
    std::array<ShellControlState,shell_command_count> controls{};
    bool blocked=false;
};
ShellSnapshot shell_snapshot(const rmlui_visual::ActionRegistry& actions,bool raw_channels,bool blocked);
using ShellRect = rmlui_visual::Rect;
struct ShellInput {
    float x=0,y=0,wheel=0;
    bool down=false,up=false,tab=false,enter=false,space=false,shift=false,ctrl=false;
    rmlui_visual::CollectionNavigation collection_navigation=rmlui_visual::CollectionNavigation::None;
    bool context_click=false,context_key=false;
    bool cancel_view_drag=false;
    bool middle_down=false,middle_up=false;
};
class RmlShell {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit RmlShell(GLFWwindow*,std::filesystem::path resources={});
    rmlui_visual::Workbench& workbench();
    const rmlui_visual::Workbench& workbench() const;
    ~RmlShell();
    RmlShell(const RmlShell&)=delete;
    RmlShell& operator=(const RmlShell&)=delete;
    void update(int width,int height,float scale,bool light,const ShellSnapshot&,
        const std::array<std::string,shell_command_count>& labels,float framebuffer_scale=1,
        std::optional<rmlui_visual::ContrastColors> contrast={});
    void input(const ShellInput&,const rmlui_visual::ViewLayout* views=nullptr);
    std::vector<ShellCommand> take_commands(const std::function<void(std::string_view)>& contributed={});
    std::vector<ShellCommand> toolbar_overflow() const;
    bool take_toolbar_overflow_request();
    ShellRect bounds(ShellCommand) const;
    bool focus_activity();
    bool focus_toolbar();
    bool focus_control(ShellCommand);
    std::optional<ShellCommand> focused_control() const;
};
}
