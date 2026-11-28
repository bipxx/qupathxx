#pragma once

#include "../gui_workbench_actions.hpp"
#include "../gui_workspace.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <locale>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace gui_macro_recorder_checks {
using namespace qpx;
using namespace qpx::ui;
using rmlui_visual::ActionContext;
using rmlui_visual::ActionRegistry;
using rmlui_visual::ActionStatus;
using Outcome = MacroStepOutcome;

inline void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

inline std::string file_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    require(bool(file), "Cannot read workbench test file: " + path.u8string());
    return {std::istreambuf_iterator<char>(file), {}};
}

inline void write_fixture(const std::filesystem::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    require(bool(file), "Cannot write workbench test fixture: " + path.u8string());
}

inline void check_report(const MacroReplayReport& report, bool dry_run, const std::vector<std::string>& ids) {
    require(report.ok && report.dry_run == dry_run && report.total_steps == ids.size() && report.refused_steps == 0 &&
        report.executed_steps == (dry_run ? 0 : ids.size()) && report.validated_steps == (dry_run ? ids.size() : 0) &&
        report.steps.size() == ids.size(), "Macro run did not report every action");
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& step = report.steps[i];
        require(step.index == i && step.action_id == ids[i] && step.reason.empty() &&
            step.outcome == (dry_run ? Outcome::ValidatedDryRun : Outcome::Executed), "Macro step order or outcome changed");
    }
}

inline void workbench_actions() {
    GuiMacroRecorder recorder;
    ActionRegistry actions;
    const auto noop = [] {};
    const ToolLauncher tools({
        {ToolId::ObjectClassifier,noop}, {ToolId::PixelClassifier,noop}, {ToolId::RawPixelClassifier,noop},
        {ToolId::Fluorescence,noop}, {ToolId::Spatial,noop}, {ToolId::Genes,noop}, {ToolId::Registration,noop},
        {ToolId::SpatialImport,noop}, {ToolId::Batch,noop}, {ToolId::Tma,noop}, {ToolId::Density,noop}, {ToolId::Channels,noop}
    });
    GuiWorkbenchActions workbench(actions, tools, &recorder);
    require(&workbench.macro_recorder() == &recorder, "External recorder was ignored");
    workbench.set_macro_recorder(nullptr);
    require(&workbench.macro_recorder() != &recorder && workbench.macro_recorder().step_count() == 0,
        "Default recorder was not restored");
    workbench.set_macro_recorder(&recorder);

    constexpr auto start = "workbench.macro.start", stop = "workbench.macro.stop", clear = "workbench.macro.clear";
    constexpr auto validate = "workbench.macro.validate", run = "workbench.macro.run";
    require(!actions.status(start).enabled && !actions.invoke(start), "Macro command enabled without a frame");
    const ActionContext target{selection_analysis_actions,"selection-3","object-42","slide-1","roi-42"};
    const auto viewer = CommandId::Viewer_ResetDisplay;
    const auto project = CommandId::Key_NewProject;
    const auto analysis = region_commands.run;
    const auto header = CommandId::Header_FitImage;
    const auto focus = WorkflowTask::Tissue;
    const std::vector<std::string> expected{command(viewer).legacy_id, command(project).legacy_id,
        command(analysis).legacy_id, workflow_action_id(focus), command(header).legacy_id};

    std::vector<std::string> dispatched;
    ActionContext received;
    const auto dispatch = [&](CommandId id) { dispatched.emplace_back(command(id).legacy_id); };
    const auto enabled = [](CommandId) { return ActionStatus{}; };
    GuiWorkbenchActions::Frame frame;
    frame.viewer = {dispatch,enabled};
    frame.project = {dispatch,enabled};
    frame.analysis = {[&](CommandId id, const ActionContext& context) { received = context; dispatch(id); },
        [&](CommandId, const ActionContext& context) {
            return context == target ? ActionStatus{} : ActionStatus{true,false,false,"The selection changed."};
        }};
    frame.focus_task = [&](WorkflowTask task) { dispatched.push_back(workflow_action_id(task)); };
    frame.header = [&](HeaderCommand id) { dispatch(command_id(id)); };
    frame.header_status = [](HeaderCommand) { return ActionStatus{}; };
    {
        const GuiWorkbenchActions::Scope scope(workbench, frame);
        frame.tools.blocked = true;
        require(!actions.status(start).enabled && !actions.invoke(start), "Blocked workbench started recording");
        frame.tools.blocked = false;
        require(actions.invoke(start) && actions.status(start).checked && !actions.status(start).enabled &&
            actions.status(stop).enabled && !actions.status(clear).enabled, "Macro recording controls did not update");
        require(!recorder.record(start) && !recorder.record(stop), "Recorded macro control action");
        require(actions.invoke(expected[0]) && actions.invoke(expected[1]) && actions.invoke(expected[2],target) &&
            actions.invoke(expected[3]) && actions.invoke(expected[4]), "Registered workbench actions failed to dispatch");
        require(!actions.status(validate).enabled && !actions.status(run).enabled, "Macro ran while recording");
        require(actions.invoke(stop) && !recorder.record(expected[0]) && recorder.step_count() == expected.size() &&
            dispatched == expected, "Macro did not capture exactly the dispatched actions");
        const auto& tape = recorder.steps();
        require(tape[0].command_id == viewer && tape[0].category == "View" && !tape[0].has_target_binding() &&
            tape[1].command_id == project && tape[1].category == "Project" && tape[2].command_id == analysis &&
            tape[2].context == target && tape[2].has_target_binding() && tape[2].category == "Analyze" &&
            !tape[3].command_id && tape[3].params == MacroParams{{"task",std::string("tissue")}} &&
            tape[4].command_id == header && tape[4].category == "Header", "Typed dispatch metadata changed");
        const auto snapshot = recorder.export_json();
        GuiMacroRecorder loaded;
        require(loaded.load_json(snapshot) && loaded.steps()[2].command_id == analysis && loaded.steps()[2].context == target &&
            loaded.export_json() == snapshot, "Loading a recorded command changed its identity or target");

        dispatched.clear();
        require(actions.invoke(validate) && recorder.last_report() && dispatched.empty(), "Palette validation invoked a handler");
        check_report(*recorder.last_report(), true, expected);
        require(actions.invoke(run) && recorder.last_report() && dispatched == expected && received == target,
            "Palette run changed action order or context");
        check_report(*recorder.last_report(), false, expected);

        // Workbench callbacks still attempt to record during a native run.
        recorder.start(false);
        dispatched.clear();
        check_report(recorder.replay(actions), false, expected);
        require(recorder.recording() && !recorder.replaying() && dispatched == expected && recorder.export_json() == snapshot,
            "Macro execution changed the recorded tape or recording state");
        require(actions.invoke(stop) && actions.invoke(clear) && recorder.step_count() == 0 &&
            !actions.status(run).enabled, "Clear Macro left runnable steps");
    }
    require(!actions.status(start).enabled, "Macro command outlived its workbench frame");
}

inline std::string macro_json(std::string_view steps) {
    return "{\"schema\":\"qupathxx.workbench-macro/1\",\"version\":1,\"steps\":[" + std::string(steps) + "]}";
}

inline void json_and_files(const std::filesystem::path& directory) {
    const std::string label = u8"ROI \"A\" \\ \u00b5m \U0001f52c";
    const MacroParams params{{"z label",label}, {"bool",true}, {"float",1.25},
        {"whole double",2.0}, {"count",std::int64_t{42}}};
    GuiMacroRecorder recorder;
    recorder.start();
    require(recorder.record_command(CommandId::Viewer_ResetDisplay, {}, params, "View"), "Cannot record typed parameters");
    recorder.stop();
    const auto json = recorder.export_json(label);
    require(json == recorder.export_json(label) && json.back() == '\n' && json.find("\"float\":1.25") != std::string::npos &&
        json.find("\"whole double\":2.0") != std::string::npos && json.find("\\\"A\\\"") != std::string::npos &&
        json.find("\"bool\":true") < json.find("\"z label\":"), "Export format changed with type, key order or escaping");

    GuiMacroRecorder loaded;
    if (!loaded.load_json(json)) throw std::runtime_error("Cannot load exported macro: " + loaded.last_error());
    require(loaded.export_json() == json && loaded.steps().front().params == params, "JSON round trip changed a value or type");
    const auto path = directory/"recorded-macro.json";
    require(recorder.save_file(path, label) && file_text(path) == json && loaded.load_file(path) && loaded.export_json() == json,
        "Atomic macro save and reopen changed bytes");
    require(!recorder.save_file(path, "Invalid\nname") && file_text(path) == json, "Invalid export replaced the existing file");

    const auto reject = [&](std::string_view name, std::string_view text) {
        require(!loaded.load_json(text) && !loaded.last_error().empty() && loaded.export_json() == json,
            "Macro load accepted or partially changed the tape for " + std::string(name));
    };
    reject("malformed JSON", "{");
    reject("trailing tokens", json + "{}");
    constexpr std::pair<const char*,const char*> invalid_root[]{
        {"duplicate root keys", R"({"schema":"qupathxx.workbench-macro/1","version":1,"steps":[],"steps":[]})"},
        {"wrong schema", R"({"schema":"wrong","version":1,"steps":[]})"},
        {"wrong version", R"({"schema":"qupathxx.workbench-macro/1","version":2,"steps":[]})"},
        {"non-integer version", R"({"schema":"qupathxx.workbench-macro/1","version":1.0,"steps":[]})"},
        {"missing steps", R"({"schema":"qupathxx.workbench-macro/1","version":1})"},
        {"unknown root field", R"({"schema":"qupathxx.workbench-macro/1","version":1,"steps":[],"extra":0})"}
    };
    for (const auto& [name, text] : invalid_root) reject(name, text);
    constexpr std::pair<const char*,const char*> invalid_steps[]{
        {"missing action ID", R"({"params":{}})"},
        {"duplicate action ID", R"({"action_id":"test","action_id":"test"})"},
        {"unknown step field", R"({"action_id":"test","extra":0})"},
        {"unknown context field", R"({"action_id":"test","context":{"extra":"x"}})"},
        {"duplicate decoded key", R"({"action_id":"test","params":{"a":true,"\u0061":false}})"},
        {"bad parameter key", R"({"action_id":"test","params":{"":true}})"},
        {"bad parameter type", R"({"action_id":"test","params":{"a":null}})"},
        {"over-nested parameter", R"({"action_id":"test","params":{"a":[[[true]]]}})"},
        {"trailing comma", R"({"action_id":"test"},)"},
        {"invalid number", R"({"action_id":"test","params":{"a":01}})"},
        {"integer overflow", R"({"action_id":"test","params":{"a":9223372036854775808}})"},
        {"non-finite number", R"({"action_id":"test","params":{"a":1e999}})"},
        {"NaN token", R"({"action_id":"test","params":{"a":NaN}})"},
        {"invalid UTF-8", "{\"action_id\":\"\xc0\xaf\"}"},
        {"lone surrogate", R"({"action_id":"\ud800"})"},
        {"escaped control", R"({"action_id":"test","params":{"a":"\u0000"}})"},
        {"raw control", "{\"action_id\":\"test\t\"}"}
    };
    for (const auto& [name, text] : invalid_steps) reject(name, macro_json(text));
    require(loaded.load_json(macro_json(R"({"action_id":"test","params":{"text":"\u00b5\ud83d\udd2c\/"}})")) &&
        std::get<std::string>(loaded.steps()[0].params.at("text")) == u8"\u00b5\U0001f52c/", "JSON Unicode escapes changed scalar values");
}

// The organization suite also checks locale independence and maximum sizes.
inline void json_boundaries(const std::filesystem::path& directory) {
    struct CommaDecimal : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct LocaleScope {
        std::locale previous = std::locale::global(std::locale(std::locale::classic(), new CommaDecimal));
        ~LocaleScope() { std::locale::global(previous); }
    } locale_scope;
    const MacroParams params{{"float",1.25},
        {"negative zero",-0.0}, {"min int",std::numeric_limits<std::int64_t>::min()},
        {"max int",std::numeric_limits<std::int64_t>::max()}, {"min positive",std::numeric_limits<double>::denorm_min()},
        {"max double",std::numeric_limits<double>::max()}};
    GuiMacroRecorder recorder;
    recorder.start();
    require(recorder.record_command(CommandId::Viewer_ResetDisplay, {}, params, "View"), "Cannot record typed parameters");
    const std::string overlong(GuiMacroRecorder::max_string_bytes + 1, 'x');
    const auto rejects_param = [&](std::string key, MacroParamValue value) {
        MacroParams parameter;
        parameter.emplace(std::move(key), std::move(value));
        return !recorder.record("test", {}, std::move(parameter));
    };
    require(!recorder.record("", {}, params) && !recorder.last_error().empty() &&
        rejects_param("",true) && rejects_param(overlong,true) && rejects_param("bad\nkey",true) &&
        rejects_param("x",overlong) && rejects_param("x",std::string("\xc0\xaf")) &&
        rejects_param("x",std::numeric_limits<double>::quiet_NaN()) && rejects_param("x",std::numeric_limits<double>::infinity()) &&
        !recorder.record("test", {}, {}, {}, CommandId::Viewer_ResetDisplay) &&
        !recorder.record_command(CommandId::Count) && recorder.step_count() == 1, "Recorder accepted invalid typed input");
    recorder.stop();
    const auto json = recorder.export_json();
    require(json.find("\"float\":1.25") != std::string::npos, "Export format changed with locale");

    GuiMacroRecorder loaded;
    if (!loaded.load_json(json)) throw std::runtime_error("Cannot load exported macro: " + loaded.last_error());
    require(loaded.export_json() == json && loaded.steps().front().params == params &&
        std::signbit(std::get<double>(loaded.steps().front().params.at("negative zero"))), "JSON round trip changed a value or type");
    const auto path = directory/"numeric-macro.json";
    require(recorder.save_file(path) && file_text(path) == json, "Cannot save numeric macro fixture");

    std::string too_many_steps, too_many_params;
    for (std::size_t i = 0; i <= GuiMacroRecorder::max_steps; ++i) {
        if (i) too_many_steps += ',';
        too_many_steps += R"({"action_id":"test"})";
    }
    MacroParams excess_params;
    for (std::size_t i = 0; i <= GuiMacroRecorder::max_params_per_step; ++i) {
        if (i) too_many_params += ',';
        const auto key = std::to_string(i);
        too_many_params += '"' + key + "\":true";
        excess_params.emplace(key, true);
    }
    require(!valid_params(excess_params), "Too many native parameters were accepted");

    const std::string oversized_json(GuiMacroRecorder::max_json_bytes + 1, ' ');
    const struct InvalidFixture { const char* name; std::string text; } invalid[]{
        {"oversized context", macro_json("{\"action_id\":\"test\",\"context\":{\"view\":\"" + overlong + "\"}}")},
        {"step limit", macro_json(too_many_steps)},
        {"parameter limit", macro_json("{\"action_id\":\"test\",\"params\":{" + too_many_params + "}}")},
        {"byte limit", oversized_json}
    };
    for (const auto& [name, malformed] : invalid) {
        require(!loaded.load_json(malformed) && !loaded.last_error().empty() && loaded.export_json() == json,
            std::string("Macro load accepted or partially changed the tape for ") + name);
    }
    const auto oversized_path = directory/"oversized-macro.json";
    write_fixture(oversized_path, oversized_json);
    require(!loaded.load_file(oversized_path) && !loaded.last_error().empty() && loaded.export_json() == json,
        "Oversized file changed the recorded tape");

    GuiMacroRecorder oversized;
    oversized.start();
    for (int i = 0; i < 33; ++i)
        require(oversized.record("test", {}, {{"x",std::string(GuiMacroRecorder::max_string_bytes,'\\')}}), "Cannot record bounded string");
    require(!oversized.save_file(path) && !oversized.last_error().empty() && file_text(path) == json,
        "An oversized export replaced the existing macro");
    std::cout << "Macro numeric precision, locale and size boundaries passed\n";
}

inline void refusal_and_context() {
    ActionRegistry actions;
    GuiMacroRecorder recorder;
    int invoked = 0;
    ActionContext received;
    actions.add_contextual({"target","Target","Analyze"}, [&](const ActionContext& context) {
        ++invoked;
        received = context;
    });
    actions.add({"unavailable","Unavailable","Analyze"}, [&] { ++invoked; },
        [] { return ActionStatus{true,false,false,"The required selection is missing."}; });
    actions.add({"workbench.macro.start","Start Macro Recording","Analyze"}, [&] { ++invoked; });

    ActionContext recorded;
    recorded.document_scope = "slide-1";
    recorded.document_item = "roi-42";
    recorder.start();
    require(recorder.record("target",recorded), "Could not record the target fixture");
    recorder.stop();
    MacroReplayOptions options;
    options.current_context = ActionContext{"editor","selection-7","object-42","slide-1","roi-42"};
    const auto matched = recorder.replay(actions, options);
    check_report(matched, false, {"target"});
    require(invoked == 1 && received == *options.current_context, "Missing context fields did not inherit the current target");
    invoked = 0;

    const auto check_refused = [](const MacroReplayReport& report, Outcome outcome, std::string_view reason) {
        require(!report.ok && report.refused_steps == 1 && report.executed_steps == 0 && report.validated_steps == 0 &&
            report.steps.size() == 1 && report.steps[0].outcome == outcome && report.steps[0].reason.find(reason) != std::string::npos,
            "Macro did not report the expected refusal: " + std::string(reason));
    };
    options.current_context->document_item = "roi-99";
    check_refused(recorder.replay(actions,options), Outcome::RefusedStaleTarget, "document_item");
    options.current_context->document_item.clear();
    check_refused(recorder.validate(actions,options), Outcome::RefusedStaleTarget, "document_item");
    options.current_context = ActionContext{};
    check_refused(recorder.replay(actions,options), Outcome::RefusedStaleTarget, "document_scope");
    options.current_context.reset();
    options.target_validator = [&](const MacroStep& step, std::string& reason) {
        require(step.context == recorded && step.has_target_binding(), "Target validator received the wrong step");
        reason = "The target was removed.";
        return false;
    };
    check_refused(recorder.replay(actions,options), Outcome::RefusedStaleTarget, "The target was removed.");
    require(invoked == 0, "A refused target invoked a handler");

    require(recorder.load_json(macro_json(R"({"action_id":"unknown"},{"action_id":"unavailable"},{"action_id":"workbench.macro.start"},{"action_id":"target"})")),
        "Cannot load action refusal fixture");
    const auto stopped = recorder.replay(actions);
    check_refused(stopped, Outcome::RefusedUnknownAction, "Unknown action.");
    require(stopped.total_steps == 4 && invoked == 0, "Stop on error executed later steps");
    options = {};
    options.stop_on_error = false;
    const auto continued = recorder.replay(actions,options);
    require(!continued.ok && continued.total_steps == 4 && continued.refused_steps == 3 && continued.executed_steps == 1 &&
        continued.steps.size() == 4 && continued.steps[1].outcome == Outcome::RefusedUnavailable &&
        continued.steps[1].reason == "The required selection is missing." &&
        continued.steps[2].outcome == Outcome::RefusedMetaAction && continued.steps[3].outcome == Outcome::Executed &&
        invoked == 1 && !recorder.replaying(), "Skip-on-error ran refused actions or dropped their reasons");
}

inline void reentrant_run() {
    ActionRegistry actions;
    GuiMacroRecorder recorder;
    int invoked = 0;
    actions.add({"target","Target","Analyze"}, [&] { ++invoked; });
    actions.add({"reentrant","Reentrant","Analyze"}, [&] {
        require(recorder.replaying(), "Missing macro run guard in handler");
        recorder.clear();
        require(!recorder.load_json("{}"), "Handler replaced its running tape");
        const auto nested = recorder.replay(actions);
        require(!nested.ok && nested.refused_steps == 1 && nested.steps.size() == 1 &&
            nested.steps.front().outcome == Outcome::RefusedUnavailable &&
            nested.steps.front().reason == "A macro is already running.", "A handler started a nested run");
    });
    require(recorder.load_json(macro_json(R"({"action_id":"reentrant"},{"action_id":"target"})")), "Cannot load reentrant fixture");
    check_report(recorder.replay(actions), false, {"reentrant","target"});
    require(recorder.step_count() == 2 && invoked == 1, "Nested macro control changed the outer run");
}

inline void layout_presets(const std::filesystem::path& directory) {
    using Preset = GuiWorkspace::LayoutPreset;
    using Area = rmlui_visual::ViewArea;
    using rmlui_visual::ActivityBarPosition;
    using rmlui_visual::PanelAlignment;
    using rmlui_visual::PanelPosition;
    using rmlui_visual::SideBarPosition;
    constexpr auto default_action = "workbench.layout.preset.default";
    constexpr auto focus_action = "workbench.layout.preset.analysisFocus";
    constexpr auto tables_action = "workbench.layout.preset.fullWidthTables";
    constexpr auto activity_toggle = "workbench.activityBar.toggleVisibility";
    constexpr auto sidebar_toggle = "workbench.sideBar.toggleSide";

    struct ImGuiScope {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* current = ImGui::CreateContext();
        ImGuiScope() {
            ImGui::SetCurrentContext(current);
            ImGui::GetIO().IniFilename = nullptr;
        }
        ~ImGuiScope() { ImGui::DestroyContext(current); ImGui::SetCurrentContext(previous); }
    } imgui;
    const DesktopApplicationScope desktop(std::nullopt);

    const auto check_default = [&](GuiWorkspace& workspace) {
        const auto& views = workspace.view_layout();
        require(workspace.layout_preset() == Preset::Default && workspace.actions().status(default_action).checked &&
            views.activity_bar_position() == ActivityBarPosition::Side && views.sidebar_position() == SideBarPosition::Left &&
            views.panel_position() == PanelPosition::Bottom && views.panel_alignment() == PanelAlignment::FullWidth &&
            !views.collapsed(Area::PrimarySideBar) && !views.collapsed(Area::SecondarySideBar) && views.collapsed(Area::Panel) &&
            !views.extent(Area::Panel).maximized, "Default preset did not restore each workbench region");
    };
    const auto check_focus = [&](GuiWorkspace& workspace) {
        const auto& views = workspace.view_layout();
        require(workspace.layout_preset() == Preset::AnalysisFocus && workspace.actions().status(focus_action).checked &&
            workspace.preferences.layout_preset() == "analysis-focus" && views.activity_bar_position() == ActivityBarPosition::Hidden &&
            views.collapsed(Area::PrimarySideBar) && !views.collapsed(Area::SecondarySideBar) && !views.collapsed(Area::Panel) &&
            views.panel_position() == PanelPosition::Bottom && views.panel_alignment() == PanelAlignment::EditorWidth &&
            !views.extent(Area::Panel).maximized, "Analysis Focus preset lost its saved geometry or preference");
    };
    const auto check_tables = [&](GuiWorkspace& workspace) {
        const auto& views = workspace.view_layout();
        require(workspace.layout_preset() == Preset::FullWidthTables && workspace.actions().status(tables_action).checked &&
            workspace.preferences.layout_preset() == "full-width-tables" && views.activity_bar_position() == ActivityBarPosition::Side &&
            views.sidebar_position() == SideBarPosition::Left && views.panel_alignment() == PanelAlignment::FullWidth &&
            views.collapsed(Area::PrimarySideBar) && views.collapsed(Area::SecondarySideBar) && !views.collapsed(Area::Panel) &&
            views.selected(Area::Panel) == BottomPanel::results && views.extent(Area::Panel).fraction == 0.45f &&
            !views.extent(Area::Panel).maximized, "Full-Width Tables did not select the Results panel at the preset extent");
    };

    GuiOptions options;
    options.docked_workspace = true;
    {
        GuiWorkspace untouched(options);
        const auto compact = untouched.view_layout().serialize();
        require(compact.rfind("rmlui-visual-layout/2 ",0) == 0 || compact.rfind("rmlui-visual-layout/1 ",0) == 0,
            "Initial preset changed the compact workspace layout header");
        check_default(untouched);
    }
    const auto path = directory/"preset-layout.ini";
    constexpr auto ini_header = "; qupathxx workspace layout v1\n";
    write_fixture(path, ini_header);
    options.layout_path = path.u8string();
    std::string focus_layout, tables_layout;
    {
        GuiWorkspace workspace(options);
        require(workspace.actions().invoke(focus_action), "Analysis Focus action was unavailable");
        check_focus(workspace);
        require(workspace.view_layout().sidebar_position() == SideBarPosition::Left &&
            workspace.actions().invoke(sidebar_toggle) && workspace.actions().status(sidebar_toggle).checked &&
            workspace.view_layout().sidebar_position() == SideBarPosition::Right, "Sidebar toggle did not move it Right");
        focus_layout = workspace.view_layout().serialize();
        require(workspace.save() && file_text(path).find("; qupathxx layout-preset=analysis-focus\n") != std::string::npos,
            "Analysis Focus layout could not be saved");
    }
    {
        GuiWorkspace workspace(options);
        check_focus(workspace);
        require(workspace.view_layout().serialize() == focus_layout && workspace.view_layout().sidebar_position() == SideBarPosition::Right,
            "Reopening a preset replaced customized portable geometry");
        require(workspace.actions().invoke(tables_action) && workspace.save(), "Full-Width Tables layout could not be saved");
        check_tables(workspace);
        tables_layout = workspace.view_layout().serialize();
    }
    {
        GuiWorkspace workspace(options);
        check_tables(workspace);
        require(workspace.view_layout().serialize() == tables_layout, "Full-Width Tables geometry did not reopen exactly");
        auto& actions = workspace.actions();
        require(actions.status(activity_toggle).checked && actions.invoke("workbench.activityBar.top") &&
            actions.invoke(activity_toggle) && !actions.status(activity_toggle).checked &&
            workspace.view_layout().activity_bar_position() == ActivityBarPosition::Hidden &&
            actions.invoke(activity_toggle) && actions.status(activity_toggle).checked &&
            workspace.view_layout().activity_bar_position() == ActivityBarPosition::Top, "Activity Bar did not restore Top");
        require(actions.invoke(sidebar_toggle) && workspace.view_layout().sidebar_position() == SideBarPosition::Right &&
            actions.invoke(sidebar_toggle) && workspace.view_layout().sidebar_position() == SideBarPosition::Left &&
            !actions.status(sidebar_toggle).checked, "Sidebar toggle did not restore Left");
        require(actions.invoke(activity_toggle) && workspace.save(), "Could not save a hidden Activity Bar");
    }
    {
        GuiWorkspace workspace(options);
        require(!workspace.actions().status(activity_toggle).checked && workspace.actions().invoke(activity_toggle) &&
            workspace.view_layout().activity_bar_position() == ActivityBarPosition::Top, "Hidden Activity Bar lost its last visible position on reopen");
        require(workspace.actions().invoke("workbench.layout.preset.reset"), "Reset Layout Preset action was unavailable");
        check_default(workspace);
        require(!workspace.preferences.values().override_value(SettingScope::Workspace, layout_preset_setting),
            "Reset left a workspace preset override");
        require(workspace.actions().invoke(focus_action) && workspace.actions().invoke(default_action), "Default preset action was unavailable");
        check_default(workspace);
        require(workspace.actions().invoke(tables_action), "Preset could not be reapplied");
        workspace.reset();
        check_default(workspace);
        require(workspace.save(), "Could not save the reset layout");
        require(workspace.preferences.change(SettingScope::Workspace, false, layout_preset_setting,
                    SettingValue{std::string("analysis-focus")}) && workspace.save(), "Settings change could not activate the layout preset");
        check_focus(workspace);
    }
    write_fixture(path, std::string(ini_header) + "; qupathxx layout-preset=analysis-focus\n");
    {
        GuiWorkspace legacy(options);
        check_focus(legacy);
    }
    {
        options.reset_layout = true;
        GuiWorkspace reset_on_open(options);
        check_default(reset_on_open);
        require(reset_on_open.preferences.layout_preset() == "default", "Startup reset restored a legacy preset override");
    }
}

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    workbench_actions();
    json_and_files(directory);
    refusal_and_context();
    layout_presets(directory);
    std::cout << "Macro action recording, JSON, target checks and layout presets passed\n";
}

} // namespace gui_macro_recorder_checks
