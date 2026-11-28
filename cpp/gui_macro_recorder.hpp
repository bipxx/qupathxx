#pragma once

#include "atomic_export.hpp"
#include "gui_commands.hpp"
#include <rmlui_visual/actions.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace qpx::ui {

using MacroParamValue = std::variant<bool, std::int64_t, double, std::string>;
using MacroParams = std::map<std::string, MacroParamValue>;

struct MacroStep {
    std::string action_id;
    std::optional<CommandId> command_id;
    std::string category;
    rmlui_visual::ActionContext context;
    MacroParams params;

    bool has_target_binding() const {
        return !context.scope.empty() || !context.item.empty() ||
            !context.document_scope.empty() || !context.document_item.empty();
    }
};

inline std::optional<CommandId> find_command_by_action_id(std::string_view action_id) {
    for (const auto& row : command_table)
        if (action_id == row.legacy_id) return row.id;
    return std::nullopt;
}

enum class MacroStepOutcome {
    Executed, ValidatedDryRun, RefusedMetaAction, RefusedInvalidParameters,
    RefusedUnknownAction, RefusedStaleTarget, RefusedUnavailable
};

struct MacroStepReport {
    std::size_t index = 0;
    std::string action_id;
    MacroStepOutcome outcome = MacroStepOutcome::RefusedUnavailable;
    std::string reason;
};

struct MacroReplayOptions {
    bool dry_run = false;
    bool stop_on_error = true;
    std::optional<rmlui_visual::ActionContext> current_context;
    std::function<bool(const MacroStep&, std::string& reason)> target_validator;
};

struct MacroReplayReport {
    bool ok = true;
    bool dry_run = false;
    std::size_t total_steps = 0, executed_steps = 0, validated_steps = 0, refused_steps = 0;
    std::vector<MacroStepReport> steps;
};

namespace macro_detail {

inline constexpr std::size_t max_steps = 4096;
inline constexpr std::size_t max_params_per_step = 64;
inline constexpr std::size_t max_json_bytes = 1024 * 1024;
inline constexpr std::size_t max_string_bytes = 16384;
inline constexpr std::size_t max_json_depth = 4;

using Context = rmlui_visual::ActionContext;
inline constexpr std::pair<std::string_view, std::string Context::*> context_fields[] = {
    {"view", &Context::view}, {"scope", &Context::scope}, {"item", &Context::item},
    {"document_scope", &Context::document_scope}, {"document_item", &Context::document_item}
};

inline bool valid_text(std::string_view text) {
    if (text.size() > max_string_bytes) return false;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        std::uint32_t code = lead;
        if (lead >= 0x80) {
            if (lead < 0xc2 || lead > 0xf4) return false;
            const unsigned extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
            constexpr std::uint32_t minimum[] = {0, 0x80, 0x800, 0x10000};
            code = lead & (0x7f >> (extra + 1));
            if (extra > text.size() - i) return false;
            for (unsigned j = 0; j < extra; ++j) {
                const auto byte = static_cast<unsigned char>(text[i++]);
                if ((byte & 0xc0) != 0x80) return false;
                code = (code << 6) | (byte & 0x3f);
            }
            if (code < minimum[extra] || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
                return false;
        }
        if (code < 0x20 || (code >= 0x7f && code <= 0x9f)) return false;
    }
    return true;
}

// The schema only needs objects, a bounded step array and scalar values. Each
// object checks decoded member names before dispatching to its schema reader.
class JsonReader {
    std::string_view input_;
    std::size_t at_ = 0, depth_ = 0;

    char peek() const { return at_ < input_.size() ? input_[at_] : '\0'; }
    static bool digit(char ch) { return ch >= '0' && ch <= '9'; }
    bool take(char ch) {
        if (peek() != ch) return false;
        ++at_;
        return true;
    }
    void expect(char ch) {
        if (!take(ch)) fail(std::string("Expected '") + ch + "'.");
    }
    void space() {
        while (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r') ++at_;
    }
    void open(char ch) {
        space();
        expect(ch);
        if (++depth_ > max_json_depth) fail("Macro JSON is nested too deeply.");
        space();
    }
    bool literal(std::string_view token) {
        if (input_.substr(at_, token.size()) != token) return false;
        at_ += token.size();
        return true;
    }
    void digits() {
        if (!digit(peek())) fail("Expected a digit in a JSON number.");
        do { ++at_; } while (digit(peek()));
    }
    std::uint32_t hex_unit() {
        std::uint32_t unit = 0;
        for (int i = 0; i < 4; ++i) {
            const char ch = peek();
            unit <<= 4;
            if (digit(ch)) unit |= ch - '0';
            else if (ch >= 'a' && ch <= 'f') unit |= ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') unit |= ch - 'A' + 10;
            else fail("Invalid JSON Unicode escape.");
            ++at_;
        }
        return unit;
    }
    void unicode(std::string& value) {
        auto code = hex_unit();
        if (code >= 0xd800 && code <= 0xdbff) {
            expect('\\');
            expect('u');
            const auto low = hex_unit();
            if (low < 0xdc00 || low > 0xdfff) fail("Invalid JSON surrogate pair.");
            code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
        } else if (code >= 0xdc00 && code <= 0xdfff) {
            fail("Unpaired JSON surrogate.");
        }
        const auto byte = [&value](std::uint32_t ch) { value.push_back(static_cast<char>(ch)); };
        if (code < 0x80) byte(code);
        else if (code < 0x800) {
            byte(0xc0 | (code >> 6));
            byte(0x80 | (code & 0x3f));
        } else if (code < 0x10000) {
            byte(0xe0 | (code >> 12));
            byte(0x80 | ((code >> 6) & 0x3f));
            byte(0x80 | (code & 0x3f));
        } else {
            byte(0xf0 | (code >> 18));
            byte(0x80 | ((code >> 12) & 0x3f));
            byte(0x80 | ((code >> 6) & 0x3f));
            byte(0x80 | (code & 0x3f));
        }
    }
    MacroParamValue number() {
        const auto start = at_;
        take('-');
        if (take('0')) {
            if (digit(peek())) fail("A JSON number cannot have a leading zero.");
        } else digits();
        bool fractional = take('.');
        if (fractional) digits();
        const auto significand = input_.substr(start, at_ - start);
        if (take('e') || take('E')) {
            fractional = true;
            if (!take('-')) take('+');
            digits();
        }
        const auto token = input_.substr(start, at_ - start);
        if (!fractional) {
            std::int64_t value = 0;
            const auto end = token.data() + token.size();
            const auto parsed = std::from_chars(token.data(), end, value);
            if (parsed.ec != std::errc{} || parsed.ptr != end) fail("JSON integer is out of range.");
            return value;
        }
        if (significand.find_first_of("123456789") == std::string_view::npos)
            return token.front() == '-' ? -0.0 : 0.0;
        std::istringstream stream{std::string(token)};
        stream.imbue(std::locale::classic());
        double value = 0;
        stream >> value;
        // libc++ can signal range loss for a nonzero, correctly rounded subnormal.
        if (!stream.eof() || (stream.fail() && std::fpclassify(value) != FP_SUBNORMAL) ||
            !std::isfinite(value) || value == 0)
            fail("JSON number is out of range.");
        return value;
    }

public:
    explicit JsonReader(std::string_view input) : input_(input) {
        if (input.size() > max_json_bytes) fail("Macro JSON exceeds 1 MiB.");
    }
    [[noreturn]] void fail(std::string message) const {
        throw std::invalid_argument(std::move(message) + " (byte " + std::to_string(at_) + ")");
    }
    std::string string() {
        space();
        expect('"');
        std::string value;
        while (!take('"')) {
            if (at_ == input_.size()) fail("Unterminated JSON string.");
            const char ch = input_[at_++];
            if (static_cast<unsigned char>(ch) < 0x20) fail("Unescaped control character in JSON string.");
            if (ch != '\\') value.push_back(ch);
            else {
                if (at_ == input_.size()) fail("Unterminated JSON escape.");
                switch (input_[at_++]) {
                case '"': value.push_back('"'); break;
                case '\\': value.push_back('\\'); break;
                case '/': value.push_back('/'); break;
                case 'b': value.push_back('\b'); break;
                case 'f': value.push_back('\f'); break;
                case 'n': value.push_back('\n'); break;
                case 'r': value.push_back('\r'); break;
                case 't': value.push_back('\t'); break;
                case 'u': unicode(value); break;
                default: fail("Invalid JSON string escape.");
                }
            }
            if (value.size() > max_string_bytes) fail("JSON string exceeds the macro size limit.");
        }
        if (!valid_text(value)) fail("JSON string contains invalid UTF-8 or a control character.");
        return value;
    }
    MacroParamValue scalar() {
        space();
        if (peek() == '"') return string();
        if (literal("true")) return true;
        if (literal("false")) return false;
        if (peek() == '-' || digit(peek())) return number();
        fail("Expected a string, boolean or number.");
    }
    template<class ReadMember>
    void object(ReadMember read_member) {
        open('{');
        std::set<std::string> keys;
        if (!take('}')) {
            do {
                auto key = string();
                if (!keys.insert(key).second) fail("Duplicate JSON member.");
                space();
                expect(':');
                read_member(std::move(key));
                space();
            } while (take(','));
            expect('}');
        }
        --depth_;
    }
    template<class ReadStep>
    void steps(ReadStep read_step) {
        open('[');
        if (!take(']')) {
            std::size_t count = 0;
            do {
                if (++count > max_steps) fail("Macro step limit exceeded.");
                read_step();
                space();
            } while (take(','));
            expect(']');
        }
        --depth_;
    }
    void finish() {
        space();
        if (at_ != input_.size()) fail("Unexpected data after the macro JSON.");
    }
};

class JsonWriter {
    std::string output_;
public:
    void append(std::string_view text) {
        if (text.size() > max_json_bytes - output_.size()) throw std::length_error("Macro JSON exceeds 1 MiB.");
        output_.append(text);
    }
    void string(std::string_view value) {
        // All stored strings have passed valid_text(), including the export name.
        append("\"");
        while (!value.empty()) {
            const auto escape = value.find_first_of("\"\\");
            append(value.substr(0, escape));
            if (escape == std::string_view::npos) break;
            append(value[escape] == '"' ? "\\\"" : "\\\\");
            value.remove_prefix(escape + 1);
        }
        append("\"");
    }
    void scalar(const MacroParamValue& value) {
        std::visit([this](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::string>) string(item);
            else if constexpr (std::is_same_v<T, bool>) append(item ? "true" : "false");
            else if constexpr (std::is_same_v<T, std::int64_t>) append(std::to_string(item));
            else {
                std::ostringstream stream;
                stream.imbue(std::locale::classic());
                stream << std::setprecision(std::numeric_limits<double>::max_digits10) << item;
                const auto formatted = stream.str();
                append(formatted);
                if (formatted.find_first_of(".eE") == std::string::npos) append(".0");
            }
        }, value);
    }
    std::string finish() { return std::move(output_); }
};

} // namespace macro_detail

inline bool valid_param_key(std::string_view key) {
    return !key.empty() && macro_detail::valid_text(key);
}

inline bool valid_param_value(const MacroParamValue& value) {
    if (value.valueless_by_exception()) return false;
    if (const auto* text = std::get_if<std::string>(&value)) return macro_detail::valid_text(*text);
    if (const auto* number = std::get_if<double>(&value)) return std::isfinite(*number);
    return true;
}

inline bool valid_params(const MacroParams& params, std::string* error = nullptr) {
    const auto invalid = [error](const char* reason) {
        if (error) *error = reason;
        return false;
    };
    if (params.size() > macro_detail::max_params_per_step) return invalid("Macro parameter limit exceeded.");
    for (const auto& [key, value] : params) {
        if (!valid_param_key(key)) return invalid("Invalid macro parameter key.");
        if (!valid_param_value(value)) return invalid("Invalid macro parameter value.");
    }
    if (error) error->clear();
    return true;
}

// The workbench invokes the registry on the drawing thread. A run keeps the
// tape stable even if a callback tries to edit it or start another run.
class GuiMacroRecorder {
public:
    static constexpr auto schema_id = "qupathxx.workbench-macro/1";
    static constexpr std::int64_t schema_version = 1;
    static constexpr auto max_steps = macro_detail::max_steps;
    static constexpr auto max_params_per_step = macro_detail::max_params_per_step;
    static constexpr auto max_json_bytes = macro_detail::max_json_bytes;
    static constexpr auto max_string_bytes = macro_detail::max_string_bytes;
    static constexpr std::string_view macro_action_prefix = "workbench.macro.";

private:
    bool recording_ = false;
    mutable bool replaying_ = false;
    std::vector<MacroStep> steps_;
    std::string name_, last_error_;
    mutable std::optional<MacroReplayReport> last_report_;

    bool error(std::string reason) {
        last_error_ = std::move(reason);
        return false;
    }

    static MacroStep read_step(macro_detail::JsonReader& reader) {
        MacroStep step;
        reader.object([&](std::string key) {
            if (key == "action_id") step.action_id = reader.string();
            else if (key == "category") step.category = reader.string();
            else if (key == "context") reader.object([&](const std::string& field) {
                for (const auto& [name, member] : macro_detail::context_fields) {
                    if (name != field) continue;
                    step.context.*member = reader.string();
                    return;
                }
                reader.fail("Unknown macro context field.");
            });
            else if (key == "params") reader.object([&](std::string param) {
                if (step.params.size() >= max_params_per_step) reader.fail("Macro parameter limit exceeded.");
                if (!valid_param_key(param)) reader.fail("Invalid macro parameter key.");
                step.params.emplace(std::move(param), reader.scalar());
            });
            else reader.fail("Unknown macro step field.");
        });
        if (!valid_param_key(step.action_id)) reader.fail("Missing or invalid macro action_id.");
        step.command_id = find_command_by_action_id(step.action_id);
        return step;
    }

    static void write_step(macro_detail::JsonWriter& writer, const MacroStep& step) {
        // The stable action ID carries the command identity across enum changes.
        writer.append("{\"action_id\":");
        writer.string(step.action_id);
        writer.append(",\"category\":");
        writer.string(step.category);
        writer.append(",\"context\":{");
        bool first = true;
        for (const auto& [name, member] : macro_detail::context_fields) {
            if (!std::exchange(first, false)) writer.append(",");
            writer.string(name);
            writer.append(":");
            writer.string(step.context.*member);
        }
        writer.append("},\"params\":{");
        first = true;
        for (const auto& [key, value] : step.params) {
            if (!std::exchange(first, false)) writer.append(",");
            writer.string(key);
            writer.append(":");
            writer.scalar(value);
        }
        writer.append("}}");
    }

    static MacroStepReport run_step(const rmlui_visual::ActionRegistry& actions, const MacroReplayOptions& options,
            const MacroStep& step, std::size_t index) {
        const auto result = [&](MacroStepOutcome outcome, std::string reason = {}) {
            return MacroStepReport{index, step.action_id, outcome, std::move(reason)};
        };
        using Outcome = MacroStepOutcome;
        if (is_meta_action(step.action_id)) return result(Outcome::RefusedMetaAction, "Macro controls cannot run in a macro.");
        std::string reason;
        if (!valid_params(step.params, &reason)) return result(Outcome::RefusedInvalidParameters, std::move(reason));
        auto context = step.context;
        if (options.current_context) {
            for (const auto& [name, member] : macro_detail::context_fields) {
                auto& recorded = context.*member;
                const auto& current = (*options.current_context).*member;
                if (recorded.empty()) recorded = current;
                else if (member != &macro_detail::Context::view && recorded != current)
                    return result(Outcome::RefusedStaleTarget, "Recorded target no longer matches " + std::string(name) + ".");
            }
        }
        try {
            if (options.target_validator && !options.target_validator(step, reason))
                return result(Outcome::RefusedStaleTarget, reason.empty() ? "Recorded target is unavailable." : std::move(reason));
            if (!actions.describe(step.action_id, context)) return result(Outcome::RefusedUnknownAction, "Unknown action.");
            const auto status = actions.status(step.action_id, context);
            if (!status.visible || !status.enabled)
                return result(Outcome::RefusedUnavailable, status.disabled_reason.empty() ? "Action is unavailable." : status.disabled_reason);
            if (options.dry_run) return result(Outcome::ValidatedDryRun);
            if (actions.invoke(step.action_id, context)) return result(Outcome::Executed);
            return result(Outcome::RefusedUnavailable, "Action is unavailable.");
        } catch (const std::exception& e) {
            return result(Outcome::RefusedUnavailable, e.what());
        }
    }

    MacroReplayReport run(const rmlui_visual::ActionRegistry& actions, const MacroReplayOptions& options) const {
        MacroReplayReport report;
        report.dry_run = options.dry_run;
        report.total_steps = steps_.size();
        if (replaying_) {
            report.ok = false;
            report.refused_steps = 1;
            report.steps.push_back({0, steps_.front().action_id, MacroStepOutcome::RefusedUnavailable,
                "A macro is already running."});
            return report;
        }
        struct RunGuard {
            bool& running;
            explicit RunGuard(bool& value) : running(value) { running = true; }
            ~RunGuard() { running = false; }
        } guard(replaying_);

        report.steps.reserve(steps_.size());
        for (std::size_t i = 0; i < steps_.size(); ++i) {
            report.steps.push_back(run_step(actions, options, steps_[i], i));
            switch (report.steps.back().outcome) {
            case MacroStepOutcome::Executed: ++report.executed_steps; break;
            case MacroStepOutcome::ValidatedDryRun: ++report.validated_steps; break;
            default: ++report.refused_steps; report.ok = false; break;
            }
            if (!report.ok && options.stop_on_error) break;
        }
        last_report_ = report;
        return report;
    }

public:
    void start(bool clear_existing = true) {
        if (replaying_) return;
        if (clear_existing) clear();
        last_error_.clear();
        recording_ = true;
    }
    void stop() { if (!replaying_) recording_ = false; }
    void clear() {
        if (replaying_) return;
        steps_.clear();
        name_.clear();
        last_error_.clear();
        last_report_.reset();
    }
    bool recording() const { return recording_; }
    bool replaying() const { return replaying_; }
    const std::vector<MacroStep>& steps() const { return steps_; }
    std::size_t step_count() const { return steps_.size(); }
    const std::string& last_error() const { return last_error_; }
    const std::optional<MacroReplayReport>& last_report() const { return last_report_; }
    static bool is_meta_action(std::string_view action_id) {
        return action_id.substr(0, macro_action_prefix.size()) == macro_action_prefix;
    }

    bool record(std::string_view action_id, const rmlui_visual::ActionContext& context = {}, MacroParams params = {},
            std::string_view category = {}, std::optional<CommandId> command_id = std::nullopt) {
        if (!recording_ || replaying_ || is_meta_action(action_id)) return false;
        if (steps_.size() >= max_steps) return error("Macro step limit exceeded.");
        if (!valid_param_key(action_id)) return error("Invalid macro action ID.");
        if (!valid_params(params, &last_error_)) return false;
        if (!macro_detail::valid_text(category)) return error("Invalid macro action category.");
        for (const auto& field : macro_detail::context_fields)
            if (!macro_detail::valid_text(context.*field.second)) return error("Invalid macro action context.");
        const auto resolved = find_command_by_action_id(action_id);
        if (command_id && command_id != resolved) return error("Macro command ID does not match its action.");
        steps_.push_back({std::string(action_id), resolved, std::string(category), context, std::move(params)});
        last_report_.reset();
        return true;
    }

    bool record_command(CommandId id, const rmlui_visual::ActionContext& context = {}, MacroParams params = {},
            std::string_view category = {}) {
        if (!recording_ || replaying_) return false;
        const auto index = static_cast<std::size_t>(id);
        if (index >= command_table.size()) return error("Invalid macro command ID.");
        return record(command(id).legacy_id, context, std::move(params), category, id);
    }

    std::string export_json(std::string_view name = {}) const {
        if (name.empty()) name = name_;
        if (!macro_detail::valid_text(name)) throw std::invalid_argument("Invalid macro name.");
        macro_detail::JsonWriter writer;
        writer.append("{\"schema\":");
        writer.string(schema_id);
        writer.append(",\"version\":");
        writer.scalar(schema_version);
        writer.append(",\"name\":");
        writer.string(name);
        writer.append(",\"steps\":[");
        for (std::size_t i = 0; i < steps_.size(); ++i) {
            writer.append(i == 0 ? "\n  " : ",\n  ");
            write_step(writer, steps_[i]);
        }
        writer.append(steps_.empty() ? "]}\n" : "\n]}\n");
        return writer.finish();
    }

    bool save_file(const std::filesystem::path& path, std::string_view name = {}) {
        try {
            const auto json = export_json(name);
            detail::AtomicExportFile file(path.u8string(), max_json_bytes);
            file.write(json.data(), json.size());
            file.commit();
            last_error_.clear();
            return true;
        } catch (const std::exception& e) { return error(e.what()); }
    }

    bool load_json(std::string_view json_text) {
        if (replaying_) return error("A macro is already running.");
        try {
            macro_detail::JsonReader reader(json_text);
            bool has_schema = false, has_version = false, has_steps = false;
            std::string name;
            std::vector<MacroStep> steps;
            reader.object([&](const std::string& key) {
                if (key == "schema") {
                    if (reader.string() != schema_id) reader.fail("Unsupported macro schema.");
                    has_schema = true;
                } else if (key == "version") {
                    const auto value = reader.scalar();
                    if (const auto* version = std::get_if<std::int64_t>(&value); !version || *version != schema_version)
                        reader.fail("Unsupported macro version.");
                    has_version = true;
                } else if (key == "name") name = reader.string();
                else if (key == "steps") {
                    reader.steps([&] { steps.push_back(read_step(reader)); });
                    has_steps = true;
                } else reader.fail("Unknown macro field.");
            });
            reader.finish();
            if (!has_schema || !has_version || !has_steps) reader.fail("Missing required macro fields.");
            name_.swap(name);
            steps_.swap(steps);
            last_error_.clear();
            last_report_.reset();
            return true;
        } catch (const std::exception& e) { return error(e.what()); }
    }

    bool load_file(const std::filesystem::path& path) {
        if (replaying_) return error("A macro is already running.");
        try {
            std::ifstream file(path, std::ios::binary);
            if (!file) return error("Cannot open macro file.");
            std::string data(max_json_bytes + 1, '\0');
            file.read(data.data(), static_cast<std::streamsize>(data.size()));
            if (file.bad() || (file.fail() && !file.eof())) return error("Cannot read macro file.");
            data.resize(static_cast<std::size_t>(file.gcount()));
            return load_json(data);
        } catch (const std::exception& e) { return error(e.what()); }
    }

    MacroReplayReport validate(const rmlui_visual::ActionRegistry& actions, MacroReplayOptions options = {}) const {
        options.dry_run = true;
        return run(actions, options);
    }
    MacroReplayReport replay(const rmlui_visual::ActionRegistry& actions, const MacroReplayOptions& options = {}) {
        return run(actions, options);
    }
};

} // namespace qpx::ui
