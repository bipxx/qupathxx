// SPDX-License-Identifier: AGPL-3.0-only
#include "qupathxx/file_fingerprint.hpp"
#include "qupathxx/pipeline_dag.hpp"
#include "qupathxx/pixel_stream_file.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/workflow.hpp"
#include "../filesystem_access.hpp"
#include "object_forest_fixture.hpp"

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
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace qpx;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
using Kind = PipelineArtifactKind;
using Error = PipelineErrorKind;

void check(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

template<class Exception, class Run>
std::string throws_with(Run run, const std::string& expected) {
    try {
        run();
    } catch (const Exception& error) {
        const std::string message = error.what();
        check(message.find(expected) != std::string::npos, "unexpected exception text: " + message);
        return message;
    }
    throw std::runtime_error("expected exception containing: " + expected);
}

void write(const fs::path& path, const std::string& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << bytes;
    file.close();
    check(static_cast<bool>(file), "cannot write test file: " + path.u8string());
}

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    check(static_cast<bool>(file), "cannot read test file: " + path.u8string());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

fs::path checkpoint(const fs::path& root, const std::string& id) {
    return root / "stages" / fs::u8path(id) / "checkpoint.json";
}

std::size_t audit_count(const fs::path& root) {
    std::size_t result = 0;
    for (const auto& entry : fs::directory_iterator(root)) {
        const auto filename = entry.path().filename().u8string();
        if (filename.rfind("pipeline-run-", 0) == 0 && entry.path().extension() == ".json") ++result;
    }
    return result;
}

Json check_audit(const PipelineDagReport& report) {
    check(!report.report_path.empty() && fs::path(report.report_path).is_absolute(), "missing absolute report path");
    const auto stored = Json::parse(read(fs::u8path(report.report_path)));
    check(stored.at("schema") == "qpx.pipeline-dag-report/1" && stored == Json::parse(pipeline_dag_report_json(report)),
        "terminal report does not match its native result");
    for (std::size_t i = 0; i < report.stages.size(); ++i) {
        check(stored.at("stages").at(i) == Json::parse(pipeline_stage_result_json(report.stages[i])),
            "stage serialization differs from terminal report");
    }
    return stored;
}

const PipelineStageResult& stage_result(const PipelineDagReport& report, const std::string& id) {
    const auto found = std::find_if(report.stages.begin(), report.stages.end(), [&](const auto& stage) {
        return stage.stage_id == id;
    });
    check(found != report.stages.end(), "stage missing from terminal report: " + id);
    return *found;
}

PipelineStage stage(std::string id, std::vector<std::string> deps = {},
                    std::function<PipelineStageOutput(const PipelineStageContext&)> execute = {}) {
    PipelineStage result;
    result.id = std::move(id);
    result.depends_on = std::move(deps);
    result.execute = std::move(execute);
    return result;
}

PipelineArtifact scalar(std::string name, Kind kind, std::string sha256, std::string payload = {}) {
    return {std::move(name), kind, {}, {}, std::move(sha256), std::move(payload), 0};
}

PipelineStageOutput file_output(const PipelineStageContext& context, const std::string& contents,
                                const std::string& name = "file") {
    write(fs::u8path(context.stage_output_directory) / "result.txt", contents);
    return {{{name, Kind::File, "result.txt", "text/plain", {}, {}, 0}}, "file written", std::nullopt};
}

void order_and_typed_ports(const fs::path& work) {
    const std::string digest(64, 'a');
    const std::string canonical = R"({"a":1,"b":2})";
    constexpr const char* canonical_sha = "43258cff783fe7036d8a43033f830adfc60ec037382473548ac742b888292777";
    std::vector<std::string> calls;
    auto a = stage("a", {}, [&](const auto& context) {
        calls.push_back(context.stage_id);
        const auto& value = context.input("config");
        check(value.kind == Kind::JsonPayload && value.payload_json == canonical &&
            value.sha256 == canonical_sha && value.bytes == canonical.size() && value.path.empty(), "JSON input identity differs");
        check(context.input("pin").sha256 == digest, "digest input differs");
        PipelineStageOutput result;
        result.outputs = {scalar("token", Kind::DigestToken, digest, " [1, 2] "),
            scalar("json", Kind::JsonPayload, "", R"({ "b":2, "a":1 })")};
        return result;
    });
    a.inputs = {PipelineInputSpec::from_digest("pin", digest), PipelineInputSpec::from_json("config", R"({ "b":2, "a":1 })")};
    a.outputs = {{"token", Kind::DigestToken, true}, {"json", Kind::JsonPayload, true}, {"optional", Kind::File, false}};
    a.parameters_json = R"({ "y":true, "x":42 })";

    auto b = stage("b", {"a"}, [&](const auto& context) {
        calls.push_back(context.stage_id);
        check(context.input("source").sha256 == canonical_sha, "JSON wire delivered wrong identity");
        return PipelineStageOutput{};
    });
    b.inputs = {PipelineInputSpec::from_stage("source", Kind::JsonPayload, "a", "json")};
    auto c = stage("c", {"a"}, [&](const auto& context) {
        calls.push_back(context.stage_id);
        const auto& token = context.input("source");
        check(token.sha256 == digest && token.payload_json == "[1,2]", "digest wire delivered wrong identity");
        return PipelineStageOutput{};
    });
    c.inputs = {PipelineInputSpec::from_stage("source", Kind::DigestToken, "a", "token")};
    const auto collect = [&](const auto& context) {
        calls.push_back(context.stage_id);
        return PipelineStageOutput{};
    };
    const auto d = stage("d", {"c", "b"}, collect);
    const auto z = stage("z", {}, collect);
    PipelineDag dag{{z, d, c, a, b}};
    const std::vector<std::string> order{"a", "b", "c", "d", "z"};
    dag.validate();
    check(dag.topological_order() == order, "lexicographic ready heap order differs");
    const auto first = run_pipeline_dag(dag, (work / "order").u8string());
    check(first.state == "succeeded" && first.saved == order.size() && first.execution_order == order && calls == order,
        "fresh diamond executed out of order or failed: " + first.error);
    const auto engine = default_pipeline_engine_identity();
    check(engine.size() == 64 && engine.find_first_not_of("0123456789abcdef") == std::string::npos &&
        first.engine_identity == engine, "default engine identity differs");
    const auto& artifacts = stage_result(first, "a").outputs;
    check(artifacts.size() == 2 && artifacts[0].name == "json" && artifacts[0].sha256 == canonical_sha &&
        artifacts[0].payload_json == canonical && artifacts[0].bytes == canonical.size() && artifacts[1].name == "token",
        "executor outputs did not receive canonical identities and ordering");
    check_audit(first);

    calls.clear();
    std::reverse(dag.stages.begin(), dag.stages.end());
    for (auto& definition : dag.stages) {
        std::reverse(definition.depends_on.begin(), definition.depends_on.end());
        std::reverse(definition.inputs.begin(), definition.inputs.end());
        std::reverse(definition.outputs.begin(), definition.outputs.end());
        if (definition.id == "a") definition.parameters_json = R"({"x":42,"y":true})";
    }
    check(dag.topological_order() == order, "insertion order changed the topology");
    const auto second = run_pipeline_dag(dag, (work / "reordered").u8string());
    check(second.state == "succeeded" && second.saved == order.size() && second.execution_order == order &&
        calls == order && first.graph_sha256 == second.graph_sha256, "insertion order changed graph identity or execution");
    for (const auto& id : order) {
        check(stage_result(first, id).stage_key_sha256 == stage_result(second, id).stage_key_sha256 &&
            stage_result(first, id).output_seal_sha256 == stage_result(second, id).output_seal_sha256,
            "equivalent typed stages have different stable identities");
    }
}

void invalid_graphs(const fs::path& work) {
    const auto cycle = [](PipelineDag dag, const std::string& expected) {
        check(throws_with<std::invalid_argument>([&] { dag.validate(); }, "cycle") == expected, "wrong cycle participants");
        std::reverse(dag.stages.begin(), dag.stages.end());
        check(throws_with<std::invalid_argument>([&] { (void)dag.topological_order(); }, "cycle") == expected,
            "cycle diagnostics depend on insertion order");
    };
    cycle({{stage("self", {"self"})}}, "pipeline dependency cycle: self");
    cycle({{stage("b", {"a"}), stage("a", {"b"})}}, "pipeline dependency cycle: a b");
    cycle({{stage("c", {"a"}), stage("b", {"c"}), stage("a", {"b"})}}, "pipeline dependency cycle: a b c");
    cycle({{stage("c", {"a"}), stage("a", {"d"}), stage("descendant", {"a"}),
        stage("d", {"b", "c"}), stage("b", {"a"})}}, "pipeline dependency cycle: a b c d");
    cycle({{stage("a", {"b"}), stage("b", {"a", "bridge"}), stage("bridge", {"c"}),
        stage("c", {"d"}), stage("d", {"c"})}}, "pipeline dependency cycle: a b c d");
    const auto invalid = [](const PipelineDag& dag, const std::string& reason) {
        (void)throws_with<std::invalid_argument>([&] { dag.validate(); }, reason);
    };
    for (const auto& id : std::vector<std::string>{"", ".a", "a..b", "a/b", "a\\b", "a b", "a:b",
            "\xc3\xa9", std::string("a\0b", 3), std::string(129, 'a')}) {
        invalid({{stage(id)}}, "stage ID");
    }
    PipelineDag{{stage(std::string(128, 'a')), stage("a._-1")}}.validate();
    invalid({{stage("a"), stage("a")}}, "duplicate pipeline stage ID");
    invalid({{stage("a"), stage("b", {"a", "a"})}}, "duplicate pipeline dependency");
    invalid({{stage("a", {"absent"})}}, "unknown pipeline dependency");
    PipelineDag too_many;
    too_many.stages.resize(1025);
    invalid(too_many, "1024 stages");

    auto a = stage("a");
    a.outputs = {{"payload", Kind::File, true}};
    auto b = stage("b", {"a"});
    b.inputs = {PipelineInputSpec::from_stage("input", Kind::JsonPayload, "a", "payload")};
    invalid({{a, b}}, "invalid pipeline input wire");
    b.inputs = {PipelineInputSpec::from_stage("input", Kind::File, "a", "absent")};
    invalid({{a, b}}, "invalid pipeline input wire");
    b.inputs[0].source_output_name = "payload";
    b.depends_on.clear();
    invalid({{a, b}}, "invalid pipeline input wire");
    b.depends_on = {"a"};
    b.inputs[0].external_path = "also-external";
    invalid({{a, b}}, "invalid pipeline input wire");
    b.inputs[0].source_output_name.clear();
    invalid({{a, b}}, "source output name");
    b.inputs = {PipelineInputSpec::from_file("input", "source", std::string(64, 'A'))};
    invalid({{b, a}}, "invalid external pipeline input");
    b.inputs = {PipelineInputSpec::from_digest("input", "123")};
    invalid({{a, b}}, "invalid external pipeline input");
    b.inputs = {PipelineInputSpec::from_json("input", R"({"x":0,"x":1})")};
    invalid({{a, b}}, "duplicate JSON member");
    b.inputs = {PipelineInputSpec::from_json("input", "[false,]")};
    invalid({{a, b}}, "invalid pipeline JSON input");
    b.inputs = {PipelineInputSpec::from_json("input", "null"), PipelineInputSpec::from_digest("input", std::string(64, 'a'))};
    invalid({{a, b}}, "input name");
    b.inputs = {PipelineInputSpec::from_json("../input", "null")};
    invalid({{a, b}}, "input name");
    b.inputs.resize(257);
    invalid({{a, b}}, "256 dependencies, inputs or outputs");
    b.inputs.clear();
    b.depends_on.resize(257, "a");
    invalid({{a, b}}, "256 dependencies, inputs or outputs");
    a.outputs.push_back(a.outputs.front());
    invalid({{a}}, "output name");
    a.outputs.resize(257);
    invalid({{a}}, "256 dependencies, inputs or outputs");
    a.outputs.clear();
    a.parameters_json = "{} false";
    invalid({{a}}, "invalid pipeline parameters");

    std::size_t calls = 0;
    auto missing = stage("missing", {}, [&](const auto&) {
        ++calls;
        return PipelineStageOutput{};
    });
    missing.outputs = {{"required", Kind::File, true}};
    missing.retry.max_attempts = 4;
    const auto root = work / "missing-output";
    const auto report = run_pipeline_dag({{missing}}, root.u8string());
    const auto& result = stage_result(report, "missing");
    check(report.state == "failed" && calls == 1 && report.failed == 1 && result.attempts.size() == 1 &&
        result.error_kind == Error::Fatal && result.error.find("missing required pipeline output: required") != std::string::npos &&
        !fs::exists(checkpoint(root, "missing")), "missing required output was published or retried");
}

void retries(const fs::path& work) {
    for (const auto& invalid : std::initializer_list<PipelineRetryPolicy>{{0}, {17}, {2, 1, 0}, {2, 2, 1},
            {2, 60001, 60001}, {2, 1, 300001}, {2, 1, 2, 0.99}, {2, 1, 2, 10.01},
            {2, 1, 2, std::numeric_limits<double>::infinity()}, {2, 1, 2, std::numeric_limits<double>::quiet_NaN()}}) {
        (void)throws_with<std::invalid_argument>([&] { invalid.validate(); }, "retry policy");
    }
    PipelineRetryPolicy policy{3, 3, 20, 1.5};
    check(policy.retry_delay_ms(1) == 3 && policy.retry_delay_ms(2) == 5 && policy.retry_delay_ms(3) == 7 &&
        policy.retry_delay_ms(500) == 20 && PipelineRetryPolicy{}.retry_delay_ms(1) == 0, "backoff formula differs");
    (void)throws_with<std::invalid_argument>([&] { (void)policy.retry_delay_ms(0); }, "1-based");
    std::vector<std::string> attempts;
    auto flaky = stage("flaky", {}, [&](const auto& context) {
        const auto path = fs::u8path(context.stage_output_directory) / "result.txt";
        check(!fs::exists(path), "retry reused an attempt directory with partial output");
        attempts.push_back(context.stage_output_directory);
        check(context.attempt == attempts.size(), "executor attempt is not 1-based");
        if (context.attempt < 3) {
            write(path, "abandoned");
            throw PipelineRetryableError("transient " + std::to_string(context.attempt));
        }
        return file_output(context, "saved on third attempt");
    });
    flaky.retry = policy;
    flaky.outputs = {{"file", Kind::File, true}};
    const auto root = work / "retry-success";
    const auto report = run_pipeline_dag({{flaky}}, root.u8string());
    const auto& result = stage_result(report, "flaky");
    check(report.state == "succeeded" && report.saved == 1 && attempts.size() == 3 && result.attempts.size() == 3,
        "transient stage did not recover on the bounded third attempt: " + report.error);
    const std::vector<std::uint64_t> expected_backoff{3, 5, 0};
    for (std::size_t i = 0; i < expected_backoff.size(); ++i) {
        const auto& attempt = result.attempts[i];
        const bool failed = i < 2;
        check(attempt.attempt == i + 1 && attempt.state == (failed ? "failed_retryable" : "succeeded") &&
            attempt.error_kind == (failed ? Error::Retryable : Error::None) &&
            attempt.error == (failed ? "transient " + std::to_string(i + 1) : "") &&
            attempt.scheduled_backoff_ms == expected_backoff[i] && std::isfinite(attempt.elapsed_ms) && attempt.elapsed_ms >= 0,
            "retry attempt log differs");
    }
    const auto stored = Json::parse(read(checkpoint(root, "flaky")));
    check(stored.at("attempts") == Json::parse(pipeline_stage_result_json(result)).at("attempts"),
        "checkpoint lost retry history");
    check(read(fs::u8path(result.outputs.front().path)) == "saved on third attempt", "wrong attempt output was published");

    attempts.clear();
    flaky.retry.max_attempts = 2;
    const auto exhausted_root = work / "retry-exhausted";
    const auto exhausted = run_pipeline_dag({{flaky}}, exhausted_root.u8string());
    const auto& failed = stage_result(exhausted, "flaky");
    check(exhausted.state == "failed" && exhausted.failed == 1 && exhausted.saved == 0 && attempts.size() == 2 &&
        failed.state == "failed" && failed.error_kind == Error::Retryable && failed.error == "transient 2" &&
        failed.attempts.size() == 2 && failed.attempts[0].scheduled_backoff_ms == 3 &&
        failed.attempts[1].state == "failed_retryable" && failed.attempts[1].scheduled_backoff_ms == 0 &&
        !fs::exists(checkpoint(exhausted_root, "flaky")), "exhausted retry continued, published or recorded a phantom delay");
}

void failure_policies(const fs::path& work) {
    std::vector<std::string> calls;
    std::size_t classifier_calls = 0;
    auto fail = stage("a", {}, [&](const auto&) -> PipelineStageOutput {
        calls.push_back("a");
        throw PipelineFatalError("permanent");
    });
    fail.retry.max_attempts = 4;
    fail.classify_error = [&](const auto&) { ++classifier_calls; return Error::Retryable; };
    const auto success = [&](const auto& context) {
        calls.push_back(context.stage_id);
        return PipelineStageOutput{};
    };
    PipelineDag dag{{stage("c", {"b"}, success), fail, stage("b", {"a"}, success), stage("z", {}, success)}};
    PipelineRunOptions options;
    options.failure = PipelineFailurePolicy::ContinueIndependent;
    const auto partial = run_pipeline_dag(dag, (work / "continue").u8string(), options);
    check(partial.state == "partial" && partial.saved == 1 && partial.failed == 1 && partial.skipped == 2 &&
        partial.execution_order == std::vector<std::string>{"a", "z"} && calls == partial.execution_order,
        "ContinueIndependent failed to run exactly the independent stage");
    options.failure = PipelineFailurePolicy::Stop;
    calls.clear();
    const auto stopped = run_pipeline_dag(dag, (work / "stop").u8string(), options);
    check(stopped.state == "failed" && stopped.saved == 0 && stopped.failed == 1 && stopped.skipped == 3 &&
        stopped.execution_order == std::vector<std::string>{"a"} && calls == stopped.execution_order &&
        stage_result(stopped, "z").state == "skipped_stopped", "Stop ran an independent stage after failure");
    for (const auto* report : {&partial, &stopped}) {
        const auto& fatal = stage_result(*report, "a");
        check(fatal.error_kind == Error::Fatal && fatal.error == "permanent" && fatal.attempts.size() == 1 &&
            fatal.attempts.front().state == "failed_fatal" && fatal.attempts.front().scheduled_backoff_ms == 0 &&
            classifier_calls == 0, "fatal failure was overridden or retried");
        check(stage_result(*report, "b").state == "skipped_dependency" &&
            stage_result(*report, "c").state == "skipped_dependency" &&
            stage_result(*report, "b").attempts.empty() && stage_result(*report, "c").attempts.empty(),
            "transitive dependents did not stay blocked");
        check_audit(*report);
    }
}

void error_classification(const fs::path& work) {
    const auto run_case = [&](const std::string& name, const std::function<void()>& fail, bool retry_io,
                              Error expected, std::size_t expected_calls, std::size_t expected_classifications) {
        std::size_t calls = 0;
        std::size_t classifications = 0;
        auto task = stage(name, {}, [&](const auto&) -> PipelineStageOutput {
            ++calls;
            fail();
            return {};
        });
        task.retry.max_attempts = 2;
        task.retry.retry_on_io_error = retry_io;
        task.classify_error = [&](const auto&) { ++classifications; return Error::Retryable; };
        const auto result = run_pipeline_dag({{task}}, (work / name).u8string());
        const auto& item = result.stages.at(0);
        check(result.state == (expected == Error::Cancelled ? "cancelled" : "failed") &&
            item.error_kind == expected && item.attempts.size() == expected_calls &&
            calls == expected_calls && classifications == expected_classifications, "wrong error classification: " + name);
    };
    run_case("logic", [] { throw std::logic_error("logic"); }, true, Error::Fatal, 1, 0);
    run_case("invalid", [] { throw std::invalid_argument("invalid"); }, true, Error::Fatal, 1, 0);
    run_case("length", [] { throw std::length_error("length"); }, true, Error::Fatal, 1, 0);
    run_case("existing", [] { throw WorkflowOutputExists("exists"); }, true, Error::Fatal, 1, 0);
    run_case("cancelled-exception", [] { throw WorkflowCancelled("cancelled"); }, true, Error::Cancelled, 1, 0);
    run_case("unclassified", [] { throw std::runtime_error("transient"); }, false, Error::Retryable, 2, 2);
    const auto io = [] { throw std::system_error(std::make_error_code(std::errc::io_error)); };
    run_case("io-fatal", io, false, Error::Fatal, 1, 0);
    run_case("io-retry", io, true, Error::Retryable, 2, 0);
    const auto fs_error = [] { throw fs::filesystem_error("temporary", std::make_error_code(std::errc::io_error)); };
    run_case("fs-retry", fs_error, true, Error::Retryable, 2, 0);
    run_case("fs-fatal", fs_error, false, Error::Fatal, 1, 0);
}

void cancellation(const fs::path& work) {
    std::atomic<bool> cancelled{true};
    std::vector<std::string> calls;
    const auto produce = [&](const auto& context) {
        calls.push_back(context.stage_id);
        return file_output(context, context.stage_id);
    };
    auto a = stage("a", {}, produce);
    auto b = stage("b", {"a"}, produce);
    a.outputs = b.outputs = {{"file", Kind::File, true}};
    PipelineDag dag{{b, a}};
    const auto before = work / "no-directory" / "run";
    const auto pre = run_pipeline_dag(dag, before.u8string(), {}, &cancelled);
    check(pre.state == "cancelled" && pre.report_path.empty() && !fs::exists(before.parent_path()) &&
        pre.execution_order.empty() && calls.empty(), "pre-cancellation created output or called an executor");

    const auto root = work / "mid-run";
    cancelled.store(false);
    const auto interrupted = run_pipeline_dag(dag, root.u8string(), {}, &cancelled, [&](const auto& result) {
        if (result.stage_id == "a") {
            check(result.state == "saved" && fs::is_regular_file(checkpoint(root, "a")),
                "observer ran before the completed checkpoint was published");
            cancelled.store(true);
        }
    });
    check(interrupted.state == "cancelled" && interrupted.saved == 1 && interrupted.cancelled_stages == 1 &&
        interrupted.execution_order == std::vector<std::string>{"a"} && calls == interrupted.execution_order &&
        stage_result(interrupted, "b").state == "cancelled" && !fs::exists(checkpoint(root, "b")),
        "callback cancellation lost committed work or executed another stage");
    check_audit(interrupted);
    const auto checkpoint_bytes = read(checkpoint(root, "a"));
    cancelled.store(false);
    const auto resumed = run_pipeline_dag(dag, root.u8string(), {}, &cancelled);
    check(resumed.state == "succeeded" && resumed.saved == 1 && resumed.reused == 1 &&
        calls == std::vector<std::string>{"a", "b"} && read(checkpoint(root, "a")) == checkpoint_bytes,
        "resume after cancellation reran or rewrote completed work");
}

void async_and_backoff_cancellation(const fs::path& work) {
    std::atomic<std::size_t> calls{0};
    std::promise<void> entered_classification;
    auto entered = entered_classification.get_future();
    auto task = stage("backoff", {}, [&](const auto&) -> PipelineStageOutput {
        calls.fetch_add(1);
        throw std::runtime_error("wait before trying again");
    });
    task.retry = {3, 5000, 5000};
    task.classify_error = [&](const auto&) {
        if (calls.load() == 1) entered_classification.set_value();
        return Error::Retryable;
    };
    PipelineDagJob job;
    check(job.poll().state == "idle" && !job.busy() && !job.result(), "new job is not idle");
    const auto root = work / "backoff-job";
    PipelineDag dag{{std::move(task)}};
    check(job.request(dag, root.u8string()), "job rejected its first request");
    check(entered.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "job did not classify its transient error");
    dag.stages.clear();
    const auto active = job.poll();
    check(active.state == "running" && active.total_stages == 1 && active.completed_stages == 0 && job.busy() &&
        !job.result() && !job.request(dag, (work / "busy-rejected").u8string()), "busy job accepted a second request");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    const auto started = Clock::now();
    job.cancel();
    const auto finished = job.wait();
    const auto report = job.result();
    check(Clock::now() - started < std::chrono::seconds(2), "cancel waited for the full backoff");
    check(finished.state == "cancelled" && finished.completed_stages == 1 && !job.busy() && report &&
        report->cancelled_stages == 1 && calls.load() == 1 && report->saved == 0 &&
        !fs::exists(checkpoint(root, "backoff")) && !fs::exists(work / "busy-rejected"), "retry wait cancellation was lost");
    const auto& result = stage_result(*report, "backoff");
    check(result.state == "cancelled" && result.error_kind == Error::Cancelled && result.attempts.size() == 1 &&
        result.attempts[0].state == "failed_retryable" && result.attempts[0].scheduled_backoff_ms == 5000,
        "cancelled backoff lost the failed attempt or recorded an attempt that never started");
    check_audit(*report);

    const auto success_root = work / "second-job";
    check(job.request({{stage("success", {}, [](const auto&) { return PipelineStageOutput{}; })}}, success_root.u8string()) &&
        job.wait().state == "succeeded" && job.result() && job.result()->saved == 1 &&
        job.result()->cancelled_stages == 0, "a cancelled job did not accept and complete a subsequent run");

    std::promise<void> entered_executor;
    auto executing = entered_executor.get_future();
    std::atomic<bool> stopped{false};
    const auto destructor_root = work / "destructor-job";
    {
        PipelineDagJob cleanup;
        const auto cooperative = stage("active", {}, [&](const auto& context) -> PipelineStageOutput {
            entered_executor.set_value();
            while (!context.cancelled->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            stopped.store(true);
            throw WorkflowCancelled("executor cancelled");
        });
        check(cleanup.request({{cooperative}}, destructor_root.u8string()) &&
            executing.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "destructor test never started");
    }
    check(stopped.load() && audit_count(destructor_root) == 1 && !fs::exists(checkpoint(destructor_root, "active")),
        "job destructor did not cancel and join the running stage");
}

void replay_and_stale(const fs::path& work) {
    const auto source = work / "source.txt";
    write(source, "input-1");
    std::vector<std::string> calls;
    auto a = stage("a", {}, [&](const auto& context) {
        calls.push_back(context.stage_id);
        const auto& input = context.input("source");
        check(input.path == source.u8string() && input.bytes == 7, "external file did not resolve to the expected absolute identity");
        return file_output(context, read(fs::u8path(input.path)));
    });
    a.inputs = {PipelineInputSpec::from_file("source", (work / "." / "source.txt").u8string())};
    a.outputs = {{"file", Kind::File, true}};
    auto b = stage("b", {"a"}, [&](const auto& context) {
        calls.push_back(context.stage_id);
        const auto& input = context.input("received");
        check(input.sha256 == fingerprint_file(input.path)->sha256, "upstream wire SHA-256 differs from the file");
        return file_output(context, "summary " + read(fs::u8path(input.path)));
    });
    b.inputs = {PipelineInputSpec::from_stage("received", Kind::File, "a", "file")};
    b.outputs = a.outputs;
    const auto z = stage("z", {}, [&](const auto& context) {
        calls.push_back(context.stage_id);
        return PipelineStageOutput{};
    });
    PipelineDag dag{{z, a, b}};
    const std::vector<std::string> order{"a", "b", "z"};
    PipelineRunOptions options;
    options.engine_identity_override = "fixture-engine/1";
    auto strict = options;
    strict.replay = PipelineReplayPolicy::StrictReplay;
    const auto absent = work / "strict-missing";
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(dag, absent.u8string(), strict); },
        "strict replay requires an existing verified checkpoint");
    check(calls.empty() && !fs::exists(absent / "stages") && audit_count(absent) == 1,
        "strict replay created work without checkpoints or missed its audit");

    const auto root = work / "replay";
    const auto first = run_pipeline_dag(dag, root.u8string(), options);
    check(first.state == "succeeded" && first.saved == 3 && first.reused == 0 && calls == order &&
        first.engine_identity == options.engine_identity_override, "fresh file graph failed: " + first.error);
    const auto a_checkpoint = read(checkpoint(root, "a"));
    const auto b_checkpoint = read(checkpoint(root, "b"));
    const auto z_checkpoint = read(checkpoint(root, "z"));
    const auto original = Json::parse(a_checkpoint);
    check(original.at("schema") == "qpx.pipeline-stage-checkpoint/1" &&
        original.at("stage_id") == "a" && original.at("stage_key_sha256") == stage_result(first, "a").stage_key_sha256 &&
        original.at("output_seal_sha256") == stage_result(first, "a").output_seal_sha256 &&
        original.at("checkpoint_seal_sha256").get<std::string>().size() == 64, "missing staged identities");
    calls.clear();
    auto replay_only = dag;
    for (auto& stage : replay_only.stages) stage.execute = {};
    for (const auto* mode : {&options, &strict}) {
        const auto replay = run_pipeline_dag(replay_only, root.u8string(), *mode);
        check(replay.state == "succeeded" && replay.reused == 3 && replay.saved == 0 &&
            replay.execution_order == order && replay.graph_sha256 == first.graph_sha256 && calls.empty(),
            "verified replay did not reuse every stage without executors: " + replay.error);
        for (const auto& id : order) {
            const auto& result = stage_result(replay, id);
            check(result.attempts.empty() && result.reused && result.state == "reused" &&
                result.stage_key_sha256 == stage_result(first, id).stage_key_sha256 &&
                result.output_seal_sha256 == stage_result(first, id).output_seal_sha256, "replay changed a verified stage identity");
        }
        check_audit(replay);
    }
    check(read(checkpoint(root, "a")) == a_checkpoint && read(checkpoint(root, "b")) == b_checkpoint &&
        read(checkpoint(root, "z")) == z_checkpoint, "exact replay changed checkpoint bytes");

    write(source, "input-2");
    auto refuse = options;
    refuse.refuse_stale_checkpoint = true;
    auto audits = audit_count(root);
    for (const auto* mode : {&strict, &refuse}) {
        (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(dag, root.u8string(), *mode); },
            "stale pipeline checkpoint for stage a");
        check(audit_count(root) == ++audits && calls.empty() && read(checkpoint(root, "a")) == a_checkpoint &&
            read(checkpoint(root, "b")) == b_checkpoint, "input refusal executed a stage or overwrote its checkpoint");
    }
    const auto updated = run_pipeline_dag(dag, root.u8string(), options);
    check(updated.state == "succeeded" && updated.saved == 2 && updated.reused == 1 &&
        calls == std::vector<std::string>{"a", "b"} && stage_result(updated, "z").state == "reused" &&
        read(checkpoint(root, "z")) == z_checkpoint &&
        stage_result(updated, "a").stage_key_sha256 != stage_result(first, "a").stage_key_sha256 &&
        stage_result(updated, "b").stage_key_sha256 != stage_result(first, "b").stage_key_sha256 &&
        read(fs::u8path(stage_result(updated, "b").outputs.at(0).path)) == "summary input-2",
        "Resume did not recompute exactly the affected input branch and its downstream");
    calls.clear();
    const auto updated_a = read(checkpoint(root, "a"));
    strict.engine_identity_override = refuse.engine_identity_override = "fixture-engine/2";
    for (const auto* mode : {&strict, &refuse}) {
        (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(dag, root.u8string(), *mode); },
            "engine identity differ");
        check(calls.empty() && read(checkpoint(root, "a")) == updated_a, "changed engine reused or overwrote a stale checkpoint");
    }
    options.engine_identity_override = strict.engine_identity_override;
    const auto new_engine = run_pipeline_dag(dag, root.u8string(), options);
    check(new_engine.state == "succeeded" && new_engine.saved == 3 && new_engine.reused == 0 && calls == order &&
        new_engine.engine_identity == "fixture-engine/2", "Resume reused an old engine identity");

    calls.clear();
    auto changed_parameters = dag;
    changed_parameters.stages[1].parameters_json = R"({"algorithm":2})";
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(changed_parameters, root.u8string(), strict); },
        "inputs, parameters");
    check(calls.empty(), "StrictReplay ran an executor for changed parameters");
    const auto changed = run_pipeline_dag(changed_parameters, root.u8string(), options);
    check(changed.state == "succeeded" && changed.saved == 2 && changed.reused == 1 &&
        calls == std::vector<std::string>{"a", "b"} && changed.graph_sha256 != new_engine.graph_sha256,
        "changed parameters did not invalidate the graph identity and their branch");
}

void pinned_and_in_flight_inputs(const fs::path& work) {
    const auto input = work / "pinned.txt";
    write(input, "first");
    const auto pin = fingerprint_file(input.u8string())->sha256;
    std::size_t calls = 0;
    std::size_t classifications = 0;
    bool mutate = false;
    auto copy = stage("copy", {}, [&](const auto& context) {
        ++calls;
        const auto content = read(fs::u8path(context.input("data").path));
        if (mutate) write(input, "other");
        return file_output(context, content);
    });
    copy.inputs = {PipelineInputSpec::from_file("data", input.u8string(), pin)};
    copy.outputs = {{"file", Kind::File, true}};
    copy.retry.max_attempts = 4;
    copy.classify_error = [&](const auto&) { ++classifications; return Error::Retryable; };
    const PipelineDag dag{{copy}};
    const auto root = work / "pinned";
    const auto first = run_pipeline_dag(dag, root.u8string());
    check(first.state == "succeeded" && first.saved == 1 && calls == 1, "pinned source initial run failed: " + first.error);
    const auto old_bytes = read(checkpoint(root, "copy"));
    const auto original_artifact = fs::u8path(first.stages.at(0).outputs.at(0).path);
    write(input, "other");
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(dag, root.u8string()); }, "differs from its pin");
    check(calls == 1 && classifications == 0 && read(checkpoint(root, "copy")) == old_bytes,
        "same-size pinned mutation was reused, retried or overwrote the checkpoint");

    write(input, "first");
    mutate = true;
    auto recompute = PipelineRunOptions{};
    recompute.replay = PipelineReplayPolicy::Recompute;
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(dag, root.u8string(), recompute); },
        "pipeline input changed or cannot be verified: data");
    check(calls == 2 && classifications == 0 && read(checkpoint(root, "copy")) == old_bytes &&
        read(original_artifact) == "first", "input mutation during execution damaged the previous checkpoint or artifact");
    for (const auto& entry : fs::directory_iterator(checkpoint(root, "copy").parent_path())) {
        check(entry.path().filename().u8string().find(".qpx-tmp-") == std::string::npos,
            "failed publication leaked a checkpoint temporary file");
    }

    write(input, "first");
    const auto fresh = work / "in-flight-first-attempt";
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag(dag, fresh.u8string()); }, "pipeline input changed");
    check(calls == 3 && classifications == 0 && !fs::exists(checkpoint(fresh, "copy")) && audit_count(fresh) == 1,
        "first-time input mutation was published, retried or left no audit");

    auto hard_error = stage("input-changed", {}, [](const auto&) -> PipelineStageOutput {
        throw WorkflowInputChanged("native input changed");
    });
    hard_error.retry.max_attempts = 4;
    hard_error.classify_error = copy.classify_error;
    PipelineDagJob job;
    const auto async = work / "input-changed-job";
    check(job.request({{hard_error}}, async.u8string()) && job.wait().state == "failed" && job.result(),
        "async identity refusal lost its terminal report");
    const auto& record = job.result()->stages.at(0);
    check(record.error_kind == Error::Fatal && record.error == "native input changed" && classifications == 0 &&
        record.attempts.size() == 1 && record.attempts[0].state == "failed_fatal", "custom classifier overrode an input identity failure");
    check_audit(*job.result());
}

void corruption_and_locking(const fs::path& work) {
    std::size_t calls = 0;
    auto produce = stage("produce", {}, [&](const auto& context) {
        ++calls;
        return file_output(context, "original output");
    });
    produce.outputs = {{"file", Kind::File, true}};
    const PipelineDag dag{{produce}};
    const auto root = work / "corruption";
    const auto first = run_pipeline_dag(dag, root.u8string());
    check(first.state == "succeeded" && first.saved == 1 && calls == 1, "artifact fixture failed: " + first.error);
    const auto journal = checkpoint(root, "produce");
    const auto bytes = read(journal);
    const auto product = fs::u8path(first.stages.at(0).outputs.at(0).path);
    PipelineRunOptions recompute;
    recompute.replay = PipelineReplayPolicy::Recompute;
    recompute.refuse_stale_checkpoint = true;
    auto corrupted = Json::parse(bytes);
    corrupted["summary"] = "tampered";
    for (const auto& content : {corrupted.dump(), bytes.substr(0, bytes.size() / 2)}) {
        write(journal, content);
        (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, root.u8string()); }, "corrupt pipeline checkpoint");
        (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, root.u8string(), recompute); }, "corrupt pipeline checkpoint");
        check(calls == 1 && read(journal) == content && read(product) == "original output", "corrupt checkpoint was overwritten");
    }
    write(journal, bytes);
    write(product, "tampered output");
    (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, root.u8string()); },
        "checkpoint output artifact missing or corrupted");
    check(calls == 1 && read(journal) == bytes && read(product) == "tampered output", "tampered output was silently replaced");
    check(fs::remove(product), "cannot delete replay fixture");
    PipelineRunOptions strict;
    strict.replay = PipelineReplayPolicy::StrictReplay;
    (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, root.u8string(), strict); },
        "checkpoint output artifact missing or corrupted");
    check(calls == 1 && read(journal) == bytes && !fs::exists(product), "missing output was silently recreated");
    const auto replaced = run_pipeline_dag(dag, root.u8string(), recompute);
    check(replaced.state == "succeeded" && replaced.saved == 1 && replaced.reused == 0 && calls == 2 &&
        replaced.stages.at(0).outputs.at(0).path != product.u8string() && !fs::exists(product),
        "explicit Recompute did not publish an isolated replacement");
    check(run_pipeline_dag(dag, root.u8string(), strict).reused == 1 && calls == 2,
        "replacement was not independently replayable");

    const auto new_bytes = read(journal);
    auto aliases_checkpoint = produce;
    aliases_checkpoint.execute = [&](const auto&) {
        return PipelineStageOutput{{{"file", Kind::File, journal.u8string(), {}, {}, {}, 0}}, {}, std::nullopt};
    };
    const auto alias_refused = run_pipeline_dag({{aliases_checkpoint}}, root.u8string(), recompute);
    check(alias_refused.state == "failed" && alias_refused.error.find("alias the checkpoint") != std::string::npos &&
        read(journal) == new_bytes, "stage published its obsolete checkpoint as an artifact");
    auto modifies_checkpoint = produce;
    modifies_checkpoint.execute = [&](const auto& context) {
        write(journal, "damaged during execution");
        return file_output(context, "replacement");
    };
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag({{modifies_checkpoint}}, root.u8string(), recompute); },
        "checkpoint destination changed during execution");
    check(read(journal) == "damaged during execution", "stage overwrote a checkpoint changed by the executor");
    write(journal, new_bytes);

    const auto locked = work / "lock";
    const auto holder = stage("holder", {}, [&](const auto&) {
        const auto message = throws_with<std::runtime_error>([&] { (void)run_pipeline_dag(dag, locked.u8string()); },
            "pipeline output directory is locked or unavailable");
        check(message == "pipeline output directory is locked or unavailable", "unexpected lock diagnostics");
        return PipelineStageOutput{};
    });
    const auto outer = run_pipeline_dag({{holder}}, locked.u8string());
    check(outer.state == "succeeded" && audit_count(locked) == 1 && calls == 2 &&
        !fs::exists(checkpoint(locked, "produce")), "second run acquired the locked output directory: " + outer.error);
    check(run_pipeline_dag(dag, locked.u8string()).saved == 1 && calls == 3, "run failed to release the exclusive lock");

    const auto blocked = work / "not-directory";
    write(blocked, "keep");
    (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, blocked.u8string()); }, "plain directory");
    check(read(blocked) == "keep" && calls == 3, "invalid output directory was modified");
#ifndef _WIN32
    const auto alias = work / "linked-output";
    fs::create_directory_symlink(locked, alias);
    (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, (alias / "").u8string()); }, "plain directory");
    check(audit_count(locked) == 2 && calls == 3, "symlink output root was followed");
    const auto linked_artifact = fs::u8path(replaced.stages.at(0).outputs.at(0).path);
    const auto copy = work / "same-bytes.txt";
    write(copy, read(linked_artifact));
    check(fs::remove(linked_artifact), "cannot replace artifact with symlink fixture");
    fs::create_symlink(copy, linked_artifact);
    (void)throws_with<PipelineFatalError>([&] { (void)run_pipeline_dag(dag, root.u8string()); },
        "checkpoint output artifact missing or corrupted");
    check(fs::is_symlink(linked_artifact) && calls == 3, "symlink artifact was reused or overwritten");
#endif
}

void byte_limits(const fs::path& work) {
    PipelineRunOptions invalid;
    invalid.max_artifact_bytes = std::numeric_limits<std::uint64_t>::max();
    (void)throws_with<std::invalid_argument>([&] { invalid.validate(); }, "byte limits");
    invalid = {};
    invalid.max_checkpoint_bytes = 0;
    (void)throws_with<std::invalid_argument>([&] { invalid.validate(); }, "byte limits");
    invalid = {};
    invalid.engine_identity_override = "\xff";
    (void)throws_with<std::invalid_argument>([&] { invalid.validate(); }, "UTF-8");

    auto a = stage("size", {}, [](const auto& context) { return file_output(context, "12345678"); });
    a.outputs = {{"file", Kind::File, true}};
    const PipelineDag dag{{a}};
    PipelineRunOptions limit;
    limit.max_artifact_bytes = 7;
    const auto file_root = work / "file-limit";
    const auto file = run_pipeline_dag(dag, file_root.u8string(), limit);
    check(file.state == "failed" && file.error.find("file fingerprint exceeds byte limit") != std::string::npos &&
        !fs::exists(checkpoint(file_root, "size")), "oversized artifact was checkpointed");
    limit = {};
    limit.max_checkpoint_bytes = 64;
    const auto checkpoint_root = work / "checkpoint-limit";
    const auto bounded = run_pipeline_dag(dag, checkpoint_root.u8string(), limit);
    check(bounded.state == "failed" && bounded.error.find("export exceeds byte limit") != std::string::npos &&
        !fs::exists(checkpoint(checkpoint_root, "size")), "oversized checkpoint was committed");
    limit = {};
    limit.max_report_bytes = 64;
    const auto report_root = work / "report-limit";
    const auto report = run_pipeline_dag(dag, report_root.u8string(), limit);
    check(report.state == "failed" && report.saved == 1 && report.report_path.empty() && audit_count(report_root) == 0 &&
        report.error.find("cannot publish pipeline report") != std::string::npos && fs::exists(checkpoint(report_root, "size")),
        "audit limit left a partial report or lost the published stage checkpoint");
}

void batch_integration(const fs::path& work) {
    if (!has_project()) return;
    Project project;
    const auto document = std::make_shared<Document>(Image(32, 24, std::vector<std::uint8_t>(32 * 24 * 3, 16)));
    const auto object = document->add_rectangle({1, 2, 20, 16});
    const auto image = project.add_document(document, "synthetic batch image");
    const StainTransform stains({{1, 0, 0}, {0, 1, 0}});
    const ProjectBatchRequest request(project, stains, {{image, {object}}});
    auto batch = PipelineStage::from_project_batch("batch", {}, request);
    const auto parameters = Json::parse(batch.parameters_json);
    check(parameters.at("parameters_sha256") == request.parameters_sha256() &&
        parameters.at("image_count") == 1 && parameters.at("object_count") == 1, "batch stage did not bind native parameters");
    std::size_t batch_calls = 0;
    const auto native_execute = std::move(batch.execute);
    batch.execute = [&](const auto& context) {
        ++batch_calls;
        return native_execute(context);
    };
    std::size_t downstream_calls = 0;
    auto summarize = stage("summary", {"batch"}, [&](const auto& context) {
        ++downstream_calls;
        const auto& artifact = context.input("native_report");
        check(artifact.kind == Kind::ProjectBatchReport && artifact.media_type == "application/json" &&
            artifact.sha256 == fingerprint_file(artifact.path)->sha256, "downstream did not receive the verified batch report");
        const Json report = Json::parse(read(fs::u8path(artifact.path)));
        check(report.at("schema") == "qpx.project-batch/1" && report.at("state") == "succeeded" &&
            report.at("saved") == 1 && report.at("parameters_sha256") == request.parameters_sha256() &&
            report.at("images").at(0).at("image_id") == image && report.at("images").at(0).at("records") == 1,
            "native batch report contents differ");
        const auto saved = Project::open_without_journal_recovery(report.at("images").at(0).at("path").get<std::string>());
        check(saved->document(image)->analysis_records().size() == 1 && document->analysis_records().empty(),
            "delegated native batch did not isolate or persist its ROI measurement");
        return file_output(context, "verified batch report " + artifact.sha256, "summary");
    });
    summarize.inputs = {PipelineInputSpec::from_stage("native_report", Kind::ProjectBatchReport, "batch", "batch_report")};
    summarize.outputs = {{"summary", Kind::File, true}};
    const PipelineDag dag{{summarize, batch}};
    const auto root = work / "project-batch";
    const auto fresh = run_pipeline_dag(dag, root.u8string());
    check(fresh.state == "succeeded" && fresh.saved == 2 && batch_calls == 1 && downstream_calls == 1,
        "real ProjectBatch pipeline failed: " + fresh.error);
    const auto& native = stage_result(fresh, "batch");
    const auto& summary = stage_result(fresh, "summary").outputs.at(0);
    check(native.batch_report && native.batch_report->state == "succeeded" &&
        native.batch_report->saved == 1 && native.outputs.at(0).sha256.size() == 64 &&
        summary.sha256 == fingerprint_file(summary.path)->sha256 &&
        read(fs::u8path(summary.path)) == "verified batch report " + native.outputs.at(0).sha256,
        "pipeline failed to publish the typed batch report and its downstream summary");
    const auto audit = check_audit(fresh);
    check(audit.at("stages").at(0).at("batch_report").at("schema") == "qpx.project-batch/1", "missing native report in audit");
    const auto replay = run_pipeline_dag(dag, root.u8string());
    check(replay.state == "succeeded" && replay.reused == 2 && replay.saved == 0 && batch_calls == 1 && downstream_calls == 1 &&
        stage_result(replay, "batch").outputs.at(0).sha256 == native.outputs.at(0).sha256 &&
        stage_result(replay, "summary").outputs.at(0).sha256 == summary.sha256, "native batch replay reran an executor or changed identity");

    ProjectBatchOptions insufficient;
    insufficient.materialize_budget = 1;
    insufficient.failure = ProjectBatchFailure::Continue;
    const ProjectBatchRequest partial_request(project, stains, {{image, {object}}}, insufficient);
    auto partial = PipelineStage::from_project_batch("partial", {}, partial_request, {4});
    const auto refused = run_pipeline_dag({{partial}}, (work / "partial-batch").u8string());
    check(refused.state == "failed" && refused.error.find("project batch partial") != std::string::npos &&
        refused.error.find("materialization budget") != std::string::npos && refused.stages.at(0).attempts.size() == 1,
        "default batch stage accepted or retried a partial native report");
    partial = PipelineStage::from_project_batch("partial", {}, partial_request, {}, {}, true);
    const auto accepted = run_pipeline_dag({{partial}}, (work / "allow-partial-batch").u8string());
    check(accepted.state == "succeeded" && accepted.saved == 1 && accepted.stages.at(0).batch_report &&
        accepted.stages.at(0).batch_report->state == "partial", "explicit partial batch opt-in was ignored");

    const auto project_path = work / "recipe-input.qpxproj";
    const auto model_path = work / "recipe-model.qpc";
    const auto recipe_path = work / "recipe.json";
    project.save_new(project_path.u8string());
    PixelFeatureOptions features;
    features.sigmas = {0, 1};
    std::vector<std::pair<std::string, std::string>> feature_schema;
    for (const auto& feature : pixel_feature_schema(features, stains)) feature_schema.emplace_back(feature.name, feature.unit);
    const PixelClassifier model(ForestModel::from_bytes(qpx_test::object_forest_fixture(feature_schema)),
        features, stains, PixelResolution{});
    save_pixel_classifier(model, model_path.u8string());
    const Json recipe = {{"schema", "qpx.project-pixel-batch-recipe/1"},
        {"project", {{"path", project_path.filename().u8string()}, {"sha256", fingerprint_file(project_path.u8string())->sha256}}},
        {"model", {{"path", model_path.filename().u8string()}, {"sha256", fingerprint_file(model_path.u8string())->sha256}}},
        {"selection", {{{"image", image}, {"objects", {object}}}}}, {"failure", "stop"}, {"resume", true},
        {"pixels", {{"block_size", 16}, {"tile_size", 16}, {"work_bytes", 8 * 1024 * 1024}, {"min_vote_fraction", 0}}}};
    write(recipe_path, recipe.dump());
    const auto recipe_pin = fingerprint_file(recipe_path.u8string())->sha256;
    const auto recipe_stage = PipelineStage::from_pixel_batch_recipe("recipe", {}, recipe_path.u8string(), recipe_pin);
    const auto recipes = work / "pixel-recipe";
    const auto pixel = run_pipeline_dag({{recipe_stage}}, recipes.u8string());
    check(pixel.state == "succeeded" && pixel.saved == 1 && pixel.stages.at(0).inputs.at(0).sha256 == recipe_pin &&
        pixel.stages.at(0).batch_report && pixel.stages.at(0).batch_report->images.at(0).records == 1,
        "recipe stage did not use the native pixel batch runner: " + pixel.error);
    check(run_pipeline_dag({{recipe_stage}}, recipes.u8string()).reused == 1, "pinned recipe stage could not be replayed");
    write(recipe_path, recipe.dump(2));
    (void)throws_with<WorkflowInputChanged>([&] { (void)run_pipeline_dag({{recipe_stage}}, recipes.u8string()); },
        "differs from its pin");
}

} // namespace

int main() {
    const auto base = fs::absolute(fs::temp_directory_path()).lexically_normal();
    const auto work = base / ("qpx-pipeline-dag-test-" + std::to_string(std::random_device{}()));
    try {
        check(fs::create_directory(work), "test directory must be fresh");
        order_and_typed_ports(work);
        invalid_graphs(work);
        retries(work);
        failure_policies(work);
        error_classification(work);
        cancellation(work);
        async_and_backoff_cancellation(work);
        replay_and_stale(work);
        pinned_and_in_flight_inputs(work);
        corruption_and_locking(work);
        byte_limits(work);
        batch_integration(work);
        check(fs::equivalent(work.parent_path(), base) && fs::is_directory(fs::symlink_status(work)),
            "test directory changed before cleanup");
        fs::remove_all(qpx::detail::access_path(work, true));
        std::cout << "Pipeline DAG ordering, artifacts, retries, cancellation, replay and native batch stages passed\n";
    } catch (const std::exception& error) {
        std::cerr << work.u8string() << "\n" << error.what() << '\n';
        return 1;
    }
}
