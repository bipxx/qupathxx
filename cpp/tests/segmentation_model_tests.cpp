#include "qupathxx/label_workflow.hpp"
#include "qupathxx/object_properties.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/segmentation_model.hpp"
#include "qupathxx/workflow.hpp"
#include "sha256.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <thread>
#include <utility>

using namespace qpx;
namespace fs = std::filesystem;

namespace {
using Architecture = SegmentationModelArchitecture;
using DType = SegmentationTensorDType;
using Layout = SegmentationTensorLayout;
using Normalization = SegmentationNormalizationKind;
using Json = nlohmann::json;

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <class Exception, class Action>
void refuses(const Action& action, const char* message) {
    try {
        action();
    } catch (const Exception&) {
        return;
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string(message) + " (wrong exception: " + e.what() + ")");
    }
    throw std::runtime_error(std::string(message) + " (unexpected success)");
}

std::string bytes_sha(const std::string& text) {
    Sha256 sha;
    sha.update(text.data(), text.size());
    return sha.finish();
}

void write_file(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    check(bool(out), "Failed to write authored O02 fixture");
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "Missing O02 fixture or export");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::vector<std::int64_t> shape(Layout layout, std::int64_t w, std::int64_t h, std::int64_t c) {
    switch (layout) {
    case Layout::NCHW: return {1, c, h, w};
    case Layout::NHWC: return {1, h, w, c};
    case Layout::CHW: return {c, h, w};
    case Layout::HWC: return {h, w, c};
    case Layout::HW: return {h, w};
    }
    throw std::logic_error("Invalid test tensor layout");
}

SegmentationTensor float_tensor(std::string name, Layout layout, std::int64_t w, std::int64_t h,
                                std::size_t channels, const std::vector<float>& hwc) {
    auto values = hwc;
    const auto pixels = static_cast<std::size_t>(w * h);
    check(hwc.size() == pixels * channels, "Bad analytical tensor fixture");
    if (layout == Layout::CHW || layout == Layout::NCHW)
        for (std::size_t i = 0; i < pixels; ++i)
            for (std::size_t c = 0; c < channels; ++c)
                values[c * pixels + i] = hwc[i * channels + c];
    return SegmentationTensor::float32(std::move(name), layout,
        shape(layout, w, h, static_cast<std::int64_t>(channels)), std::move(values));
}

template <class T>
RawPixelBuffer raw_pixels(std::int64_t w, std::int64_t h, std::uint32_t c, SampleType type,
                          std::vector<T> values) {
    RawPixelBuffer pixels(w, h, c, type);
    std::get<std::vector<T>>(pixels.writable_storage()) = std::move(values);
    std::fill(pixels.writable_valid().begin(), pixels.writable_valid().end(), std::uint8_t{1});
    return pixels;
}

void manifests() {
    const auto star = make_synthetic_stardist_manifest();
    const auto cell = make_synthetic_cellpose_manifest();
    const auto instan = instanseg_single_channel_nuclei_manifest("models/instanseg.pt");
    for (const auto& m : {star, cell, instan, make_synthetic_instanseg_manifest()}) {
        const auto text = m.to_json();
        const auto reparsed = SegmentationModelManifest::from_json("\n" + text + "\n");
        check(reparsed.to_json() == text && reparsed.sha256() == m.sha256() &&
              m.sha256() == bytes_sha(text), "Canonical manifest round trip or SHA-256 changed");
    }
    check(instan.license_spdx == "Apache-2.0" && instan.model_id == "qpx.instanseg-fluorescence-nuclei/1" &&
          instan.weights_sha256 == "118066231fb7753ffb048bcd2164186397bcc5c8fc4ad7f826efe928b515794c" &&
          instan.pixel_size.expected_um == 0.5 && instan.input.min_height == 32 &&
          instan.input.max_width == 256, "Admitted InstanSeg profile differs");
    for (auto category : {SegmentationMaterialCategory::NonCommercial, SegmentationMaterialCategory::Proprietary,
                          SegmentationMaterialCategory::Unreviewed}) {
        auto changed = star;
        changed.material_category = category;
        refuses<std::invalid_argument>([&] { changed.validate(); }, "Restricted material was admitted");
    }
    for (const auto* license : {"CC-BY-NC-4.0", "CC-BY-NC-SA-3.0", "Research-Only", "Proprietary",
                                "UNKNOWN", "", "mit", "MIT OR CC-BY-NC-4.0"}) {
        auto changed = star;
        changed.license_spdx = license;
        check(!is_admitted_open_license_spdx(license), "Unexpected admitted SPDX ID");
        refuses<std::invalid_argument>([&] { changed.validate(); }, "Restricted or unknown license was admitted");
    }
    for (const auto* license : {"MIT", "Apache-2.0", "BSD-3-Clause", "CC-BY-4.0", "AGPL-3.0-only", "Zlib"})
        check(is_admitted_open_license_spdx(license), "Allowlisted SPDX ID was refused");
    for (const auto& sha : {std::string(63, 'a'), std::string(64, 'A'), std::string(64, 'g')}) {
        auto changed = star;
        changed.weights_sha256 = sha;
        refuses<std::invalid_argument>([&] { changed.validate(); }, "Inexact weights SHA-256 was admitted");
    }

    const auto text = star.to_json();
    auto changed = Json::parse(text);
    changed.erase("provider_id");
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json(changed.dump()); },
                                   "Manifest with missing key was admitted");
    changed = Json::parse(text);
    changed["input"]["unknown"] = true;
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json(changed.dump()); },
                                   "Manifest with unknown nested key was admitted");
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json("{\"version\":\"1\"," + text.substr(1)); },
                                   "Manifest with duplicate key was admitted");
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json(text + " true"); },
                                   "Manifest with trailing input was admitted");
    const auto schema = Json::parse(text);
    auto nonfinite = text;
    const auto epsilon = schema.at("normalization").at("epsilon").dump();
    const auto at = nonfinite.find("\"epsilon\":" + epsilon);
    check(at != std::string::npos, "Canonical normalization epsilon absent");
    nonfinite.replace(at + std::string("\"epsilon\":").size(), epsilon.size(), "1e999");
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json(nonfinite); },
                                   "Manifest with nonfinite number was admitted");
    changed = schema;
    changed["architecture"] = "guess";
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json(changed.dump()); },
                                   "Manifest with unknown architecture was admitted");
    changed = schema;
    changed["input"]["min_height"] = 1.0;
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::from_json(changed.dump()); },
                                   "Floating token was admitted as an integer shape field");

    auto bad = star;
    bad.channels.min_channels = 2;
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Inverted channel bounds were admitted");
    bad = star;
    bad.input.channels = 2;
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Input outside channel bounds was admitted");
    bad = star;
    bad.outputs[1].channels = 2;
    refuses<std::invalid_argument>([&] { bad.validate(); }, "StarDist accepted fewer than three rays");
    bad = star;
    bad.input.max_height = 8;
    bad.input.divisible_by = 4;
    bad.outputs[0].divisible_by = 3;
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Tensor head divisibility permitted no common crop");
    bad = cell;
    bad.outputs.erase(bad.outputs.begin());
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Cellpose accepted missing flows");
    bad = cell;
    bad.outputs.front().channels = 1;
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Cellpose accepted one flow channel");
    bad = cell;
    bad.outputs.push_back(bad.outputs.front());
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Duplicate output specification was admitted");
    bad = instan;
    bad.weights_max_bytes = 4ull * 1024 * 1024 * 1024 + 1;
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Oversized file-backed weights limit was admitted");
    bad = star;
    bad.weights_path = "unexpected-artifact";
    refuses<std::invalid_argument>([&] { bad.validate(); }, "Synthetic weights accepted an artifact path");
    bad = instan;
    bad.weights_path.clear();
    refuses<std::invalid_argument>([&] { bad.validate(); }, "File-backed weights accepted an empty path");

    auto calibration = instan.pixel_size;
    calibration.relative_tolerance = 1e-4;
    calibration.min_um = 0.4;
    calibration.max_um = 0.6;
    calibration.validate_calibration(0.5, 0.50001);
    refuses<std::invalid_argument>([&] { calibration.validate_calibration(std::nullopt, std::nullopt); },
                                   "Missing required XY calibration was admitted");
    refuses<std::invalid_argument>([&] { calibration.validate_calibration(0.5, std::nullopt); },
                                   "Unpaired XY calibration was admitted");
    refuses<std::invalid_argument>([&] { calibration.validate_calibration(0.5, 0.51); },
                                   "Anisotropic calibration was admitted");
    refuses<std::invalid_argument>([&] { calibration.validate_calibration(0.5001, 0.5001); },
                                   "Calibration outside expected tolerance was admitted");
    calibration.expected_um.reset();
    refuses<std::invalid_argument>([&] { calibration.validate_calibration(0.3, 0.3); },
                                   "Calibration below range was admitted");
    refuses<std::invalid_argument>([&] { calibration.validate_calibration(0.7, 0.7); },
                                   "Calibration above range was admitted");
    SegmentationPixelSizeSpec{}.validate_calibration(std::nullopt, std::nullopt);
}

void tensors_and_normalization() {
    auto m = make_synthetic_instanseg_manifest();
    m.channels = {1, 2, {}, true};
    m.input.channels = 0;
    m.normalization.kind = Normalization::None;
    const auto raw = raw_pixels<std::uint16_t>(3, 2, 2, SampleType::UInt16,
        {1, 10, 3, 30, 1, 10, 3, 30, 1, 10, 3, 30});
    const std::vector<float> planar{1, 3, 1, 3, 1, 3, 10, 30, 10, 30, 10, 30};
    const std::vector<float> interleaved{1, 10, 3, 30, 1, 10, 3, 30, 1, 10, 3, 30};
    for (auto layout : {Layout::NCHW, Layout::NHWC, Layout::CHW, Layout::HWC}) {
        m.input.layout = layout;
        const auto t = prepare_segmentation_input_tensor(raw, m);
        const auto& expected = layout == Layout::CHW || layout == Layout::NCHW ? planar : interleaved;
        check(t.shape == shape(layout, 3, 2, 2) && t.as_float32() == expected &&
              t.channel_count() == 2 && t.element_count() == 12 && t.matches_spec(m.input, 2, 3, 2),
              "Float32 preparation changed shape, channel order or values");
        t.validate();
        check(t.payload_bytes() >= expected.size() * sizeof(float) &&
              t.sha256() == prepare_segmentation_input_tensor(raw, m).sha256(), "Tensor identity changed");
    }
    const auto plain = prepare_segmentation_input_tensor(raw, m);
    auto invalid = plain;
    invalid.dtype = DType::Float64;
    check(!invalid.matches_spec(m.input, 2, 3, 2), "Wrong dtype matched Float32 spec");
    refuses<std::invalid_argument>([&] { invalid.validate(); }, "Wrong dtype matched storage");
    invalid = plain;
    invalid.layout = Layout::CHW;
    check(!invalid.matches_spec(m.input, 2, 3, 2), "Wrong layout matched tensor spec");
    invalid = plain;
    invalid.shape = {3, 2, 2};
    check(!invalid.matches_spec(m.input, 2, 3, 2), "Transposed shape matched tensor spec");
    invalid = plain;
    invalid.shape = {2, 3, 2, 1};
    refuses<std::invalid_argument>([&] { invalid.validate(); }, "Wrong rank matched tensor layout");
    invalid = plain;
    std::get<std::vector<float>>(invalid.storage).back() = std::numeric_limits<float>::infinity();
    refuses<std::invalid_argument>([&] { invalid.validate(); }, "Nonfinite tensor was admitted");

    m.normalization.kind = Normalization::MinMax;
    check(prepare_segmentation_input_tensor(raw, m).as_float32() ==
          std::vector<float>({0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1}), "Per-channel min/max differs");
    m.normalization.per_channel = false;
    check(prepare_segmentation_input_tensor(raw, m).as_float32() ==
          std::vector<float>({0, 9.0f / 29, 2.0f / 29, 1, 0, 9.0f / 29, 2.0f / 29, 1, 0, 9.0f / 29, 2.0f / 29, 1}),
          "Global min/max differs");
    m.normalization.kind = Normalization::ZScore;
    m.normalization.per_channel = true;
    check(prepare_segmentation_input_tensor(raw, m).as_float32() ==
          std::vector<float>({-1, -1, 1, 1, -1, -1, 1, 1, -1, -1, 1, 1}), "Z-score differs");
    m.normalization.kind = Normalization::ScaleOffset;
    m.normalization.scale = 2;
    m.normalization.offset = -1;
    check(prepare_segmentation_input_tensor(raw, m).as_float32() ==
          std::vector<float>({1, 19, 5, 59, 1, 19, 5, 59, 1, 19, 5, 59}), "Scale/offset differs");

    m.input.layout = Layout::HW;
    m.input.channels = 1;
    const auto mono = raw_pixels<std::uint16_t>(4, 1, 1, SampleType::UInt16, {0, 4, 8, 12});
    m.normalization = {Normalization::PercentileClip, 25, 75, 2, false};
    auto t = prepare_segmentation_input_tensor(mono, m);
    check(t.shape == std::vector<std::int64_t>({1, 4}) &&
          t.as_float32() == std::vector<float>({-0.375f, 0.125f, 0.625f, 1.125f}), "Percentile interpolation differs");
    m.normalization.clip = true;
    check(prepare_segmentation_input_tensor(mono, m).as_float32() ==
          std::vector<float>({0, 0.125f, 0.625f, 1}), "Percentile clipping differs");
    auto legacy_percentiles = m;
    legacy_percentiles.normalization = {Normalization::PercentileClip};
    std::vector<float> tail(1001);
    tail.back() = 1e20f;
    const auto tail_scaled = prepare_segmentation_input_tensor(
        raw_pixels<float>(1001, 1, 1, SampleType::Float32, tail), legacy_percentiles);
    check(tail_scaled.as_float32().back() ==
          static_cast<float>(static_cast<double>(tail.back()) / legacy_percentiles.normalization.epsilon),
          "The default 99.9th percentile did not preserve the admitted InstanSeg rank");
    refuses<std::invalid_argument>([&] { prepare_segmentation_input_tensor(raw, m); },
                                   "Wrong channel count was admitted");
    m.input.divisible_by = 2;
    refuses<std::invalid_argument>([&] { prepare_segmentation_input_tensor(mono, m); },
                                   "Crop with wrong divisibility was admitted");
    m.input.divisible_by = 1;
    auto bad = mono;
    bad.writable_valid()[1] = 0;
    refuses<std::invalid_argument>([&] { prepare_segmentation_input_tensor(bad, m); }, "Invalid pixel was admitted");
    bad.writable_valid()[1] = 2;
    refuses<std::invalid_argument>([&] { prepare_segmentation_input_tensor(bad, m); }, "Invalid validity flag was admitted");
    for (const auto value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        const auto nonfinite = raw_pixels<float>(2, 1, 1, SampleType::Float32, {0, value});
        refuses<std::invalid_argument>([&] { prepare_segmentation_input_tensor(nonfinite, m); },
                                       "Required-finite crop accepted NaN or infinity");
        m.channels.requires_finite = false;
        const auto permitted = prepare_segmentation_input_tensor(nonfinite, m);
        check(permitted.as_float32()[0] == 0 && !std::isfinite(permitted.as_float32()[1]),
              "Optional nonfinite sample changed finite statistics or became finite");
        permitted.validate(false);
        m.channels.requires_finite = true;
    }
    const auto wide = raw_pixels<double>(1, 1, 1, SampleType::Float64, {std::numeric_limits<double>::max()});
    refuses<std::invalid_argument>([&] { prepare_segmentation_input_tensor(wide, m); },
                                   "Out-of-range Float32 conversion was admitted");
    refuses<WorkflowCaptureLimit>([&] { prepare_segmentation_input_tensor(mono, m, 1); },
                                  "Input allocation ignored its work limit");
    std::atomic<bool> cancelled{true};
    refuses<WorkflowCancelled>([&] { prepare_segmentation_input_tensor(mono, m, 8192, &cancelled); },
                               "Input preparation ignored cancellation");
}

void instanseg_codes() {
    const auto u32 = SegmentationTensor::uint32("labels", Layout::HW, {2, 3}, {0, UINT32_MAX, 7, 11, 7, 0});
    const auto result = postprocess_instanseg_labels(u32, 3, 2);
    check(result.source_labels == std::vector<std::uint32_t>({7, 11, UINT32_MAX}) &&
          result.raster.labels() == std::vector<std::uint32_t>({0, 3, 1, 2, 1, 0}), "Sparse UInt32 codes changed");
    const auto i32 = SegmentationTensor::int32("labels", Layout::CHW, {1, 1, 3}, {INT32_MAX, 0, 42});
    check(postprocess_instanseg_labels(i32, 3, 1).source_labels ==
          std::vector<std::uint32_t>({42, static_cast<std::uint32_t>(INT32_MAX)}), "Int32 codes changed");
    const auto f32 = SegmentationTensor::float32("labels", Layout::NHWC, {1, 1, 2, 1}, {16777216.0f, 1});
    check(postprocess_instanseg_labels(f32, 2, 1).source_labels == std::vector<std::uint32_t>({1, 16777216}),
          "Highest exact Float32 code changed");
    for (auto value : {-1.0f, 0.5f, 16777218.0f, std::numeric_limits<float>::quiet_NaN()}) {
        const auto bad = SegmentationTensor::float32("labels", Layout::HW, {1, 1}, {value});
        refuses<std::runtime_error>([&] { postprocess_instanseg_labels(bad, 1, 1); }, "Invalid Float32 code admitted");
    }
    const auto negative = SegmentationTensor::int32("labels", Layout::HW, {1, 1}, {-1});
    refuses<std::runtime_error>([&] { postprocess_instanseg_labels(negative, 1, 1); }, "Negative Int32 code admitted");
    refuses<WorkflowCaptureLimit>([&] { postprocess_instanseg_labels(u32, 3, 2, 2); }, "InstanSeg region cap ignored");
}

void stardist() {
    constexpr std::int64_t w = 32, h = 20;
    constexpr std::size_t rays = 32;
    const auto n = static_cast<std::size_t>(w * h);
    const auto index = [w](std::int64_t x, std::int64_t y) { return static_cast<std::size_t>(y * w + x); };
    std::vector<float> probs(n), distances(n * rays);
    const auto peak = [&](std::int64_t x, std::int64_t y, float p) {
        const auto i = index(x, y);
        probs[i] = p;
        std::fill_n(distances.data() + i * rays, rays, 3.75f);
    };
    peak(7, 6, 0.9f);
    peak(8, 6, 0.8f);
    peak(23, 13, 0.99f);
    const auto disk = [](std::int64_t x, std::int64_t y, std::int64_t cx, std::int64_t cy) {
        return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= 14;
    };
    std::vector<std::uint32_t> expected(n), with_duplicate(n), high_only(n);
    for (std::int64_t y = 0; y < h; ++y) {
        for (std::int64_t x = 0; x < w; ++x) {
            const auto i = index(x, y);
            if (disk(x, y, 7, 6))
                expected[i] = with_duplicate[i] = 1;
            else if (disk(x, y, 8, 6))
                with_duplicate[i] = 2;
            if (disk(x, y, 23, 13)) {
                expected[i] = 2;
                with_duplicate[i] = 3;
                high_only[i] = 1;
            }
        }
    }
    const auto prob = float_tensor("prob", Layout::HW, w, h, 1, probs);
    std::string deterministic;
    for (auto layout : {Layout::NCHW, Layout::CHW, Layout::NHWC, Layout::HWC}) {
        const auto dist = float_tensor("dist", layout, w, h, rays, distances);
        const auto run = postprocess_stardist_2d(prob, dist, w, h);
        check(run.raster.labels() == expected && run.source_labels == std::vector<std::uint32_t>({1, 2}) &&
              run.candidates_considered == 3 && run.candidates_suppressed == 1 && !run.rejected_small,
              "StarDist exact raster, NMS, label order or counts differ");
        if (deterministic.empty())
            deterministic = run.sha256;
        check(run.sha256 == deterministic && run.raster.sha256() == LabelRaster(w, h, expected).sha256(),
              "StarDist post-processing digest depends on tensor layout");
    }
    const auto dist = float_tensor("dist", Layout::HWC, w, h, rays, distances);
    StarDistPostProcessOptions options;
    options.nms_iou_threshold = 1;
    const auto all = postprocess_stardist_2d(prob, dist, w, h, options);
    check(all.raster.labels() == with_duplicate && !all.candidates_suppressed, "StarDist painted overlaps out of order");
    auto tied_probs = probs;
    tied_probs[index(8, 6)] = tied_probs[index(7, 6)];
    const auto tied = float_tensor("prob", Layout::CHW, w, h, 1, tied_probs);
    check(postprocess_stardist_2d(tied, dist, w, h, options).raster.labels() == with_duplicate,
          "Equal StarDist probabilities broke row-major ties");
    std::uint64_t overlap = 0, combined = 0;
    for (std::int64_t y = 0; y < h; ++y)
        for (std::int64_t x = 0; x < w; ++x) {
            const auto a = disk(x, y, 7, 6), b = disk(x, y, 8, 6);
            if (a && b) ++overlap;
            if (a || b) ++combined;
        }
    options.nms_iou_threshold = static_cast<double>(overlap) / static_cast<double>(combined);
    check(postprocess_stardist_2d(prob, dist, w, h, options).raster.labels() == with_duplicate,
          "StarDist suppressed a polygon at exactly the IoU threshold");
    options.nms_iou_threshold = std::nextafter(options.nms_iou_threshold, 0.0);
    check(postprocess_stardist_2d(prob, dist, w, h, options).raster.labels() == expected,
          "StarDist retained a polygon whose raster IoU exceeds the threshold");
    options.nms_iou_threshold = 1;
    options.min_area_pixels = 20;
    const auto area = postprocess_stardist_2d(prob, dist, w, h, options);
    check(area.raster.labels() == expected && area.rejected_small == 1,
          "StarDist area check used unpainted overlap pixels");
    options.prob_threshold = static_cast<double>(probs[index(23, 13)]);
    check(postprocess_stardist_2d(prob, dist, w, h, options).raster.labels() == high_only,
          "StarDist probability threshold did not select the stronger head");
    options = {};
    options.max_candidates = 2;
    refuses<WorkflowCaptureLimit>([&] { postprocess_stardist_2d(prob, dist, w, h, options); }, "StarDist candidate cap ignored");
    options = {};
    options.max_regions = 1;
    refuses<WorkflowCaptureLimit>([&] { postprocess_stardist_2d(prob, dist, w, h, options); }, "StarDist region cap ignored");
    refuses<WorkflowCaptureLimit>([&] { postprocess_stardist_2d(prob, dist, w, h, {}, 512); }, "StarDist work cap ignored");
    std::atomic<bool> cancelled{true};
    refuses<WorkflowCancelled>([&] { postprocess_stardist_2d(prob, dist, w, h, {}, 8192, &cancelled); },
                               "StarDist cancellation ignored");
    auto bad = prob;
    std::get<std::vector<float>>(bad.storage)[0] = 1.1f;
    refuses<std::invalid_argument>([&] { postprocess_stardist_2d(bad, dist, w, h); }, "Invalid StarDist probability admitted");
    bad = dist;
    std::get<std::vector<float>>(bad.storage)[0] = -0.01f;
    refuses<std::invalid_argument>([&] { postprocess_stardist_2d(prob, bad, w, h); }, "Negative StarDist ray admitted");

    constexpr std::int64_t ax = 2, ay = 8;
    std::vector<float> anisotropic(n * 4), single(n);
    single[index(ax, ay)] = 1;
    const auto start = index(ax, ay) * 4;
    anisotropic[start] = anisotropic[start + 2] = 2.875f;
    anisotropic[start + 1] = anisotropic[start + 3] = 1.375f;
    options = {};
    options.ray_scale = 2;
    const auto diamond = postprocess_stardist_2d(float_tensor("prob", Layout::NHWC, w, h, 1, single),
        float_tensor("dist", Layout::CHW, w, h, 4, anisotropic), w, h, options);
    for (std::int64_t y = 0; y < h; ++y)
        for (std::int64_t x = 0; x < w; ++x)
            check(diamond.raster.labels()[index(x, y)] ==
                  (std::abs(x - ax) * 11 + std::abs(y - ay) * 23 <= 253 / 4 ? 1u : 0u),
                  "Anisotropic StarDist polygon or crop clipping differs");
}

void cellpose() {
    constexpr std::int64_t w = 24, h = 18;
    const auto n = static_cast<std::size_t>(w * h);
    std::vector<float> flow(n * 2), probabilities(n, -4.0f);
    std::vector<std::uint32_t> expected(n);
    const auto object = [&](std::int64_t left, std::int64_t right, std::int64_t top, std::int64_t bottom,
                            double cx, double cy, std::uint32_t label) {
        for (auto y = top; y < bottom; ++y)
            for (auto x = left; x < right; ++x) {
                const auto i = static_cast<std::size_t>(y * w + x);
                const auto dx = cx - static_cast<double>(x), dy = cy - static_cast<double>(y);
                const auto norm = std::max(1.0, std::hypot(dx, dy));
                flow[2 * i] = static_cast<float>(dy / norm);
                flow[2 * i + 1] = static_cast<float>(dx / norm);
                probabilities[i] = 4.0f;
                expected[i] = label;
            }
    };
    object(1, 7, 2, 7, 3, 4, 1);
    object(7, 13, 2, 7, 9, 4, 2);
    object(3, 12, 10, 16, 7, 12, 3);
    std::string digest;
    for (auto layout : {Layout::NCHW, Layout::CHW, Layout::NHWC, Layout::HWC}) {
        const auto f = float_tensor("flows", layout, w, h, 2, flow);
        const auto p = float_tensor("cellprob", Layout::HW, w, h, 1, probabilities);
        const auto run = postprocess_cellpose_2d(f, p, w, h);
        check(run.raster.labels() == expected && run.source_labels == std::vector<std::uint32_t>({1, 2, 3}) &&
              run.candidates_considered == 3 && !run.rejected_flow_error && !run.rejected_small,
              "Cellpose changed exact touching or separate object membership");
        if (digest.empty())
            digest = run.sha256;
        check(run.sha256 == digest && run.raster.sha256() == LabelRaster(w, h, expected).sha256(),
              "Cellpose post-processing digest depends on tensor layout");
    }
    auto with_patch = expected;
    std::uint32_t state = 1729;
    for (std::int64_t y = 10; y < 16; ++y)
        for (std::int64_t x = 15; x < 23; ++x) {
            const auto i = static_cast<std::size_t>(y * w + x);
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            flow[2 * i] = state & 1u ? 0.001f : -0.001f;
            flow[2 * i + 1] = state & 2u ? 0.001f : -0.001f;
            probabilities[i] = 4.0f;
            with_patch[i] = 4;
        }
    const auto f = float_tensor("flows", Layout::NHWC, w, h, 2, flow);
    const auto p = float_tensor("cellprob", Layout::NCHW, w, h, 1, probabilities);
    const auto filtered = postprocess_cellpose_2d(f, p, w, h);
    check(filtered.raster.labels() == expected && filtered.rejected_flow_error == 1 &&
          filtered.candidates_considered == 4, "Cellpose flow error did not reject only the incoherent patch");
    CellposePostProcessOptions options;
    options.flow_error_threshold = 0;
    check(postprocess_cellpose_2d(f, p, w, h, options).raster.labels() == with_patch,
          "Disabling Cellpose flow error lost the patch");
    options = {};
    options.min_area_pixels = 31;
    auto large_only = expected;
    for (auto& label : large_only)
        label = label == 3 ? 1u : 0u;
    const auto larger = postprocess_cellpose_2d(f, p, w, h, options);
    check(larger.raster.labels() == large_only && larger.rejected_small == 2 && larger.rejected_flow_error == 1,
          "Cellpose area rejection or compaction differs");
    options = {};
    options.cellprob_threshold = 4;
    check(postprocess_cellpose_2d(f, p, w, h, options).raster.foreground_pixels() == 0,
          "Cellpose foreground threshold must be strict");
    options = {};
    options.max_regions = 2;
    refuses<WorkflowCaptureLimit>([&] { postprocess_cellpose_2d(f, p, w, h, options); }, "Cellpose region cap ignored");
    refuses<WorkflowCaptureLimit>([&] { postprocess_cellpose_2d(f, p, w, h, {}, 512); }, "Cellpose work cap ignored");
    std::atomic<bool> cancelled{true};
    refuses<WorkflowCancelled>([&] { postprocess_cellpose_2d(f, p, w, h, {}, 8192, &cancelled); },
                               "Cellpose cancellation ignored");
    auto bad = f;
    std::get<std::vector<float>>(bad.storage)[0] = std::numeric_limits<float>::quiet_NaN();
    refuses<std::invalid_argument>([&] { postprocess_cellpose_2d(bad, p, w, h); }, "NaN Cellpose flow admitted");

    const auto zero_flow = float_tensor("flows", Layout::HWC, 2, 2, 2, std::vector<float>(8));
    const auto diagonal = float_tensor("cellprob", Layout::HWC, 2, 2, 1, {4, -4, -4, 4});
    options = {};
    options.convergence_radius = 1;
    check(postprocess_cellpose_2d(zero_flow, diagonal, 2, 2, options).raster.labels() ==
          std::vector<std::uint32_t>({1, 0, 0, 2}), "Cellpose clustered diagonals within one pixel");
    options.convergence_radius = 1.5;
    check(postprocess_cellpose_2d(zero_flow, diagonal, 2, 2, options).raster.labels() ==
          std::vector<std::uint32_t>({1, 0, 0, 1}), "Cellpose discarded diagonal neighbors within radius");
    options.convergence_radius = 0;
    options.n_iter = 2;
    const auto subpixel = float_tensor("flows", Layout::HWC, 3, 1, 2, {0, 0.8f, 0, -0.3f, 0, 0});
    const auto subpixel_prob = float_tensor("cellprob", Layout::HW, 3, 1, 1, {4, 4, -4});
    check(postprocess_cellpose_2d(subpixel, subpixel_prob, 3, 1, options).raster.labels() ==
          std::vector<std::uint32_t>({1, 1, 0}), "Cellpose did not bilinearly interpolate subpixel flow");
    options.n_iter = 1;
    const auto fast = float_tensor("flows", Layout::HWC, 5, 1, 2, {0, 0, 0, 100, 0, 0, 0, -1, 0, 0});
    const auto fast_prob = float_tensor("cellprob", Layout::HW, 5, 1, 1, {-4, 4, -4, 4, -4});
    check(postprocess_cellpose_2d(fast, fast_prob, 5, 1, options).raster.labels() ==
          std::vector<std::uint32_t>({0, 1, 0, 1, 0}), "Cellpose did not cap the Euler step length");
}

class TestProvider final : public SegmentationModelProvider {
  public:
    using Infer = std::function<SegmentationTensorMap(const SegmentationModelManifest&,
        const SegmentationTensor&, std::size_t, const std::atomic<bool>*)>;
    TestProvider(std::string id, Infer infer, std::string version = "1")
        : id_(std::move(id)), version_(std::move(version)), infer_(std::move(infer)) {}
    std::string provider_id() const override { return id_; }
    std::string provider_version() const override { return version_; }
    bool supports_architecture(Architecture a) const override { return a == Architecture::InstanSeg; }
    std::string runtime_sha256(const SegmentationModelManifest&, const std::atomic<bool>* cancelled) const override {
        workflow_checkpoint(cancelled);
        return bytes_sha(id_ + "/" + version_);
    }
    SegmentationTensorMap infer(const SegmentationModelManifest& m, const SegmentationTensor& input,
        std::size_t work, const std::atomic<bool>* cancelled) const override {
        return infer_(m, input, work, cancelled);
    }
  private:
    std::string id_, version_;
    Infer infer_;
};

void registry_and_execution() {
    SegmentationModelRegistry registry;
    const auto provider = make_synthetic_instanseg_provider();
    auto m = make_synthetic_instanseg_manifest();
    const auto id = m.provider_id, model = m.model_id;
    check(!registry.find_provider(id) && !registry.find_manifest(model) &&
          !registry.unregister_provider(id) && !registry.unregister_manifest(model), "Empty registry returned entries");
    {
        ScopedSegmentationModelRegistration scope(provider, m, registry);
        check(registry.find_provider(id) == provider && registry.find_manifest(model)->sha256() == m.sha256() &&
              registry.provider_ids() == std::vector<std::string>{id} &&
              registry.manifest_ids() == std::vector<std::string>{model}, "Scoped registry snapshots differ");
        refuses<std::invalid_argument>([&] { registry.register_provider(provider); }, "Duplicate provider was admitted");
        refuses<std::invalid_argument>([&] { registry.register_manifest(m); }, "Duplicate manifest was admitted");
        auto other = make_synthetic_instanseg_provider("another-provider");
        refuses<std::invalid_argument>([&] { ScopedSegmentationModelRegistration conflict(other, m, registry); },
                                       "Scoped duplicate registration was admitted");
        check(!registry.find_provider(other->provider_id()), "Failed scoped registration left its provider visible");
        check(registry.unregister_provider(id), "Explicit provider removal failed");
        registry.register_provider(provider);
    }
    check(!registry.find_manifest(model) && registry.find_provider(id) == provider,
          "Scoped cleanup removed another provider or kept its manifest");
    check(registry.unregister_provider(id), "Replacement provider removal failed");
    auto inadmissible = m;
    inadmissible.license_spdx = "CC-BY-NC-4.0";
    refuses<std::invalid_argument>([&] { registry.register_manifest(inadmissible); }, "Registry admitted restricted manifest");
    refuses<std::invalid_argument>([&] { registry.register_provider(nullptr); }, "Registry admitted null provider");
    std::vector<std::future<void>> workers;
    for (unsigned i = 0; i < 8u; ++i) {
        workers.push_back(std::async(std::launch::async, [&, i] {
            const auto suffix = std::to_string(i);
            auto p = make_synthetic_cellpose_provider("provider." + suffix);
            auto manifest = make_synthetic_cellpose_manifest("model." + suffix, p->provider_id());
            ScopedSegmentationModelRegistration registration(p, manifest, registry);
            check(registry.find_provider(p->provider_id()) == p &&
                  registry.find_manifest(manifest.model_id)->sha256() == manifest.sha256(),
                  "Concurrent registry lost an owned entry");
            check(!registry.provider_ids().empty() && !registry.manifest_ids().empty(),
                  "Concurrent registry iteration lost the caller's entries");
        }));
    }
    for (auto& worker : workers)
        worker.get();
    check(registry.manifest_ids().empty() && registry.provider_ids().empty(), "Concurrent registry leaked an entry");

    const auto native = SegmentationModelRegistry::global().find_provider("org.qupathxx.instanseg-libtorch");
#ifdef QUPATHXX_HAS_INSTANSEG
    check(native && native->supports_architecture(Architecture::InstanSeg) &&
          !native->supports_architecture(Architecture::Cellpose2D), "Opt-in LibTorch provider not registered");
#else
    check(!native, "Disabled LibTorch provider was registered");
#endif
    const auto raw = raw_pixels<std::uint16_t>(5, 4, 1, SampleType::UInt16,
        {0, 0, 0, 0, 0, 0, 10, 10, 0, 20, 0, 10, 0, 0, 20, 0, 0, 0, 0, 0});
    const std::vector<std::uint32_t> exact{0, 0, 0, 0, 0, 0, 1, 1, 0, 2, 0, 1, 0, 0, 2, 0, 0, 0, 0, 0};
    const auto run = execute_segmentation_model(raw, m, *provider);
    check(run.postprocess.raster.labels() == exact && run.manifest_sha256 == m.sha256() &&
          run.weights_sha256 == m.weights_sha256 &&
          run.result_sha256 == execute_segmentation_model(raw, m, *provider).result_sha256 &&
          run.result_sha256 != execute_segmentation_model(raw, m, *provider, {}, {}, 2).result_sha256,
          "Synthetic InstanSeg execution, weights or limits are missing from the identity");
    const auto different = make_synthetic_cellpose_provider(m.provider_id);
    refuses<std::invalid_argument>([&] { execute_segmentation_model(raw, m, *different); },
                                   "Wrong architecture provider was admitted");
    const auto wrong_id = make_synthetic_instanseg_provider("wrong-id");
    refuses<std::invalid_argument>([&] { execute_segmentation_model(raw, m, *wrong_id); },
                                   "Wrong provider ID was admitted");
    refuses<std::invalid_argument>([&] { execute_segmentation_model(raw, m, *provider, StarDistPostProcessOptions{}); },
                                   "Wrong architecture override was admitted");
    refuses<WorkflowCaptureLimit>([&] { execute_segmentation_model(raw, m, *provider, {}, {}, 1); },
                                  "Direct execution ignored the global region cap");

    m.outputs.push_back({"aux", DType::Float64, Layout::HW, 1});
    const auto test_heads = [&](int defect) {
        return TestProvider(id, [provider, defect](const auto& manifest, const auto& input,
                                                   std::size_t work, const auto* cancelled) {
            auto original = manifest;
            original.outputs.pop_back();
            auto result = provider->infer(original, input, work, cancelled);
            if (defect == 1)
                return result;
            auto values = std::vector<double>(20);
            if (defect == 4)
                values[0] = std::numeric_limits<double>::quiet_NaN();
            const auto name = defect == 2 ? "undeclared" : "aux";
            const auto dimensions = defect == 3 ? std::vector<std::int64_t>{5, 4} : std::vector<std::int64_t>{4, 5};
            result.emplace(name, SegmentationTensor{name, defect == 5 ? DType::Float32 : DType::Float64,
                Layout::HW, dimensions, std::move(values)});
            return result;
        });
    };
    check(execute_segmentation_model(raw, m, test_heads(0)).postprocess.raster.labels() == exact,
          "Declared auxiliary head was not admitted");
    for (int defect = 1; defect <= 5; ++defect)
        refuses<std::invalid_argument>([&] { execute_segmentation_model(raw, m, test_heads(defect)); },
            "Malformed auxiliary tensor was admitted");
}

class FixtureDirectory {
  public:
    FixtureDirectory() : path(fs::current_path() /
        ("qpx-segmentation-model-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        check(fs::create_directory(path), "Could not create unique O02 fixture directory");
    }
    ~FixtureDirectory() {
        if (std::uncaught_exceptions()) {
            std::cerr << "O02 failure fixtures retained at " << path << '\n';
            return;
        }
        std::error_code error;
        for (fs::directory_iterator i(path, error), end; !error && i != end; i.increment(error)) {
            std::error_code remove_error;
            fs::remove(i->path(), remove_error);
        }
        fs::remove(path, error);
    }
    const fs::path path;
};

constexpr std::uint32_t side = 76;
constexpr std::uint32_t pad = 5;
constexpr std::uint32_t crop_size = 64;
constexpr std::array centers{std::pair{14, 13}, std::pair{48, 15},
                             std::pair{17, 47}, std::pair{45, 46}};

std::vector<std::uint16_t> write_ome_tiff(const fs::path& path) {
    const std::string xml =
        "<OME xmlns=\"http://www.openmicroscopy.org/Schemas/OME/2016-06\"><Image ID=\"Image:0\">"
        "<Pixels ID=\"Pixels:0\" DimensionOrder=\"XYCZT\" Type=\"uint16\" SizeX=\"76\" SizeY=\"76\" "
        "SizeC=\"1\" SizeZ=\"1\" SizeT=\"1\" PhysicalSizeX=\"0.5\" PhysicalSizeY=\"0.5\" "
        "PhysicalSizeXUnit=\"um\" PhysicalSizeYUnit=\"um\">"
        "<Channel ID=\"Channel:0\" Name=\"Nuclei\" SamplesPerPixel=\"1\"/><TiffData IFD=\"0\" PlaneCount=\"1\"/>"
        "</Pixels></Image></OME>";
    constexpr std::uint32_t description = 8 + 2 + 12 * 12 + 4;
    const auto payload = (description + static_cast<std::uint32_t>(xml.size()) + 2u) & ~1u;
    std::string bytes(payload + side * side * 2u, '\0');
    const auto put = [&](std::uint32_t at, std::uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i)
            bytes[at + i] = static_cast<char>((value >> (8 * i)) & 255u);
    };
    bytes[0] = bytes[1] = 'I';
    put(2, 42, 2);
    put(4, 8, 4);
    put(8, 12, 2);
    std::uint32_t at = 10;
    const auto tag = [&](std::uint32_t id, std::uint32_t type, std::uint32_t count, std::uint32_t value) {
        put(at, id, 2);
        put(at + 2, type, 2);
        put(at + 4, count, 4);
        put(at + 8, value, 4);
        at += 12;
    };
    tag(256, 4, 1, side); tag(257, 4, 1, side); tag(258, 3, 1, 16);
    tag(259, 3, 1, 1); tag(262, 3, 1, 1); tag(270, 2, static_cast<std::uint32_t>(xml.size() + 1), description);
    tag(273, 4, 1, payload); tag(277, 3, 1, 1); tag(278, 4, 1, side);
    tag(279, 4, 1, side * side * 2); tag(284, 3, 1, 1); tag(339, 3, 1, 1);
    std::copy(xml.begin(), xml.end(), bytes.begin() + description);
    std::vector<std::uint16_t> raw(side * side);
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            double value = 100.0;
            for (const auto& center : centers) {
                const auto dx = static_cast<double>(x) - pad - center.first;
                const auto dy = static_cast<double>(y) - pad - center.second;
                value += 4000.0 * std::exp(-(dx * dx + dy * dy) / 32.0);
            }
            const auto i = y * side + x;
            raw[i] = static_cast<std::uint16_t>(std::lround(value));
            put(payload + i * 2, raw[i], 2);
        }
    write_file(path, bytes);
    return raw;
}

void calibrate(SegmentationModelManifest& m) {
    m.pixel_size.required = true;
    m.pixel_size.expected_um = 0.5;
    m.input.divisible_by = 2;
}

struct Study {
    explicit Study(const fs::path& image)
        : image_id(project.add_tiff_image(image.u8string(), {})), doc(project.document(image_id)),
          area(doc->add_rectangle({pad, pad, crop_size, crop_size}, "Gaussian nuclei crop")) {
        check(doc->pixel_width_um() == 0.5 && doc->pixel_height_um() == 0.5, "OME calibration differs");
    }
    Project project;
    std::uint64_t image_id;
    std::shared_ptr<Document> doc;
    std::uint64_t area;
};

struct KeptModelRun {
    LabelAnalysisRequest request;
    std::shared_ptr<const LabelAnalysisRun> run;
    std::string id;
    std::vector<std::uint64_t> objects;
};

KeptModelRun publish(Study& study, const SegmentationModelRunOptions& options) {
    auto request = LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, options);
    check(static_cast<int>(request.method()) == 5, "Legacy label method ordinals changed");
    auto run = run_label_analysis(request);
    const auto id = keep_label_analysis(*study.doc, request, *run);
    check(id == run->sha256(), "Kept result differs from the run digest");
    auto objects = publish_label_analysis(*study.doc, request, *run, "Nucleus");
    check(study.doc->undo_label() == "Add segmentation model labels", "Publication has wrong undo command");
    return {std::move(request), std::move(run), id, std::move(objects)};
}

void verify_publication(const Document& doc, std::uint64_t roi, const KeptModelRun& published,
    const SegmentationModelManifest& m, const SegmentationModelProvider& provider,
    const std::vector<std::uint16_t>& raw) {
    const auto& run = *published.run;
    check(run.raster().width() == crop_size && run.raster().height() == crop_size &&
          run.raster().regions().size() == centers.size() && published.objects.size() == centers.size() &&
          run.contours()->components().size() == centers.size() &&
          run.measurements().size() == centers.size() && run.raster().labels().front() == 0 &&
          run.raster().labels().back() == 0 &&
          std::string(run.measurement_domain()) == "original-raw-channel-samples",
          "Project run did not produce the expected four measured contours");
    std::array<std::uint64_t, 5> sums{}, counts{};
    std::array<std::uint16_t, 5> minimum, maximum{};
    minimum.fill(UINT16_MAX);
    for (std::uint32_t y = 0; y < crop_size; ++y)
        for (std::uint32_t x = 0; x < crop_size; ++x) {
            const auto label = run.raster().labels()[y * crop_size + x];
            check(label < sums.size(), "Raster used an out-of-range source label");
            if (!label)
                continue;
            const auto value = raw[(y + pad) * side + x + pad];
            sums[label] += value;
            ++counts[label];
            minimum[label] = std::min(minimum[label], value);
            maximum[label] = std::max(maximum[label], value);
        }
    std::array<bool, 5> seen{};
    for (const auto& center : centers) {
        const auto label = run.raster().labels()[static_cast<std::size_t>(center.second) * crop_size +
                                                static_cast<std::size_t>(center.first)];
        check(label > 0 && label < seen.size() && !seen[label], "Bright center does not have its own dense label");
        seen[label] = true;
        const auto object = doc.annotation(published.objects.at(label - 1));
        check(object.geometry.contains({static_cast<double>(pad) + center.first + 0.5,
                                        static_cast<double>(pad) + center.second + 0.5}) &&
              object.parent_id == roi && object.kind == ObjectKind::Detection,
              "Published contour is misregistered in the level-zero image or ROI hierarchy");
        const auto& meta = object.properties->metadata();
        check(meta.at("qpx.label-analysis.method/1") == "segmentation-model" &&
              meta.at("qpx.segmentation-model.architecture/1") == segmentation_model_architecture_name(m.architecture) &&
              meta.at("qpx.segmentation-model.id/1") == m.model_id &&
              meta.at("qpx.segmentation-model.provider/1") == m.provider_id &&
              meta.at("qpx.segmentation-model.manifest/1") == m.sha256() &&
              meta.at("qpx.segmentation-model.weights/1") == m.weights_sha256 &&
              meta.at("qpx.segmentation-model.runtime/1") == provider.runtime_sha256(m, nullptr) &&
              meta.at("qpx.segmentation-model.license/1") == m.license_spdx &&
              meta.at("qpx.segmentation-model.source-label/1") == run.source_code(label - 1).decimal() &&
              meta.at("qpx.label-analysis.run/1") == published.id &&
              meta.at("qpx.label-analysis.input/1") == run.input_sha256() &&
              meta.at("qpx.label-analysis.raster/1") == run.raster().sha256(),
              "Published model metadata lacks exact identity or attribution");
        const auto& measured = run.measurements().at(label - 1);
        const auto& channel = measured.channels.at(0);
        check(measured.pixels == counts[label] && measured.valid_pixels == counts[label] &&
              channel.finite_samples == counts[label] && !channel.nonfinite_samples &&
              channel.minimum == static_cast<double>(minimum[label]) &&
              channel.maximum == static_cast<double>(maximum[label]) && maximum[label] == 4100 &&
              channel.sum == static_cast<double>(sums[label]) &&
              object.properties->measurements().at("Raw channel 0: sum") == static_cast<double>(sums[label]),
              "Published measurements do not match original UInt16 data");
    }
}

std::shared_ptr<const LabelAnalysisRun> replay_exports(const Document& doc, const KeptModelRun& saved,
    const fs::path& root, const std::string& stem) {
    const auto replayed = run_label_analysis(replay_label_analysis(doc, saved.id));
    check(replayed->sha256() == saved.run->sha256() && replayed->input_sha256() == saved.run->input_sha256() &&
          replayed->raster().sha256() == saved.run->raster().sha256() &&
          replayed->raster().labels() == saved.run->raster().labels() &&
          replayed->source_labels() == saved.run->source_labels(), "Saved segmentation replay lost exact identity");
    const auto before = root / (stem + ".csv"), after = root / (stem + "-replay.csv");
    const auto bytes = save_label_analysis_csv(*saved.run, before.u8string());
    const auto replay_bytes = save_label_analysis_csv(*replayed, after.u8string());
    check(bytes > 0 && bytes == replay_bytes && read_file(before) == read_file(after), "Replayed CSV bytes changed");
    const auto qpl = root / (stem + ".qpl"), qpl_replay = root / (stem + "-replay.qpl");
    save_label_analysis_raster(*saved.run, qpl.u8string());
    save_label_analysis_raster(*replayed, qpl_replay.u8string());
    const auto raster = open_label_raster(qpl.u8string());
    check(raster.sha256() == replayed->raster().sha256() && raster.labels() == replayed->raster().labels() &&
          read_file(qpl) == read_file(qpl_replay), "QPL1 round trip or saved replay bytes changed");
    return replayed;
}

void file_weights(Study& study, const fs::path& root) {
    const auto path = root / "authored-test.weights";
    const std::string contents = "QPX authored procedural provider identity fixture v1";
    write_file(path, contents);
    const auto id = std::string("org.qupathxx.test.file-weights");
    auto m = make_synthetic_instanseg_manifest("org.qupathxx.test.file-weights-model", id);
    const auto procedural = m;
    const auto fallback = make_synthetic_instanseg_provider(id);
    m.weights_kind = SegmentationWeightsKind::File;
    m.weights_path = path.u8string();
    m.weights_sha256 = bytes_sha(contents);
    m.weights_max_bytes = 1024;
    auto provider = std::make_shared<const TestProvider>(id, [&, procedural](const auto& manifest, const auto& input,
        std::size_t work, const std::atomic<bool>* cancelled) {
        if (read_file(fs::u8path(manifest.weights_path)) != contents)
            throw std::runtime_error("The authored provider saw unexpected fixture bytes");
        return fallback->infer(procedural, input, work, cancelled);
    });
    ScopedSegmentationModelRegistration registered(provider, m);
    SegmentationModelRunOptions options;
    options.model_id = m.model_id;
    const auto request = LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, options);
    const auto run = run_label_analysis(request);
    const auto record = keep_label_analysis(*study.doc, request, *run);
    check(run->raster().regions().size() == 4, "File weights fixture failed the valid native route");
    refuses<std::invalid_argument>([&] { save_label_analysis_raster(*run, path.u8string()); },
                                   "QPL could overwrite protected weights");
    write_file(path, contents + " changed");
    refuses<WorkflowInputChanged>([&] { run_label_analysis(replay_label_analysis(*study.doc, record)); },
                                  "Replay admitted changed weights file bytes");
    refuses<WorkflowInputChanged>([&] { save_label_analysis_csv(*run, (root / "changed-weights.csv").u8string()); },
                                  "Export admitted changed weights file bytes");
    check(!fs::exists(root / "changed-weights.csv"), "Changed weights produced an accepted export");
    remove_label_analysis(*study.doc, record);
}

void jobs(Study& study, const SegmentationModelRunOptions& options) {
    const auto request = LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, options);
    LabelAnalysisJob job;
    check(job.request(request) && job.wait(*study.doc).state == "ready" && job.result() &&
          job.result()->sha256() == run_label_analysis(request)->sha256(),
          "Native segmentation job did not return the exact result");

    std::atomic<bool> entered{false};
    const auto id = std::string("org.qupathxx.test.cancel");
    auto m = make_synthetic_instanseg_manifest("org.qupathxx.test.cancel-model", id);
    auto gate = std::make_shared<const TestProvider>(id, [&](const auto&, const auto&, std::size_t,
                                                          const std::atomic<bool>* cancelled) -> SegmentationTensorMap {
        entered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            workflow_checkpoint(cancelled);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        throw std::runtime_error("Test provider was never cancelled");
    });
    ScopedSegmentationModelRegistration registered(gate, m);
    SegmentationModelRunOptions blocked;
    blocked.model_id = m.model_id;
    const auto pending = LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, blocked);
    const auto wait_entered = [&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!entered.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(entered.load(), "Segmentation worker did not enter inference");
    };
    LabelAnalysisJob cancelled;
    check(cancelled.request(pending), "Could not start the cancellable segmentation job");
    wait_entered();
    cancelled.cancel();
    check(cancelled.wait(*study.doc).state == "cancelled" && !cancelled.result(), "Cancelled segmentation job published a result");
    entered.store(false);
    LabelAnalysisJob stale;
    check(stale.request(pending), "Could not start the stale segmentation job");
    wait_entered();
    study.doc->execute({ObjectEdit::replace_geometry(study.area,
        Roi::rectangle({pad, pad, crop_size - 2, crop_size}), "Changed crop")}, "Change model ROI");
    check(!pending.matches(*study.doc) && stale.wait(*study.doc).state == "stale" && !stale.result(),
          "Changed ROI left a current segmentation job");
    study.doc->undo();
}

void project_workflow(const fs::path& root) {
    const auto image = root / "four-nuclei.ome.tif";
    const auto raw = write_ome_tiff(image);
    const auto star_provider = make_synthetic_stardist_provider();
    const auto cell_provider = make_synthetic_cellpose_provider();
    const auto instan_provider = make_synthetic_instanseg_provider();
    auto star = make_synthetic_stardist_manifest();
    auto cell = make_synthetic_cellpose_manifest();
    auto instan = make_synthetic_instanseg_manifest();
    calibrate(star);
    calibrate(cell);
    calibrate(instan);
    cell.outputs[0].layout = Layout::NHWC;
    instan.outputs[0].dtype = DType::UInt32;
    ScopedSegmentationModelRegistration star_registration(star_provider);
    ScopedSegmentationModelRegistration cell_registration(cell_provider, cell);
    ScopedSegmentationModelRegistration instan_registration(instan_provider, instan);
    const auto file = root / "stardist.json";
    const auto text = star.to_json();
    write_file(file, text);
    check(SegmentationModelManifest::load_file(file.u8string()).sha256() == star.sha256(), "Loaded manifest identity differs");
    refuses<std::invalid_argument>([&] { SegmentationModelManifest::load_file(file.u8string(), 12); },
                                   "Manifest loading ignored its file size limit");
    std::atomic<bool> cancelled{true};
    refuses<WorkflowCancelled>([&] { SegmentationModelManifest::load_file(file.u8string(), 65536, &cancelled); },
                               "Manifest loading ignored cancellation");

    Study study(image);
    SegmentationModelRunOptions star_options;
    star_options.manifest_path = file.u8string();
    star_options.max_regions = 6;
    auto wrong_model = star_options;
    wrong_model.model_id = instan.model_id;
    refuses<std::invalid_argument>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, wrong_model);
    }, "File manifest accepted a mismatched requested model ID");
    wrong_model.model_id = star.model_id;
    wrong_model.expected_manifest_sha256 = std::string(64, 'a');
    refuses<WorkflowInputChanged>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, wrong_model);
    }, "File manifest accepted a mismatched SHA-256 pin");
    const auto star_run = publish(study, star_options);
    verify_publication(*study.doc, study.area, star_run, star, *star_provider, raw);
    const auto file_project = root / "stardist.qpx";
    study.project.save_new(file_project.u8string());
    const auto file_reopened = Project::open_without_journal_recovery(file_project.u8string());
    const auto file_doc = file_reopened->document(study.image_id);
    const auto replayed = replay_exports(*file_doc, star_run, root, "stardist");
    verify_publication(*file_doc, study.area, star_run, star, *star_provider, raw);
    refuses<std::invalid_argument>([&] { save_label_analysis_csv(*star_run.run, file.u8string()); },
                                   "CSV could overwrite the file-backed manifest");
    refuses<std::invalid_argument>([&] { save_label_analysis_raster(*star_run.run, file.u8string()); },
                                   "QPL could overwrite the file-backed manifest");
    check(read_file(file) == text, "Protected manifest bytes changed");

    Study cell_study(image);
    SegmentationModelRunOptions cell_options;
    cell_options.model_id = cell.model_id;
    cell_options.cellpose = cell.cellpose_defaults;
    cell_options.cellpose->n_iter = 40;
    const auto cell_run = publish(cell_study, cell_options);
    verify_publication(*cell_study.doc, cell_study.area, cell_run, cell, *cell_provider, raw);
    const auto cell_project = root / "cellpose.qpx";
    cell_study.project.save_new(cell_project.u8string());
    const auto cell_reopened = Project::open_without_journal_recovery(cell_project.u8string());
    const auto cell_doc = cell_reopened->document(cell_study.image_id);
    replay_exports(*cell_doc, cell_run, root, "cellpose");
    const auto removed = remove_label_publication(*cell_doc, cell_run.id);
    check(removed == cell_run.objects && cell_doc->object_count() == 1, "Removal left model objects");
    cell_doc->undo();
    verify_publication(*cell_doc, cell_study.area, cell_run, cell, *cell_provider, raw);
    cell_doc->redo();
    check(cell_doc->object_count() == 1, "Redo did not remove model objects");
    remove_label_analysis(*cell_doc, cell_run.id);
    check(label_analysis_ids(*cell_doc).empty(), "Segmentation recipe remains after removal");

    Study instan_study(image);
    SegmentationModelRunOptions instan_options;
    instan_options.model_id = instan.model_id;
    const auto instan_run = publish(instan_study, instan_options);
    verify_publication(*instan_study.doc, instan_study.area, instan_run, instan, *instan_provider, raw);
    const auto instan_project = root / "instanseg-procedural.qpx";
    instan_study.project.save_new(instan_project.u8string());
    const auto instan_reopened = Project::open_without_journal_recovery(instan_project.u8string());
    const auto instan_doc = instan_reopened->document(instan_study.image_id);
    replay_exports(*instan_doc, instan_run, root, "instanseg-procedural");

    study.doc->set_calibration(2, 2);
    refuses<std::invalid_argument>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, star_options);
    }, "Wrong document calibration was admitted");
    study.doc->undo();
    auto rejected = star_options;
    rejected.stardist = star.stardist_defaults;
    rejected.stardist->min_area_pixels = 500;
    const auto empty = run_label_analysis(LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, rejected));
    check(empty->raster().regions().empty() && empty->report().rejected_small == 4,
          "Native label report did not propagate small model rejections");

    const auto triangle = study.doc->add_roi(Roi::polygon({{pad, pad}, {pad + crop_size, pad},
                                                          {pad, pad + crop_size}}), "Triangular test crop");
    refuses<std::invalid_argument>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, triangle, {}, star_options);
    }, "Rectangular-only profile accepted a nonrectangular ROI");
    const auto fractional = study.doc->add_rectangle({pad + 0.5, pad, crop_size, crop_size}, "Fractional test crop");
    refuses<std::invalid_argument>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, fractional, {}, star_options);
    }, "Rectangular-only profile accepted fractional ROI");
    auto flexible = star;
    flexible.model_id += ".flexible";
    flexible.require_rectangular_roi = false;
    ScopedSegmentationModelRegistration flexible_registration(flexible);
    SegmentationModelRunOptions optional_roi;
    optional_roi.model_id = flexible.model_id;
    const auto polygon = study.doc->add_roi(Roi::polygon({{pad, pad}, {pad + crop_size, pad},
        {pad + crop_size, pad + crop_size - 3}, {pad + crop_size - 3, pad + crop_size}, {pad, pad + crop_size}}),
        "Polygon around the four nuclei");
    check(run_label_analysis(LabelAnalysisRequest::segmentation_model(*study.doc, polygon, {}, optional_roi))
          ->raster().sha256() == star_run.run->raster().sha256(), "Valid nonrectangular ROI lost in-ROI foreground");
    refuses<std::invalid_argument>([&] {
        run_label_analysis(LabelAnalysisRequest::segmentation_model(*study.doc, triangle, {}, optional_roi));
    }, "Segmentation accepted foreground outside the nonrectangular ROI");

    auto missing = cell_options;
    missing.model_id = "missing";
    refuses<std::invalid_argument>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, missing);
    }, "Missing manifest was admitted");
    auto wrong_provider = instan;
    wrong_provider.model_id += ".wrong";
    wrong_provider.provider_id = cell.provider_id;
    ScopedSegmentationModelRegistration wrong_registration(wrong_provider);
    missing = instan_options;
    missing.model_id = wrong_provider.model_id;
    refuses<std::invalid_argument>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, missing);
    }, "Incompatible registered provider was admitted");
    auto no_provider = instanseg_single_channel_nuclei_manifest((root / "never-loaded.pt").u8string());
    const auto native = SegmentationModelRegistry::global().find_provider(no_provider.provider_id);
    no_provider.model_id += ".missing-provider";
    if (native)
        no_provider.provider_id = "org.qupathxx.test.missing-provider";
    ScopedSegmentationModelRegistration no_provider_registration(no_provider);
    missing.model_id = no_provider.model_id;
    refuses<std::runtime_error>([&] {
        LabelAnalysisRequest::segmentation_model(*study.doc, study.area, {}, missing);
    }, "Unregistered native provider was admitted");

    file_weights(instan_study, root);
    jobs(instan_study, instan_options);
    check(SegmentationModelRegistry::global().unregister_provider(instan.provider_id),
          "Could not replace the replay provider");
    auto runtime_change = std::make_shared<const TestProvider>(instan.provider_id,
        [instan_provider](const auto& m, const auto& input, std::size_t work, const auto* cancelled_flag) {
            return instan_provider->infer(m, input, work, cancelled_flag);
        }, "2");
    ScopedSegmentationModelRegistration changed_runtime(runtime_change);
    refuses<WorkflowInputChanged>([&] { run_label_analysis(replay_label_analysis(*instan_doc, instan_run.id)); },
                                  "Replay admitted a changed runtime that returned the same labels");

    const auto pinned_request = replay_label_analysis(*file_doc, star_run.id);
    write_file(file, text + "\n");
    check(SegmentationModelManifest::load_file(file.u8string()).sha256() == star.sha256(),
          "Whitespace changed the canonical SHA-256");
    refuses<WorkflowInputChanged>([&] { replay_label_analysis(*file_doc, star_run.id); },
                                  "Replay admitted reformatted manifest bytes");
    refuses<WorkflowInputChanged>([&] { run_label_analysis(pinned_request); },
                                  "Captured request admitted a changed manifest file");
    refuses<WorkflowInputChanged>([&] { save_label_analysis_csv(*replayed, (root / "tampered.csv").u8string()); },
                                  "CSV export admitted tampered manifest bytes");
    refuses<WorkflowInputChanged>([&] { save_label_analysis_raster(*replayed, (root / "tampered.qpl").u8string()); },
                                  "QPL export admitted tampered manifest bytes");
    auto altered = star;
    altered.version = "2";
    write_file(file, altered.to_json());
    refuses<WorkflowInputChanged>([&] { replay_label_analysis(*file_doc, star_run.id); },
                                  "Replay admitted a changed canonical manifest");
    check(!fs::exists(root / "tampered.csv") && !fs::exists(root / "tampered.qpl"),
          "Tampered manifest produced accepted exports");
}
} // namespace

int main() {
    try {
        manifests();
        tensors_and_normalization();
        instanseg_codes();
        stardist();
        cellpose();
        registry_and_execution();
        if (has_geos() && has_tiff() && has_project()) {
            const FixtureDirectory fixtures;
            project_workflow(fixtures.path);
            std::cout << "O02 OME-TIFF project publication, replay, export, tamper refusal and jobs passed\n";
        } else {
            std::cout << "O02 project cases require optional GEOS, TIFF and project capabilities\n";
        }
        std::cout << "O02 manifest, tensors, native kernels and registry passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
