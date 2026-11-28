// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "qupathxx/project_batch.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace qpx {

enum class PipelineArtifactKind { File, ProjectBatchReport, JsonPayload, DigestToken };

struct PipelineArtifact {
    std::string name;
    PipelineArtifactKind kind = PipelineArtifactKind::File;
    std::string path;
    std::string media_type;
    std::string sha256;
    std::string payload_json;
    std::uint64_t bytes = 0;
};

struct PipelineInputSpec {
    std::string name;
    PipelineArtifactKind kind = PipelineArtifactKind::File;
    std::string source_stage_id;
    std::string source_output_name;
    std::string external_path;
    std::string expected_sha256;
    std::string value_json;
    std::string digest_sha256;

    static PipelineInputSpec from_stage(std::string name, PipelineArtifactKind kind,
        std::string source_stage_id, std::string source_output_name);
    static PipelineInputSpec from_file(std::string name, std::string external_path,
        std::string expected_sha256 = "");
    static PipelineInputSpec from_json(std::string name, std::string value_json);
    static PipelineInputSpec from_digest(std::string name, std::string digest_sha256);
};

struct PipelineOutputSpec {
    std::string name;
    PipelineArtifactKind kind = PipelineArtifactKind::File;
    bool required = true;
};

enum class PipelineErrorKind { None, Retryable, Fatal, Cancelled };

class PipelineRetryableError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class PipelineFatalError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct PipelineRetryPolicy {
    std::uint32_t max_attempts = 1;
    std::uint32_t initial_backoff_ms = 0;
    std::uint32_t max_backoff_ms = 0;
    double backoff_multiplier = 2.0;
    bool retry_on_io_error = false;

    void validate() const;
    std::uint64_t retry_delay_ms(std::uint32_t failed_attempt) const;
};

struct PipelineStageContext {
    std::string stage_id;
    std::string stage_key_sha256;
    std::string stage_output_directory;
    std::vector<PipelineArtifact> inputs;
    std::uint32_t attempt = 0;
    const std::atomic<bool>* cancelled = nullptr;

    const PipelineArtifact& input(const std::string& name) const;
};

struct PipelineStageOutput {
    std::vector<PipelineArtifact> outputs;
    std::string summary;
    std::optional<ProjectBatchReport> batch_report;
};

struct PipelineStage {
    std::string id;
    std::vector<std::string> depends_on;
    std::vector<PipelineInputSpec> inputs;
    std::vector<PipelineOutputSpec> outputs;
    std::string parameters_json = "{}";
    PipelineRetryPolicy retry;
    std::function<PipelineStageOutput(const PipelineStageContext&)> execute;
    std::function<PipelineErrorKind(const std::exception&)> classify_error;

    static PipelineStage from_project_batch(std::string id, std::vector<std::string> depends_on,
        ProjectBatchRequest request, PipelineRetryPolicy retry = {},
        std::vector<PipelineInputSpec> extra_inputs = {}, bool allow_partial = false);
    static PipelineStage from_pixel_batch_recipe(std::string id, std::vector<std::string> depends_on,
        std::string recipe_path, std::string expected_recipe_sha256 = "",
        PipelineRetryPolicy retry = {}, std::vector<PipelineInputSpec> extra_inputs = {});
};

struct PipelineDag {
    std::vector<PipelineStage> stages;

    void validate() const;
    std::vector<std::string> topological_order() const;
};

struct PipelineAttemptRecord {
    std::uint32_t attempt = 0;
    std::string state;
    PipelineErrorKind error_kind = PipelineErrorKind::None;
    std::string error;
    std::uint64_t scheduled_backoff_ms = 0;
    double elapsed_ms = 0.0;
};

enum class PipelineFailurePolicy { Stop, ContinueIndependent };
enum class PipelineReplayPolicy { Resume, Recompute, StrictReplay };

struct PipelineRunOptions {
    PipelineFailurePolicy failure = PipelineFailurePolicy::Stop;
    PipelineReplayPolicy replay = PipelineReplayPolicy::Resume;
    bool refuse_stale_checkpoint = false;
    std::string engine_identity_override;
    std::uint64_t max_artifact_bytes = 1024ULL * 1024 * 1024;
    std::size_t max_checkpoint_bytes = 16u * 1024 * 1024;
    std::size_t max_report_bytes = 64u * 1024 * 1024;

    void validate() const;
};

struct PipelineStageResult {
    std::string stage_id;
    std::string state;
    std::string error;
    PipelineErrorKind error_kind = PipelineErrorKind::None;
    bool reused = false;
    std::string stage_key_sha256;
    std::string parameters_sha256;
    std::string output_seal_sha256;
    std::string checkpoint_path;
    std::vector<PipelineArtifact> inputs;
    std::vector<PipelineArtifact> outputs;
    std::vector<PipelineAttemptRecord> attempts;
    std::string summary;
    double elapsed_ms = 0.0;
    // The fresh executor may supply the typed report. Its file is also a
    // declared artifact and is available on replay.
    std::optional<ProjectBatchReport> batch_report;
};

struct PipelineDagReport {
    std::string state = "idle";
    std::string error;
    std::string report_path;
    std::string engine_identity;
    std::string graph_sha256;
    std::size_t saved = 0;
    std::size_t reused = 0;
    std::size_t failed = 0;
    std::size_t skipped = 0;
    std::size_t cancelled_stages = 0;
    double elapsed_ms = 0.0;
    std::vector<std::string> execution_order;
    std::vector<PipelineStageResult> stages;
};

// Observes terminal stage results on the calling thread, after any checkpoint
// commit. Input identity and checkpoint integrity refusals are also thrown to
// the synchronous caller after the terminal audit is published.
PipelineDagReport run_pipeline_dag(const PipelineDag&, const std::string& output_directory,
    PipelineRunOptions options = {}, const std::atomic<bool>* cancelled = nullptr,
    const std::function<void(const PipelineStageResult&)>& on_stage = {});
std::string pipeline_stage_result_json(const PipelineStageResult&);
std::string pipeline_dag_report_json(const PipelineDagReport&);
std::string default_pipeline_engine_identity();

struct PipelineDagStats {
    std::string state = "idle";
    std::string error;
    std::size_t completed_stages = 0;
    std::size_t total_stages = 0;
    double elapsed_ms = 0.0;
};

class PipelineDagJob {
public:
    PipelineDagJob();
    ~PipelineDagJob();
    PipelineDagJob(const PipelineDagJob&) = delete;
    PipelineDagJob& operator=(const PipelineDagJob&) = delete;

    bool request(const PipelineDag&, const std::string& output_directory, PipelineRunOptions options = {});
    PipelineDagStats poll();
    PipelineDagStats wait();
    void cancel();
    bool busy() const;
    std::shared_ptr<const PipelineDagReport> result() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
