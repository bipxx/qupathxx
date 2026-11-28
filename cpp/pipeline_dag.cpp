// SPDX-License-Identifier: AGPL-3.0-only
#include "pipeline_dag.hpp"

#include "atomic_export.hpp"
#include "filesystem_access.hpp"
#include "json_string.hpp"
#include "qupathxx/file_fingerprint.hpp"
#include "qupathxx/provenance.hpp"
#include "qupathxx/workflow.hpp"
#include "sha256.hpp"
#include "strict_json.hpp"
#include "utf8_text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <initializer_list>
#include <ios>
#include <limits>
#include <memory>
#include <optional>
#include <queue>
#include <random>
#include <ratio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace qpx {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using detail::access_path;
using detail::bounded_utf8;

constexpr std::size_t stage_limit = 1024;
constexpr std::size_t port_limit = 256;
constexpr std::uint32_t attempt_limit = 16;
constexpr std::uint32_t backoff_limit_ms = 300000;
constexpr std::size_t text_limit = 32768;
constexpr std::size_t json_text_limit = 64u * 1024 * 1024;
constexpr const char* checkpoint_schema = "qpx.pipeline-stage-checkpoint/1";

bool cancelled_now(const std::atomic<bool>* cancelled) {
    return cancelled && cancelled->load(std::memory_order_relaxed);
}

double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::string error_text(const std::exception& error) {
    std::string result = error.what();
    try {
        bounded_utf8(result, text_limit);
    } catch (const std::invalid_argument&) {
        return "Pipeline operation failed with invalid or oversized error text";
    }
    return result;
}

bool is_sha256(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

void require_identifier(std::string_view value, const char* label) {
    if (value.empty() || value.size() > 128 || value.front() == '.' ||
        value.find("..") != std::string_view::npos ||
        value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") !=
            std::string_view::npos) {
        throw std::invalid_argument(std::string("invalid pipeline ") + label);
    }
}

const char* artifact_kind_name(PipelineArtifactKind kind) {
    switch (kind) {
        case PipelineArtifactKind::File: return "file";
        case PipelineArtifactKind::ProjectBatchReport: return "project_batch_report";
        case PipelineArtifactKind::JsonPayload: return "json_payload";
        case PipelineArtifactKind::DigestToken: return "digest_token";
    }
    throw std::invalid_argument("invalid pipeline artifact kind");
}

constexpr PipelineArtifactKind artifact_kinds[] = {
    PipelineArtifactKind::File, PipelineArtifactKind::ProjectBatchReport,
    PipelineArtifactKind::JsonPayload, PipelineArtifactKind::DigestToken
};

PipelineArtifactKind parse_artifact_kind(const Json& value) {
    for (const auto kind : artifact_kinds) {
        if (value == artifact_kind_name(kind)) return kind;
    }
    throw std::invalid_argument("invalid checkpoint artifact kind");
}

bool file_kind(PipelineArtifactKind kind) {
    return kind == PipelineArtifactKind::File || kind == PipelineArtifactKind::ProjectBatchReport;
}

const char* error_kind_name(PipelineErrorKind kind) {
    switch (kind) {
        case PipelineErrorKind::None: return "none";
        case PipelineErrorKind::Retryable: return "retryable";
        case PipelineErrorKind::Fatal: return "fatal";
        case PipelineErrorKind::Cancelled: return "cancelled";
    }
    throw std::invalid_argument("invalid pipeline error kind");
}

Json strict_json(const std::string& text, const char* label) {
    detail::StrictJson strict(label);
    if (!Json::sax_parse(text, &strict)) throw std::invalid_argument(std::string("invalid ") + label);
    return Json::parse(text);
}

std::string canonical_json(const std::string& text, const char* label) {
    bounded_utf8(text, json_text_limit);
    return strict_json(text, label).dump();
}

std::string sha256(std::string_view value) {
    Sha256 digest;
    if (!value.empty()) digest.update(value.data(), value.size());
    return digest.finish();
}

void hash_text(Sha256& digest, std::string_view value) {
    digest.integer(value.size());
    if (!value.empty()) digest.update(value.data(), value.size());
}

std::string sealed_json(std::string_view domain, const Json& value) {
    Sha256 digest;
    hash_text(digest, domain);
    hash_text(digest, value.dump());
    return digest.finish();
}

fs::path normalized_path(const std::string& value) {
    bounded_utf8(value, text_limit);
    auto path = fs::u8path(detail::export_path(value));
    if (path.has_relative_path() && path.filename().empty()) path = path.parent_path();
    bounded_utf8(path.u8string(), text_limit);
    return path;
}

template<class Port>
void sort_ports(std::vector<Port>& ports) {
    std::sort(ports.begin(), ports.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
}

template<class Port>
auto find_port(const std::vector<Port>& ports, const std::string& name) {
    const auto it = std::lower_bound(ports.begin(), ports.end(), name,
        [](const auto& port, const auto& key) { return port.name < key; });
    return it != ports.end() && it->name == name ? it : ports.end();
}

template<class Port>
void require_sorted_ports(const std::vector<Port>& ports, const char* label) {
    for (std::size_t i = 0; i < ports.size(); ++i) {
        require_identifier(ports[i].name, label);
        if (i && ports[i - 1].name >= ports[i].name) {
            throw std::invalid_argument(std::string("duplicate or unordered pipeline ") + label);
        }
    }
}

struct PreparedStage {
    const PipelineStage* definition;
    std::string parameters;
    std::vector<std::size_t> dependencies;
    std::vector<PipelineInputSpec> inputs;
    std::vector<PipelineOutputSpec> outputs;
};

struct Plan {
    std::vector<PreparedStage> stages;
    std::vector<std::size_t> order;
};

// Kahn leaves both cyclic nodes and their blocked descendants. Strongly
// connected components identify the actual cycle participants in that remainder.
[[noreturn]] void reject_cycles(const Plan& plan, const std::vector<std::size_t>& indegree) {
    const auto size = plan.stages.size();
    std::vector<std::size_t> index(size, size), low(size), stack;
    std::vector<bool> on_stack(size, false), cyclic(size, false);
    std::size_t next = 0;
    const auto visit = [&](const auto& self, std::size_t node) -> void {
        index[node] = low[node] = next++;
        stack.push_back(node);
        on_stack[node] = true;
        const auto& deps = plan.stages[node].dependencies;
        for (const auto dep : deps) {
            if (indegree[dep] == 0) continue;
            if (index[dep] == size) {
                self(self, dep);
                low[node] = std::min(low[node], low[dep]);
            } else if (on_stack[dep]) {
                low[node] = std::min(low[node], index[dep]);
            }
        }
        if (low[node] != index[node]) return;
        const bool component_is_cyclic = stack.back() != node || std::binary_search(deps.begin(), deps.end(), node);
        while (true) {
            const auto member = stack.back();
            stack.pop_back();
            on_stack[member] = false;
            cyclic[member] = component_is_cyclic;
            if (member == node) break;
        }
    };
    for (std::size_t node = 0; node < size; ++node) {
        if (indegree[node] != 0 && index[node] == size) visit(visit, node);
    }
    std::string message = "pipeline dependency cycle:";
    for (std::size_t i = 0; i < size; ++i) {
        if (cyclic[i]) message += ' ' + plan.stages[i].definition->id;
    }
    throw std::invalid_argument(message);
}

Plan prepare_graph(const PipelineDag& dag) {
    if (dag.stages.size() > stage_limit) throw std::invalid_argument("pipeline exceeds 1024 stages");
    Plan plan;
    plan.stages.reserve(dag.stages.size());
    for (const auto& stage : dag.stages) {
        require_identifier(stage.id, "stage ID");
        if (stage.depends_on.size() > port_limit || stage.inputs.size() > port_limit ||
            stage.outputs.size() > port_limit) {
            throw std::invalid_argument("pipeline stage exceeds 256 dependencies, inputs or outputs");
        }
        stage.retry.validate();
        plan.stages.push_back({&stage, canonical_json(stage.parameters_json, "pipeline parameters"),
            {}, stage.inputs, stage.outputs});
    }
    std::sort(plan.stages.begin(), plan.stages.end(), [](const auto& a, const auto& b) {
        return a.definition->id < b.definition->id;
    });
    const auto find_stage = [&](const std::string& id) -> std::size_t {
        const auto found = std::lower_bound(plan.stages.begin(), plan.stages.end(), id,
            [](const auto& stage, const auto& key) { return stage.definition->id < key; });
        if (found == plan.stages.end() || found->definition->id != id) {
            throw std::invalid_argument("unknown pipeline dependency: " + id);
        }
        return static_cast<std::size_t>(found - plan.stages.begin());
    };
    const auto size = plan.stages.size();
    std::vector<std::size_t> indegree(size);
    std::vector<std::vector<std::size_t>> dependents(size);
    for (std::size_t i = 0; i < size; ++i) {
        auto& stage = plan.stages[i];
        if (i && plan.stages[i - 1].definition->id == stage.definition->id) {
            throw std::invalid_argument("duplicate pipeline stage ID: " + stage.definition->id);
        }
        sort_ports(stage.inputs);
        sort_ports(stage.outputs);
        require_sorted_ports(stage.inputs, "input name");
        require_sorted_ports(stage.outputs, "output name");
        for (const auto& output : stage.outputs) (void)artifact_kind_name(output.kind);
        for (const auto& dep : stage.definition->depends_on) {
            require_identifier(dep, "dependency ID");
            stage.dependencies.push_back(find_stage(dep));
        }
        auto& deps = stage.dependencies;
        std::sort(deps.begin(), deps.end());
        if (std::adjacent_find(deps.begin(), deps.end()) != deps.end()) {
            throw std::invalid_argument("duplicate pipeline dependency for stage " + stage.definition->id);
        }
        indegree[i] = deps.size();
        for (const auto dep : deps) dependents[dep].push_back(i);
    }

    std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<std::size_t>> ready;
    for (std::size_t i = 0; i < size; ++i) {
        if (!indegree[i]) ready.push(i);
    }
    while (!ready.empty()) {
        const auto node = ready.top();
        ready.pop();
        plan.order.push_back(node);
        for (const auto dependent : dependents[node]) {
            if (--indegree[dependent] == 0) ready.push(dependent);
        }
    }
    if (plan.order.size() != size) reject_cycles(plan, indegree);

    for (auto& stage : plan.stages) {
        for (auto& input : stage.inputs) {
            const bool wired = !input.source_stage_id.empty() || !input.source_output_name.empty();
            const bool path = !input.external_path.empty();
            const bool pin = !input.expected_sha256.empty();
            const bool json = !input.value_json.empty();
            const bool token = !input.digest_sha256.empty();
            if (wired) {
                require_identifier(input.source_stage_id, "source stage ID");
                require_identifier(input.source_output_name, "source output name");
                const auto source = find_stage(input.source_stage_id);
                const auto& outputs = plan.stages[source].outputs;
                const auto output = find_port(outputs, input.source_output_name);
                if (path || pin || json || token ||
                    !std::binary_search(stage.dependencies.begin(), stage.dependencies.end(), source) ||
                    output == outputs.end() || output->kind != input.kind) {
                    throw std::invalid_argument("invalid pipeline input wire: " + stage.definition->id + "/" + input.name);
                }
            } else if (input.kind == PipelineArtifactKind::File && path && !json && !token &&
                       (!pin || is_sha256(input.expected_sha256))) {
                bounded_utf8(input.external_path, text_limit);
            } else if (input.kind == PipelineArtifactKind::JsonPayload && json && !path && !pin && !token) {
                input.value_json = canonical_json(input.value_json, "pipeline JSON input");
            } else if (input.kind == PipelineArtifactKind::DigestToken && token && !path && !pin && !json &&
                       is_sha256(input.digest_sha256)) {
                continue;
            } else {
                throw std::invalid_argument("invalid external pipeline input: " + stage.definition->id + "/" + input.name);
            }
        }
    }
    return plan;
}

void hash_output_specs(Sha256& digest, const std::vector<PipelineOutputSpec>& outputs) {
    digest.integer(outputs.size());
    for (const auto& output : outputs) {
        hash_text(digest, output.name);
        hash_text(digest, artifact_kind_name(output.kind));
        digest.integer(output.required ? 1 : 0);
    }
}

std::string graph_sha256(const Plan& plan) {
    Sha256 digest;
    hash_text(digest, "qpx.pipeline-graph/1");
    digest.integer(plan.stages.size());
    for (const auto& stage : plan.stages) {
        hash_text(digest, stage.definition->id);
        hash_text(digest, stage.parameters);
        digest.integer(stage.dependencies.size());
        for (const auto dep : stage.dependencies) hash_text(digest, plan.stages[dep].definition->id);
        digest.integer(stage.inputs.size());
        for (const auto& input : stage.inputs) {
            hash_text(digest, input.name);
            hash_text(digest, artifact_kind_name(input.kind));
            hash_text(digest, input.source_stage_id);
            hash_text(digest, input.source_output_name);
            hash_text(digest, input.external_path);
            hash_text(digest, input.expected_sha256);
            hash_text(digest, input.value_json);
            hash_text(digest, input.digest_sha256);
        }
        hash_output_specs(digest, stage.outputs);
        const auto& retry = stage.definition->retry;
        digest.integer(retry.max_attempts);
        digest.integer(retry.initial_backoff_ms);
        digest.integer(retry.max_backoff_ms);
        hash_text(digest, Json(retry.backoff_multiplier).dump());
        digest.integer(retry.retry_on_io_error ? 1 : 0);
    }
    return digest.finish();
}

std::string stage_key(const PreparedStage& stage, const std::vector<const PipelineStageResult*>& results,
                      const std::vector<PipelineArtifact>& inputs, const std::string& engine) {
    Sha256 digest;
    hash_text(digest, "qpx.pipeline-stage-key/1");
    hash_text(digest, stage.definition->id);
    hash_text(digest, stage.parameters);
    hash_text(digest, engine);
    digest.integer(stage.dependencies.size());
    for (const auto dep : stage.dependencies) {
        hash_text(digest, results[dep]->stage_id);
        hash_text(digest, results[dep]->output_seal_sha256);
    }
    digest.integer(inputs.size());
    for (const auto& input : inputs) {
        hash_text(digest, input.name);
        hash_text(digest, artifact_kind_name(input.kind));
        hash_text(digest, input.path);
        hash_text(digest, input.sha256);
        hash_text(digest, input.payload_json);
    }
    hash_output_specs(digest, stage.outputs);
    return digest.finish();
}

std::string output_seal(const std::string& stage, const std::string& key,
                        const std::vector<PipelineArtifact>& outputs) {
    Sha256 digest;
    hash_text(digest, "qpx.pipeline-stage-outputs/1");
    hash_text(digest, stage);
    hash_text(digest, key);
    digest.integer(outputs.size());
    for (const auto& output : outputs) {
        hash_text(digest, output.name);
        hash_text(digest, artifact_kind_name(output.kind));
        hash_text(digest, output.path);
        hash_text(digest, output.media_type);
        hash_text(digest, output.sha256);
        hash_text(digest, output.payload_json);
        digest.integer(output.bytes);
    }
    return digest.finish();
}

fs::file_type path_type(const fs::path& path) {
    const auto native = access_path(path, true);
    std::error_code error;
    const auto type = fs::symlink_status(native, error).type();
    if (error == std::errc::no_such_file_or_directory) return fs::file_type::not_found;
    if (error) throw fs::filesystem_error("cannot inspect pipeline path", path, error);
#ifdef _WIN32
    if (type == fs::file_type::directory || type == fs::file_type::regular) {
        const auto attributes = GetFileAttributesW(native.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            throw fs::filesystem_error("cannot inspect pipeline path attributes", path,
                std::error_code(static_cast<int>(GetLastError()), std::system_category()));
        }
        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return fs::file_type::symlink;
    }
#endif
    return type;
}

bool plain_directory(const fs::path& path) {
    const auto type = path_type(path);
    if (type == fs::file_type::directory) return true;
    if (type == fs::file_type::not_found) return false;
    throw PipelineFatalError("pipeline requires a plain directory: " + path.u8string());
}

void ensure_directory(const fs::path& path) {
    if (!plain_directory(path)) {
        fs::create_directories(access_path(path, true));
        if (!plain_directory(path)) throw PipelineFatalError("cannot create pipeline directory: " + path.u8string());
    }
}

class DirectoryLock {
    int fd_ = -1;

public:
    explicit DirectoryLock(const fs::path& root) {
        const auto path = root / ".qupathxx-pipeline.lock";
        const auto native = access_path(path, true);
        constexpr const char* error = "pipeline output directory is locked or unavailable";
        try {
            const auto type = path_type(path);
            if (type != fs::file_type::not_found && type != fs::file_type::regular) throw std::runtime_error(error);
        } catch (const fs::filesystem_error&) {
            throw std::runtime_error(error);
        }
#ifdef _WIN32
        if (_wsopen_s(&fd_, native.c_str(), _O_CREAT | _O_RDWR | _O_BINARY | _O_NOINHERIT,
                      _SH_DENYRW, _S_IREAD | _S_IWRITE) != 0) fd_ = -1;
#else
        fd_ = ::open(native.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
        if (fd_ >= 0) {
            struct stat status{};
            if (::fstat(fd_, &status) != 0 || !S_ISREG(status.st_mode) || ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
                ::close(fd_);
                fd_ = -1;
            }
        }
#endif
        if (fd_ < 0) throw std::runtime_error(error);
    }

    ~DirectoryLock() {
#ifdef _WIN32
        _close(fd_);
#else
        ::close(fd_);
#endif
    }
    DirectoryLock(const DirectoryLock&) = delete;
    DirectoryLock& operator=(const DirectoryLock&) = delete;
};

std::string random_token() {
    std::random_device random;
    constexpr char hex[] = "0123456789abcdef";
    std::string token(32, '0');
    for (auto& c : token) c = hex[random() & 15u];
    return token;
}

std::shared_ptr<const FileFingerprint> fingerprint_plain_file(const std::string& value,
    std::uint64_t max_bytes, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto path = fs::u8path(value);
    if (path_type(path) != fs::file_type::regular) {
        throw PipelineFatalError("pipeline artifact requires a plain file: " + value);
    }
    FileFingerprintOptions options;
    options.byte_limit = max_bytes;
    const auto verified = fingerprint_file(value, options, cancelled);
    if (path_type(path) != fs::file_type::regular) {
        throw PipelineFatalError("pipeline artifact ceased to be a plain file: " + value);
    }
    return verified;
}

void verify_file_artifact(const PipelineArtifact& artifact, const PipelineRunOptions& options,
                          const std::atomic<bool>* cancelled) {
    const auto current = fingerprint_plain_file(artifact.path, options.max_artifact_bytes, cancelled);
    if (current->sha256 != artifact.sha256 || current->bytes != artifact.bytes) {
        throw PipelineFatalError("SHA-256 or size differs for " + artifact.path);
    }
}

std::vector<PipelineArtifact> resolve_inputs(const Plan& plan, const PreparedStage& stage,
    const std::vector<const PipelineStageResult*>& results, const PipelineRunOptions& options,
    const std::atomic<bool>* cancelled) {
    std::vector<PipelineArtifact> inputs;
    inputs.reserve(stage.inputs.size());
    for (const auto& spec : stage.inputs) {
        workflow_checkpoint(cancelled);
        PipelineArtifact input;
        if (!spec.source_stage_id.empty()) {
            const auto dep = std::find_if(stage.dependencies.begin(), stage.dependencies.end(), [&](auto index) {
                return plan.stages[index].definition->id == spec.source_stage_id;
            });
            const auto& outputs = results[*dep]->outputs;
            const auto found = find_port(outputs, spec.source_output_name);
            if (found == outputs.end()) {
                throw std::invalid_argument("pipeline input requires absent output " + spec.source_stage_id + "/" + spec.source_output_name);
            }
            input = *found;
        } else if (spec.kind == PipelineArtifactKind::File) {
            input.path = normalized_path(spec.external_path).u8string();
            const auto current = fingerprint_plain_file(input.path, options.max_artifact_bytes, cancelled);
            if (!spec.expected_sha256.empty() && current->sha256 != spec.expected_sha256) {
                throw WorkflowInputChanged("pipeline input SHA-256 differs from its pin: " + input.path);
            }
            input.sha256 = current->sha256;
            input.bytes = current->bytes;
        } else if (spec.kind == PipelineArtifactKind::JsonPayload) {
            input.payload_json = spec.value_json;
            if (input.payload_json.size() > options.max_artifact_bytes) {
                throw std::length_error("pipeline JSON input exceeds artifact byte limit");
            }
            input.sha256 = sha256(input.payload_json);
            input.bytes = input.payload_json.size();
        } else {
            input.sha256 = spec.digest_sha256;
        }
        input.name = spec.name;
        input.kind = spec.kind;
        inputs.push_back(std::move(input));
    }
    return inputs;
}

void verify_inputs(const std::vector<PipelineArtifact>& inputs, const PreparedStage& stage,
                   const PipelineRunOptions& options, const std::atomic<bool>* cancelled,
                   bool upstream_only = false) {
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!file_kind(inputs[i].kind) || (upstream_only && stage.inputs[i].source_stage_id.empty())) continue;
        try {
            verify_file_artifact(inputs[i], options, cancelled);
        } catch (const WorkflowCancelled&) {
            throw;
        } catch (const std::exception& error) {
            workflow_checkpoint(cancelled);
            throw WorkflowInputChanged("pipeline input changed or cannot be verified: " + inputs[i].name +
                " (" + error_text(error) + ')');
        }
    }
}

void require_outputs(const std::vector<PipelineArtifact>& artifacts, const std::vector<PipelineOutputSpec>& specs) {
    require_sorted_ports(artifacts, "artifact name");
    for (const auto& actual : artifacts) {
        const auto spec = find_port(specs, actual.name);
        if (spec == specs.end() || spec->kind != actual.kind) {
            throw PipelineFatalError("undeclared pipeline output or wrong kind: " + actual.name);
        }
    }
    for (const auto& spec : specs) {
        if (spec.required && find_port(artifacts, spec.name) == artifacts.end()) {
            throw PipelineFatalError("missing required pipeline output: " + spec.name);
        }
    }
}

void complete_outputs(PipelineStageOutput& output, const PreparedStage& stage, const fs::path& work,
                      const PipelineRunOptions& options, const std::atomic<bool>* cancelled) {
    bounded_utf8(output.summary, text_limit);
    if (output.outputs.size() > port_limit) throw PipelineFatalError("pipeline executor returned too many outputs");
    sort_ports(output.outputs);
    require_outputs(output.outputs, stage.outputs);
    for (auto& artifact : output.outputs) {
        workflow_checkpoint(cancelled);
        bounded_utf8(artifact.media_type, text_limit);
        if (!artifact.payload_json.empty() || artifact.kind == PipelineArtifactKind::JsonPayload) {
            artifact.payload_json = canonical_json(artifact.payload_json, "pipeline artifact JSON");
            if (artifact.payload_json.size() > options.max_artifact_bytes) {
                throw std::length_error("pipeline artifact JSON exceeds byte limit");
            }
        }
        std::string actual_sha;
        std::uint64_t actual_bytes = 0;
        if (file_kind(artifact.kind)) {
            bounded_utf8(artifact.path, text_limit);
            if (artifact.path.empty()) throw PipelineFatalError("pipeline file output needs a path: " + artifact.name);
            artifact.path = normalized_path((work / fs::u8path(artifact.path)).u8string()).u8string();
            const auto current = fingerprint_plain_file(artifact.path, options.max_artifact_bytes, cancelled);
            actual_sha = current->sha256;
            actual_bytes = current->bytes;
        } else {
            if (!artifact.path.empty()) throw PipelineFatalError("pipeline scalar output cannot have a path: " + artifact.name);
            if (artifact.kind == PipelineArtifactKind::DigestToken) {
                if (!is_sha256(artifact.sha256)) throw PipelineFatalError("invalid pipeline digest output: " + artifact.name);
                continue;
            }
            actual_sha = sha256(artifact.payload_json);
            actual_bytes = artifact.payload_json.size();
        }
        if ((!artifact.sha256.empty() && artifact.sha256 != actual_sha) ||
            (artifact.bytes && artifact.bytes != actual_bytes)) {
            throw PipelineFatalError("pipeline output SHA-256 or size differs: " + artifact.name);
        }
        artifact.sha256 = std::move(actual_sha);
        artifact.bytes = actual_bytes;
    }
}

Json artifact_json(const PipelineArtifact& artifact) {
    return {{"name", artifact.name}, {"kind", artifact_kind_name(artifact.kind)}, {"path", artifact.path},
        {"media_type", artifact.media_type}, {"sha256", artifact.sha256},
        {"payload_json", artifact.payload_json}, {"bytes", artifact.bytes}};
}

Json artifacts_json(const std::vector<PipelineArtifact>& artifacts) {
    Json result = Json::array();
    for (const auto& artifact : artifacts) result.push_back(artifact_json(artifact));
    return result;
}

Json attempt_json(const PipelineAttemptRecord& attempt) {
    return {{"attempt", attempt.attempt}, {"state", attempt.state},
        {"error_kind", error_kind_name(attempt.error_kind)}, {"error", attempt.error},
        {"scheduled_backoff_ms", attempt.scheduled_backoff_ms}, {"elapsed_ms", attempt.elapsed_ms}};
}

Json attempts_json(const std::vector<PipelineAttemptRecord>& attempts) {
    Json result = Json::array();
    for (const auto& attempt : attempts) result.push_back(attempt_json(attempt));
    return result;
}

void require_fields(const Json& object, std::initializer_list<const char*> fields) {
    if (!object.is_object() || object.size() != fields.size()) throw std::invalid_argument("invalid checkpoint fields");
    for (const auto* field : fields) {
        if (!object.contains(field)) throw std::invalid_argument(std::string("missing checkpoint field ") + field);
    }
}

std::uint64_t unsigned_field(const Json& object, const char* name) {
    const auto& value = object.at(name);
    if (!value.is_number_unsigned()) throw std::invalid_argument(std::string("invalid checkpoint integer ") + name);
    return value.get<std::uint64_t>();
}

std::vector<PipelineArtifact> read_artifacts(const Json& values) {
    if (!values.is_array() || values.size() > port_limit) throw std::invalid_argument("invalid checkpoint artifacts");
    std::vector<PipelineArtifact> result;
    result.reserve(values.size());
    for (const auto& value : values) {
        require_fields(value, {"name", "kind", "path", "media_type", "sha256", "payload_json", "bytes"});
        PipelineArtifact artifact{value.at("name").get<std::string>(), parse_artifact_kind(value.at("kind")),
            value.at("path").get<std::string>(), value.at("media_type").get<std::string>(),
            value.at("sha256").get<std::string>(), value.at("payload_json").get<std::string>(),
            unsigned_field(value, "bytes")};
        bounded_utf8(artifact.media_type, text_limit);
        if (!is_sha256(artifact.sha256)) throw std::invalid_argument("invalid checkpoint artifact SHA-256");
        if (!artifact.payload_json.empty() &&
            canonical_json(artifact.payload_json, "pipeline checkpoint artifact JSON") != artifact.payload_json) {
            throw std::invalid_argument("noncanonical checkpoint artifact JSON");
        }
        if (file_kind(artifact.kind)) {
            if (normalized_path(artifact.path).u8string() != artifact.path) {
                throw std::invalid_argument("invalid checkpoint artifact path");
            }
        } else if (!artifact.path.empty()) {
            throw std::invalid_argument("checkpoint scalar artifact has a path");
        } else if (artifact.kind == PipelineArtifactKind::JsonPayload &&
            (artifact.payload_json.empty() || sha256(artifact.payload_json) != artifact.sha256 ||
             artifact.bytes != artifact.payload_json.size())) {
            throw std::invalid_argument("checkpoint JSON artifact identity differs");
        }
        result.push_back(std::move(artifact));
    }
    require_sorted_ports(result, "checkpoint artifact name");
    return result;
}

void verify_saved_attempts(const Json& values) {
    if (!values.is_array() || values.empty() || values.size() > attempt_limit) {
        throw std::invalid_argument("invalid checkpoint attempt history");
    }
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto& value = values[i];
        require_fields(value, {"attempt", "state", "error_kind", "error", "scheduled_backoff_ms", "elapsed_ms"});
        const bool last = i + 1 == values.size();
        const auto delay = unsigned_field(value, "scheduled_backoff_ms");
        const auto error = value.at("error").get<std::string>();
        const auto& elapsed = value.at("elapsed_ms");
        bounded_utf8(error, text_limit);
        if (unsigned_field(value, "attempt") != i + 1 ||
            value.at("state") != (last ? "succeeded" : "failed_retryable") ||
            value.at("error_kind") != (last ? "none" : "retryable") ||
            (last && (!error.empty() || delay != 0)) || delay > backoff_limit_ms ||
            !elapsed.is_number() || !std::isfinite(elapsed.get<double>()) || elapsed.get<double>() < 0.0) {
            throw std::invalid_argument("invalid checkpoint attempt record");
        }
    }
}

struct Checkpoint {
    std::string key, engine, parameters_sha, seal, summary, file_sha;
    std::vector<PipelineArtifact> inputs, outputs;
};

std::string read_checkpoint_text(const fs::path& path, std::size_t limit, const std::atomic<bool>* cancelled) {
    const auto native = access_path(path, true);
    const auto bytes = fs::file_size(native);
    if (bytes > limit) throw std::length_error("checkpoint exceeds byte limit");
    std::ifstream file(native, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open checkpoint file");
    std::string text(static_cast<std::size_t>(bytes), '\0');
    for (std::size_t at = 0; at < text.size();) {
        workflow_checkpoint(cancelled);
        const auto chunk = std::min<std::size_t>(text.size() - at, 65536);
        if (!file.read(text.data() + at, static_cast<std::streamsize>(chunk))) {
            throw std::runtime_error("cannot read complete checkpoint file");
        }
        at += chunk;
    }
    if (file.peek() != std::char_traits<char>::eof() || file.bad() || path_type(path) != fs::file_type::regular) {
        throw std::runtime_error("checkpoint changed while reading");
    }
    return text;
}

std::optional<Checkpoint> load_checkpoint(const fs::path& path, const std::string& id,
    const PipelineRunOptions& options, const std::atomic<bool>* cancelled) {
    try {
        const auto type = path_type(path);
        if (type == fs::file_type::not_found) return std::nullopt;
        if (type != fs::file_type::regular) throw std::invalid_argument("checkpoint must be a plain file");
        const auto text = read_checkpoint_text(path, options.max_checkpoint_bytes, cancelled);
        auto value = strict_json(text, "pipeline checkpoint");
        workflow_checkpoint(cancelled);
        require_fields(value, {"schema", "stage_id", "stage_key_sha256", "engine_identity", "parameters_sha256",
            "output_seal_sha256", "inputs", "outputs", "attempts", "summary", "checkpoint_seal_sha256"});
        if (value.at("schema") != checkpoint_schema || value.at("stage_id") != id) {
            throw std::invalid_argument("checkpoint schema or stage ID differs");
        }
        const auto seal = value.at("checkpoint_seal_sha256").get<std::string>();
        value.erase("checkpoint_seal_sha256");
        if (!is_sha256(seal) || seal != sealed_json("qpx.pipeline-stage-checkpoint-seal/1", value)) {
            throw std::invalid_argument("checkpoint seal mismatch");
        }
        Checkpoint checkpoint{value.at("stage_key_sha256").get<std::string>(),
            value.at("engine_identity").get<std::string>(), value.at("parameters_sha256").get<std::string>(),
            value.at("output_seal_sha256").get<std::string>(), value.at("summary").get<std::string>(), sha256(text),
            read_artifacts(value.at("inputs")), read_artifacts(value.at("outputs"))};
        bounded_utf8(checkpoint.engine, text_limit);
        bounded_utf8(checkpoint.summary, text_limit);
        verify_saved_attempts(value.at("attempts"));
        if (checkpoint.engine.empty() || !is_sha256(checkpoint.key) || !is_sha256(checkpoint.parameters_sha) ||
            checkpoint.seal != output_seal(id, checkpoint.key, checkpoint.outputs)) {
            throw std::invalid_argument("checkpoint identity or output seal mismatch");
        }
        return checkpoint;
    } catch (const WorkflowCancelled&) {
        throw;
    } catch (const std::exception& error) {
        workflow_checkpoint(cancelled);
        throw PipelineFatalError("corrupt pipeline checkpoint for stage " + id + ": " + error_text(error));
    }
}

void verify_checkpoint_outputs(const Checkpoint& checkpoint, const PreparedStage& stage,
                               const PipelineRunOptions& options, const std::atomic<bool>* cancelled) {
    try {
        require_outputs(checkpoint.outputs, stage.outputs);
        for (const auto& artifact : checkpoint.outputs) {
            workflow_checkpoint(cancelled);
            if (file_kind(artifact.kind)) verify_file_artifact(artifact, options, cancelled);
            else if (artifact.kind == PipelineArtifactKind::JsonPayload && artifact.bytes > options.max_artifact_bytes) {
                throw std::length_error("checkpoint JSON artifact exceeds byte limit");
            }
        }
    } catch (const WorkflowCancelled&) {
        throw;
    } catch (const std::exception& error) {
        workflow_checkpoint(cancelled);
        throw PipelineFatalError("checkpoint output artifact missing or corrupted for stage " +
            stage.definition->id + ": " + error_text(error));
    }
}

void verify_checkpoint_destination(const fs::path& path, const Checkpoint* prior, const PipelineRunOptions& options,
                                   const std::atomic<bool>* cancelled) {
    try {
        const auto type = path_type(path);
        if (!prior && type == fs::file_type::not_found) return;
        if (prior && type == fs::file_type::regular &&
            sha256(read_checkpoint_text(path, options.max_checkpoint_bytes, cancelled)) == prior->file_sha) return;
    } catch (const WorkflowCancelled&) {
        throw;
    } catch (const std::exception& error) {
        workflow_checkpoint(cancelled);
        throw WorkflowInputChanged("cannot verify pipeline checkpoint destination: " + error_text(error));
    }
    throw WorkflowInputChanged("pipeline checkpoint destination changed during execution: " + path.u8string());
}

void write_checkpoint(const fs::path& path, const PipelineStageResult& result, const PipelineStageOutput& output,
    const PipelineAttemptRecord& success, const std::string& engine, const std::string& output_sha,
    const Checkpoint* prior, const PreparedStage& stage, const PipelineRunOptions& options,
    const std::atomic<bool>* cancelled) {
    if (prior) {
        const auto destination = access_path(path, true);
        const auto aliases_destination = [&](const PipelineArtifact& artifact) {
            std::error_code error;
            return file_kind(artifact.kind) && fs::equivalent(destination, access_path(fs::u8path(artifact.path), true), error);
        };
        if (std::any_of(result.inputs.begin(), result.inputs.end(), aliases_destination) ||
            std::any_of(output.outputs.begin(), output.outputs.end(), aliases_destination)) {
            throw PipelineFatalError("pipeline artifacts cannot alias the checkpoint being published");
        }
    }
    auto attempts = attempts_json(result.attempts);
    attempts.push_back(attempt_json(success));
    Json value = {{"schema", checkpoint_schema}, {"stage_id", result.stage_id},
        {"stage_key_sha256", result.stage_key_sha256}, {"engine_identity", engine},
        {"parameters_sha256", result.parameters_sha256}, {"output_seal_sha256", output_sha},
        {"inputs", artifacts_json(result.inputs)}, {"outputs", artifacts_json(output.outputs)},
        {"attempts", std::move(attempts)}, {"summary", output.summary}};
    value["checkpoint_seal_sha256"] = sealed_json("qpx.pipeline-stage-checkpoint-seal/1", value);
    const auto text = value.dump();
    workflow_checkpoint(cancelled);
    detail::AtomicExportFile file(access_path(path, true).u8string(), options.max_checkpoint_bytes, cancelled);
    file.write(text.data(), text.size());
    verify_inputs(result.inputs, stage, options, cancelled);
    verify_checkpoint_destination(path, prior, options, cancelled);
    workflow_checkpoint(cancelled);
    file.commit(true);
}

PipelineErrorKind classify_error(const PipelineStage& stage, const std::exception& error,
                                 const std::atomic<bool>* cancelled) {
    if (cancelled_now(cancelled) || dynamic_cast<const WorkflowCancelled*>(&error)) return PipelineErrorKind::Cancelled;
    if (dynamic_cast<const WorkflowInputChanged*>(&error) || dynamic_cast<const WorkflowOutputExists*>(&error) ||
        dynamic_cast<const PipelineFatalError*>(&error) || dynamic_cast<const std::logic_error*>(&error)) {
        return PipelineErrorKind::Fatal;
    }
    if (dynamic_cast<const PipelineRetryableError*>(&error)) return PipelineErrorKind::Retryable;
    if (dynamic_cast<const std::system_error*>(&error)) {
        return stage.retry.retry_on_io_error ? PipelineErrorKind::Retryable : PipelineErrorKind::Fatal;
    }
    if (stage.classify_error) {
        const auto kind = stage.classify_error(error);
        if (kind == PipelineErrorKind::Retryable || kind == PipelineErrorKind::Cancelled) return kind;
    }
    return PipelineErrorKind::Fatal;
}

void set_failed_attempt(PipelineAttemptRecord& record, const PipelineStage& stage,
                        const std::exception_ptr& failure, const std::atomic<bool>* cancelled) {
    try {
        std::rethrow_exception(failure);
    } catch (const std::exception& error) {
        record.error = error_text(error);
        try {
            record.error_kind = classify_error(stage, error, cancelled);
        } catch (const WorkflowCancelled&) {
            record.error_kind = PipelineErrorKind::Cancelled;
        } catch (...) {
            record.error_kind = PipelineErrorKind::Fatal;
            record.error = "pipeline error classifier failed while handling: " + record.error;
        }
    } catch (...) {
        record.error = "unknown pipeline executor failure";
        record.error_kind = PipelineErrorKind::Fatal;
    }
    if (cancelled_now(cancelled)) record.error_kind = PipelineErrorKind::Cancelled;
    switch (record.error_kind) {
        case PipelineErrorKind::Retryable: record.state = "failed_retryable"; break;
        case PipelineErrorKind::Cancelled: record.state = "cancelled"; break;
        default: record.state = "failed_fatal"; break;
    }
}

void wait_backoff(std::uint64_t delay_ms, const std::atomic<bool>* cancelled) {
    const auto delay = std::chrono::milliseconds(static_cast<std::chrono::milliseconds::rep>(delay_ms));
    const auto deadline = Clock::now() + delay;
    for (;;) {
        workflow_checkpoint(cancelled);
        const auto now = Clock::now();
        if (now >= deadline) return;
        const auto slice = std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(10));
        std::this_thread::sleep_for(std::min(deadline - now, slice));
    }
}

void set_stage_error(PipelineStageResult& result, PipelineErrorKind kind, std::string error) {
    result.state = kind == PipelineErrorKind::Cancelled ? "cancelled" : "failed";
    result.error_kind = kind;
    result.error = std::move(error);
}

void execute_stage(const PreparedStage& stage, const fs::path& root, const fs::path& path,
                   const std::string& engine, const Checkpoint* prior, const PipelineRunOptions& options,
                   const std::atomic<bool>* cancelled, PipelineStageResult& result) {
    const auto& definition = *stage.definition;
    if (!definition.execute) throw std::invalid_argument("missing pipeline executor for stage " + definition.id);
    const auto stage_directory = path.parent_path();
    ensure_directory(stage_directory.parent_path());
    ensure_directory(stage_directory);
    PipelineStageContext context{result.stage_id, result.stage_key_sha256, {}, result.inputs, 0, cancelled};
    result.attempts.reserve(definition.retry.max_attempts);
    for (std::uint32_t attempt = 1; attempt <= definition.retry.max_attempts; ++attempt) {
        workflow_checkpoint(cancelled);
        if (attempt > 1) verify_inputs(result.inputs, stage, options, cancelled);
        const auto started = Clock::now();
        PipelineAttemptRecord record;
        record.attempt = attempt;
        context.attempt = attempt;
        std::exception_ptr failure;
        bool input_changed = false;
        try {
            const auto work = stage_directory / ("attempt-" + random_token());
            if (!fs::create_directory(access_path(work, true))) {
                throw PipelineFatalError("pipeline attempt directory already exists");
            }
            // Use the literal namespace on Windows for long paths and names
            // that the ordinary Win32 path parser would reinterpret.
            context.stage_output_directory = access_path(work, detail::relative_locator(work, root).empty()).u8string();
            workflow_checkpoint(cancelled);
            auto output = definition.execute(context);
            workflow_checkpoint(cancelled);
            complete_outputs(output, stage, fs::u8path(context.stage_output_directory), options, cancelled);
            auto seal = output_seal(result.stage_id, result.stage_key_sha256, output.outputs);
            auto checkpoint_path = path.u8string();
            record.state = "succeeded";
            record.elapsed_ms = elapsed_ms(started);
            write_checkpoint(path, result, output, record, engine, seal, prior, stage, options, cancelled);
            result.state = "saved";
            result.checkpoint_path = std::move(checkpoint_path);
            result.output_seal_sha256 = std::move(seal);
            result.outputs = std::move(output.outputs);
            result.summary = std::move(output.summary);
            result.batch_report = std::move(output.batch_report);
            result.attempts.push_back(std::move(record));
            return;
        } catch (const WorkflowInputChanged&) {
            failure = std::current_exception();
            input_changed = true;
        } catch (...) {
            failure = std::current_exception();
        }
        record.elapsed_ms = elapsed_ms(started);
        set_failed_attempt(record, definition, failure, cancelled);
        const bool retry = record.error_kind == PipelineErrorKind::Retryable && attempt < definition.retry.max_attempts;
        if (retry) record.scheduled_backoff_ms = definition.retry.retry_delay_ms(attempt);
        result.attempts.push_back(std::move(record));
        const auto& recorded = result.attempts.back();
        if (!retry) {
            if (input_changed && recorded.error_kind == PipelineErrorKind::Fatal) std::rethrow_exception(failure);
            set_stage_error(result, recorded.error_kind, recorded.error);
            return;
        }
        wait_backoff(recorded.scheduled_backoff_ms, cancelled);
    }
}

void run_stage(const Plan& plan, const PreparedStage& stage, const std::vector<const PipelineStageResult*>& results,
    const fs::path& root, const std::string& engine, const PipelineRunOptions& options,
    const std::atomic<bool>* cancelled, PipelineStageResult& result) {
    workflow_checkpoint(cancelled);
    const auto stages = root / "stages";
    const auto directory = stages / fs::u8path(result.stage_id);
    const auto path = directory / "checkpoint.json";
    auto checkpoint = plain_directory(stages) && plain_directory(directory)
        ? load_checkpoint(path, result.stage_id, options, cancelled) : std::optional<Checkpoint>{};
    if (!checkpoint && options.replay == PipelineReplayPolicy::StrictReplay) {
        throw WorkflowInputChanged("strict replay requires an existing verified checkpoint for stage " + result.stage_id);
    }
    result.inputs = resolve_inputs(plan, stage, results, options, cancelled);
    verify_inputs(result.inputs, stage, options, cancelled, true);
    result.parameters_sha256 = sha256(stage.parameters);
    result.stage_key_sha256 = stage_key(stage, results, result.inputs, engine);
    if (checkpoint) {
        const bool matching = checkpoint->key == result.stage_key_sha256 && checkpoint->engine == engine;
        if (matching) {
            if (checkpoint->parameters_sha != result.parameters_sha256 ||
                artifacts_json(checkpoint->inputs) != artifacts_json(result.inputs)) {
                throw PipelineFatalError("checkpoint fields differ from the matching stage key for stage " + result.stage_id);
            }
            if (options.replay != PipelineReplayPolicy::Recompute) {
                verify_checkpoint_outputs(*checkpoint, stage, options, cancelled);
                result.checkpoint_path = path.u8string();
                result.output_seal_sha256 = std::move(checkpoint->seal);
                result.outputs = std::move(checkpoint->outputs);
                result.summary = std::move(checkpoint->summary);
                result.reused = true;
                result.state = "reused";
                return;
            }
        } else if (options.replay == PipelineReplayPolicy::StrictReplay ||
            (options.replay == PipelineReplayPolicy::Resume && options.refuse_stale_checkpoint)) {
            throw WorkflowInputChanged("stale pipeline checkpoint for stage " + result.stage_id +
                ": inputs, parameters, output declarations or engine identity differ");
        }
    }
    execute_stage(stage, root, path, engine, checkpoint ? &*checkpoint : nullptr, options, cancelled, result);
}

template<class Sink>
void emit_report_json(const PipelineDagReport& report, const Sink& write) {
    using detail::json_string;
    write("{\"schema\":\"qpx.pipeline-dag-report/1\",\"state\":" + json_string(report.state) +
        ",\"error\":" + json_string(report.error) + ",\"report_path\":" + json_string(report.report_path) +
        ",\"engine_identity\":" + json_string(report.engine_identity) + ",\"graph_sha256\":" + json_string(report.graph_sha256) +
        ",\"saved\":" + std::to_string(report.saved) + ",\"reused\":" + std::to_string(report.reused) +
        ",\"failed\":" + std::to_string(report.failed) + ",\"skipped\":" + std::to_string(report.skipped) +
        ",\"cancelled_stages\":" + std::to_string(report.cancelled_stages) +
        ",\"elapsed_ms\":" + Json(report.elapsed_ms).dump() +
        ",\"execution_order\":" + Json(report.execution_order).dump() + ",\"stages\":[");
    bool first = true;
    for (const auto& stage : report.stages) {
        if (!first) write(",");
        first = false;
        write(pipeline_stage_result_json(stage));
    }
    write("]}\n");
}

void publish_report(const fs::path& root, PipelineDagReport& report, std::size_t limit) {
    try {
        if (!plain_directory(root)) throw PipelineFatalError("pipeline output directory disappeared");
        const auto path = root / ("pipeline-run-" + random_token() + ".json");
        report.report_path = path.u8string();
        // The audit is written even if cancellation prevented any new stage checkpoint.
        detail::AtomicExportFile file(access_path(path, true).u8string(), limit);
        emit_report_json(report, [&](std::string_view part) { file.write(part.data(), part.size()); });
        file.commit(false);
    } catch (const std::exception& error) {
        report.state = "failed";
        report.error = "cannot publish pipeline report: " + error_text(error);
        report.report_path.clear();
    }
}

struct Run {
    PipelineDagReport report;
    std::exception_ptr refusal;
};

void record_stage_failure(const std::exception_ptr& failure, const std::atomic<bool>* cancelled,
                          PipelineStageResult& result, std::exception_ptr& refusal) {
    try {
        std::rethrow_exception(failure);
    } catch (const std::exception& error) {
        if (cancelled_now(cancelled) || dynamic_cast<const WorkflowCancelled*>(&error)) {
            set_stage_error(result, PipelineErrorKind::Cancelled, error_text(error));
        } else {
            if (!refusal && (dynamic_cast<const WorkflowInputChanged*>(&error) ||
                            dynamic_cast<const PipelineFatalError*>(&error))) refusal = failure;
            set_stage_error(result, PipelineErrorKind::Fatal, error_text(error));
        }
    } catch (...) {
        const auto kind = cancelled_now(cancelled) ? PipelineErrorKind::Cancelled : PipelineErrorKind::Fatal;
        set_stage_error(result, kind, "unknown pipeline stage failure");
    }
}

Run run_pipeline(const PipelineDag& dag, const std::string& directory, const PipelineRunOptions& options,
                 const std::atomic<bool>* cancelled, const std::function<void(const PipelineStageResult&)>& on_stage) {
    const auto started = Clock::now();
    Run run;
    auto& report = run.report;
    const auto pre_cancel = [&] {
        report.state = "cancelled";
        report.error = "Workflow cancelled";
        report.elapsed_ms = elapsed_ms(started);
    };
    if (cancelled_now(cancelled)) {
        pre_cancel();
        return run;
    }
    options.validate();
    const auto plan = prepare_graph(dag);
    const auto root = normalized_path(directory);
    report.engine_identity = options.engine_identity_override.empty()
        ? default_pipeline_engine_identity() : options.engine_identity_override;
    report.graph_sha256 = graph_sha256(plan);
    if (cancelled_now(cancelled)) {
        pre_cancel();
        return run;
    }
    ensure_directory(root);
    const DirectoryLock lock(root);
    std::vector<const PipelineStageResult*> results(plan.stages.size(), nullptr);
    report.stages.reserve(plan.stages.size());
    report.execution_order.reserve(plan.stages.size());
    bool stopped = false;
    bool interrupted = false;
    bool observer_failed = false;
    for (const auto index : plan.order) {
        const auto stage_started = Clock::now();
        const auto& stage = plan.stages[index];
        auto& result = report.stages.emplace_back();
        results[index] = &result;
        result.stage_id = stage.definition->id;
        const auto unavailable = std::find_if(stage.dependencies.begin(), stage.dependencies.end(), [&](auto dep) {
            return results[dep]->state != "saved" && results[dep]->state != "reused";
        });
        if (interrupted || cancelled_now(cancelled)) {
            set_stage_error(result, PipelineErrorKind::Cancelled, "Workflow cancelled");
        } else if (unavailable != stage.dependencies.end()) {
            result.state = "skipped_dependency";
            result.error = "pipeline dependency did not complete: " + results[*unavailable]->stage_id;
        } else if (stopped) {
            result.state = "skipped_stopped";
            result.error = "pipeline stopped after failure";
        } else {
            report.execution_order.push_back(result.stage_id);
            try {
                run_stage(plan, stage, results, root, report.engine_identity, options, cancelled, result);
            } catch (...) {
                record_stage_failure(std::current_exception(), cancelled, result, run.refusal);
            }
        }
        result.elapsed_ms = elapsed_ms(stage_started);
        if (result.state == "saved") ++report.saved;
        else if (result.state == "reused") ++report.reused;
        else if (result.state == "failed") {
            ++report.failed;
            if (report.error.empty()) report.error = result.error;
            stopped = options.failure == PipelineFailurePolicy::Stop;
        } else if (result.state == "cancelled") {
            ++report.cancelled_stages;
            interrupted = true;
        } else ++report.skipped;

        if (on_stage && !observer_failed) {
            try {
                on_stage(result);
            } catch (const WorkflowCancelled&) {
                interrupted = true;
                observer_failed = true;
            } catch (...) {
                observer_failed = true;
                stopped = true;
                if (!run.refusal) run.refusal = std::current_exception();
                report.error = "pipeline stage observer failed: " + workflow_failure_message(std::current_exception());
            }
        }
    }

    if (interrupted || cancelled_now(cancelled)) {
        report.state = "cancelled";
        if (report.error.empty()) report.error = "Workflow cancelled";
    } else if (observer_failed) {
        report.state = "failed";
    } else if (report.failed) {
        report.state = options.failure == PipelineFailurePolicy::ContinueIndependent && (report.saved || report.reused)
            ? "partial" : "failed";
    } else {
        report.state = "succeeded";
    }
    report.elapsed_ms = elapsed_ms(started);
    publish_report(root, report, options.max_report_bytes);
    return run;
}

PipelineStageOutput batch_output(ProjectBatchReport report, bool allow_partial) {
    if (report.state == "cancelled") throw WorkflowCancelled("project batch cancelled: " + report.error);
    if (report.state == "failed" && report.error == "batch output directory is locked or unavailable") {
        throw PipelineRetryableError(report.error);
    }
    if (report.state != "succeeded" && !(allow_partial && report.state == "partial")) {
        auto error = report.error;
        if (error.empty()) {
            const auto failed = std::find_if(report.images.begin(), report.images.end(),
                [](const auto& image) { return !image.error.empty(); });
            if (failed != report.images.end()) error = failed->error;
        }
        throw PipelineFatalError("project batch " + report.state + (error.empty() ? "" : ": " + error));
    }
    PipelineStageOutput output;
    output.summary = "project batch " + report.state;
    output.outputs.push_back({"batch_report", PipelineArtifactKind::ProjectBatchReport, report.report_path,
        "application/json", {}, {}, 0});
    output.batch_report = std::move(report);
    return output;
}

} // namespace

PipelineInputSpec PipelineInputSpec::from_stage(std::string name, PipelineArtifactKind kind,
    std::string source_stage_id, std::string source_output_name) {
    PipelineInputSpec spec;
    spec.name = std::move(name);
    spec.kind = kind;
    spec.source_stage_id = std::move(source_stage_id);
    spec.source_output_name = std::move(source_output_name);
    return spec;
}

PipelineInputSpec PipelineInputSpec::from_file(std::string name, std::string external_path, std::string expected_sha256) {
    PipelineInputSpec spec;
    spec.name = std::move(name);
    spec.external_path = std::move(external_path);
    spec.expected_sha256 = std::move(expected_sha256);
    return spec;
}

PipelineInputSpec PipelineInputSpec::from_json(std::string name, std::string value_json) {
    PipelineInputSpec spec;
    spec.name = std::move(name);
    spec.kind = PipelineArtifactKind::JsonPayload;
    spec.value_json = std::move(value_json);
    return spec;
}

PipelineInputSpec PipelineInputSpec::from_digest(std::string name, std::string digest_sha256) {
    PipelineInputSpec spec;
    spec.name = std::move(name);
    spec.kind = PipelineArtifactKind::DigestToken;
    spec.digest_sha256 = std::move(digest_sha256);
    return spec;
}

void PipelineRetryPolicy::validate() const {
    if (max_attempts < 1 || max_attempts > attempt_limit || initial_backoff_ms > 60000 ||
        max_backoff_ms > backoff_limit_ms || max_backoff_ms < initial_backoff_ms ||
        !std::isfinite(backoff_multiplier) || backoff_multiplier < 1.0 || backoff_multiplier > 10.0) {
        throw std::invalid_argument("invalid pipeline retry policy");
    }
}

std::uint64_t PipelineRetryPolicy::retry_delay_ms(std::uint32_t failed_attempt) const {
    validate();
    if (!failed_attempt) throw std::invalid_argument("pipeline retry attempt must be 1-based");
    if (!initial_backoff_ms) return 0;
    const auto scaled = initial_backoff_ms * std::pow(backoff_multiplier, static_cast<double>(failed_attempt - 1));
    return static_cast<std::uint64_t>(std::round(std::min(static_cast<double>(max_backoff_ms), scaled)));
}

const PipelineArtifact& PipelineStageContext::input(const std::string& name) const {
    const auto found = find_port(inputs, name);
    if (found == inputs.end()) throw std::invalid_argument("unknown pipeline input: " + name);
    return *found;
}

PipelineStage PipelineStage::from_project_batch(std::string id, std::vector<std::string> depends_on,
    ProjectBatchRequest request, PipelineRetryPolicy retry, std::vector<PipelineInputSpec> extra_inputs, bool allow_partial) {
    PipelineStage stage;
    stage.id = std::move(id);
    stage.depends_on = std::move(depends_on);
    stage.inputs = std::move(extra_inputs);
    stage.outputs = {{"batch_report", PipelineArtifactKind::ProjectBatchReport, true}};
    stage.retry = retry;
    stage.parameters_json = Json{{"kind", "project_batch"}, {"parameters_sha256", request.parameters_sha256()},
        {"image_count", request.image_count()}, {"object_count", request.object_count()},
        {"allow_partial", allow_partial}}.dump();
    stage.execute = [request = std::move(request), allow_partial](const PipelineStageContext& context) {
        const auto output = fs::u8path(context.stage_output_directory) / "batch";
        return batch_output(run_project_batch(request, output.u8string(), context.cancelled), allow_partial);
    };
    return stage;
}

PipelineStage PipelineStage::from_pixel_batch_recipe(std::string id, std::vector<std::string> depends_on,
    std::string recipe_path, std::string expected_recipe_sha256, PipelineRetryPolicy retry,
    std::vector<PipelineInputSpec> extra_inputs) {
    PipelineStage stage;
    stage.id = std::move(id);
    stage.depends_on = std::move(depends_on);
    stage.inputs = std::move(extra_inputs);
    stage.inputs.push_back(PipelineInputSpec::from_file("recipe", std::move(recipe_path), std::move(expected_recipe_sha256)));
    stage.outputs = {{"batch_report", PipelineArtifactKind::ProjectBatchReport, true}};
    stage.retry = retry;
    stage.parameters_json = R"({"kind":"pixel_batch_recipe"})";
    stage.execute = [](const PipelineStageContext& context) {
        const auto output = fs::u8path(context.stage_output_directory) / "batch";
        return batch_output(run_project_pixel_batch_recipe(context.input("recipe").path, output.u8string(), context.cancelled), false);
    };
    return stage;
}

void PipelineDag::validate() const { (void)prepare_graph(*this); }

std::vector<std::string> PipelineDag::topological_order() const {
    const auto plan = prepare_graph(*this);
    std::vector<std::string> result;
    result.reserve(plan.order.size());
    for (const auto index : plan.order) result.push_back(plan.stages[index].definition->id);
    return result;
}

void PipelineRunOptions::validate() const {
    if (failure != PipelineFailurePolicy::Stop && failure != PipelineFailurePolicy::ContinueIndependent) {
        throw std::invalid_argument("invalid pipeline failure policy");
    }
    if (replay != PipelineReplayPolicy::Resume && replay != PipelineReplayPolicy::Recompute &&
        replay != PipelineReplayPolicy::StrictReplay) {
        throw std::invalid_argument("invalid pipeline replay policy");
    }
    bounded_utf8(engine_identity_override, text_limit);
    if (!max_artifact_bytes || max_artifact_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
        !max_checkpoint_bytes || !max_report_bytes) {
        throw std::invalid_argument("invalid pipeline byte limits");
    }
}

std::string default_pipeline_engine_identity() {
    static const auto identity = [] {
        const auto e = build_environment();
        return sealed_json("qpx.pipeline-engine/1", {{"app_version", e->app_version},
            {"source_tree_sha256", e->source_tree_sha256}, {"git_revision", e->git_revision},
            {"compiler", e->compiler}, {"compiler_flags", e->compiler_flags}, {"configuration", e->configuration},
            {"platform", e->platform}, {"cmake_version", e->cmake_version}, {"geos_version", e->geos_version},
            {"openslide_version", e->openslide_version}, {"sqlite_version", e->sqlite_version},
            {"gui", e->gui}, {"python", e->python}, {"interchange", e->interchange}});
    }();
    return identity;
}

std::string pipeline_stage_result_json(const PipelineStageResult& result) {
    auto text = Json{{"stage_id", result.stage_id}, {"state", result.state}, {"error", result.error},
        {"error_kind", error_kind_name(result.error_kind)}, {"reused", result.reused},
        {"stage_key_sha256", result.stage_key_sha256}, {"parameters_sha256", result.parameters_sha256},
        {"output_seal_sha256", result.output_seal_sha256}, {"checkpoint_path", result.checkpoint_path},
        {"inputs", artifacts_json(result.inputs)}, {"outputs", artifacts_json(result.outputs)},
        {"attempts", attempts_json(result.attempts)}, {"summary", result.summary}, {"elapsed_ms", result.elapsed_ms}}.dump();
    if (result.batch_report) {
        text.pop_back();
        text += ",\"batch_report\":" + project_batch_report_json(*result.batch_report) + '}';
    }
    return text;
}

std::string pipeline_dag_report_json(const PipelineDagReport& report) {
    std::string text;
    emit_report_json(report, [&](std::string_view part) { text.append(part); });
    return text;
}

PipelineDagReport run_pipeline_dag(const PipelineDag& dag, const std::string& directory, PipelineRunOptions options,
    const std::atomic<bool>* cancelled, const std::function<void(const PipelineStageResult&)>& on_stage) {
    auto run = run_pipeline(dag, directory, options, cancelled, on_stage);
    if (run.refusal) std::rethrow_exception(run.refusal);
    return std::move(run.report);
}

struct PipelineDagJob::Impl {
    std::atomic<bool> cancelled{false};
    std::atomic<std::size_t> completed{0};
    Clock::time_point started;
    PipelineDagStats stats;
    std::shared_ptr<const PipelineDagReport> result;
    std::future<PipelineDagReport> future;
};

PipelineDagJob::PipelineDagJob() : impl_(std::make_unique<Impl>()) {}

PipelineDagJob::~PipelineDagJob() {
    cancel();
    if (busy()) impl_->future.wait();
}

bool PipelineDagJob::request(const PipelineDag& dag, const std::string& output_directory, PipelineRunOptions options) {
    poll();
    if (busy()) return false;
    options.validate();
    const auto directory = normalized_path(output_directory).u8string();
    impl_->cancelled.store(false, std::memory_order_relaxed);
    impl_->completed.store(0, std::memory_order_relaxed);
    impl_->stats = {};
    impl_->stats.state = "running";
    impl_->stats.total_stages = dag.stages.size();
    impl_->result.reset();
    impl_->started = Clock::now();
    try {
        impl_->future = std::async(std::launch::async, [state = impl_.get(), dag, directory, options = std::move(options)] {
            auto run = run_pipeline(dag, directory, options, &state->cancelled, [&](const PipelineStageResult&) {
                state->completed.fetch_add(1, std::memory_order_relaxed);
            });
            return std::move(run.report);
        });
    } catch (...) {
        impl_->stats.state = "failed";
        impl_->stats.error = workflow_failure_message(std::current_exception());
        throw;
    }
    return true;
}

PipelineDagStats PipelineDagJob::poll() {
    if (!busy()) return impl_->stats;
    impl_->stats.completed_stages = impl_->completed.load(std::memory_order_relaxed);
    impl_->stats.elapsed_ms = elapsed_ms(impl_->started);
    if (cancelled_now(&impl_->cancelled)) impl_->stats.state = "cancelling";
    if (impl_->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto report = impl_->future.get();
            impl_->stats.state = report.state;
            impl_->stats.error = report.error;
            impl_->stats.elapsed_ms = report.elapsed_ms;
            impl_->stats.completed_stages = report.stages.size();
            impl_->result = std::make_shared<const PipelineDagReport>(std::move(report));
        } catch (...) {
            impl_->stats.state = "failed";
            impl_->stats.error = workflow_failure_message(std::current_exception());
        }
    }
    return impl_->stats;
}

PipelineDagStats PipelineDagJob::wait() {
    if (busy()) impl_->future.wait();
    return poll();
}

void PipelineDagJob::cancel() { impl_->cancelled.store(true, std::memory_order_relaxed); }
bool PipelineDagJob::busy() const { return impl_->future.valid(); }
std::shared_ptr<const PipelineDagReport> PipelineDagJob::result() const { return impl_->result; }

} // namespace qpx

