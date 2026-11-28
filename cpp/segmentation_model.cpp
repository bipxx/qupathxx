#include "qupathxx/segmentation_model.hpp"
#include "instanseg.hpp"
#include "label_analysis_internal.hpp"
#include "strict_json.hpp"
#include "utf8_text.hpp"
#include "workflow_input.hpp"
#ifdef QUPATHXX_HAS_INSTANSEG
#include "instanseg_torch.hpp"
#include <sstream>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>

namespace qpx {
namespace {
using Json = nlohmann::json;
using Architecture = SegmentationModelArchitecture;
using DType = SegmentationTensorDType;
using Layout = SegmentationTensorLayout;
using Normalization = SegmentationNormalizationKind;
using detail::label_charge;
using detail::label_hash_real;
using detail::label_hash_text;

constexpr std::array architecture_names{"instanseg", "stardist-2d", "cellpose-2d"};
constexpr std::array material_names{"admitted-open", "noncommercial", "proprietary", "unreviewed"};
constexpr std::array weights_names{"file", "synthetic"};
constexpr std::array dtype_names{"float32", "float64", "int32", "uint32", "uint8", "uint16"};
constexpr std::array layout_names{"NCHW", "NHWC", "CHW", "HWC", "HW"};
constexpr std::array normalization_names{"none", "percentile-clip", "z-score", "min-max", "scale-offset"};
constexpr std::uint32_t channel_limit = 4096;
constexpr std::int64_t dimension_limit = 1000000;
constexpr std::size_t region_limit = 1000000;
constexpr std::uint64_t weights_limit = 4ull * 1024 * 1024 * 1024;
constexpr char torch_provider_id[] = "org.qupathxx.instanseg-libtorch";

template <class Enum, std::size_t N>
const char* enum_name(Enum value, const std::array<const char*, N>& names) {
    const auto index = static_cast<std::size_t>(value);
    if (index >= N)
        throw std::invalid_argument("Unknown segmentation model enum value");
    return names[index];
}

template <class Enum, std::size_t N>
Enum parse_enum(const Json& value, const std::array<const char*, N>& names) {
    const auto& name = value.get_ref<const std::string&>();
    for (std::size_t i = 0; i < N; ++i)
        if (name == names[i])
            return static_cast<Enum>(i);
    throw std::invalid_argument("Unknown segmentation model enum name: " + name);
}

void require_name(const std::string& value) {
    detail::bounded_utf8(value, 256);
    if (value.empty())
        throw std::invalid_argument("Segmentation model and tensor names must be nonempty");
}

bool is_sha256(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string hash_bytes(std::string_view value) {
    Sha256 hash;
    hash.update(value.data(), value.size());
    return hash.finish();
}

bool unit_interval(double value) { return value >= 0.0 && value <= 1.0; }
bool positive(double value) { return std::isfinite(value) && value > 0.0; }

void require_keys(const Json& value, std::initializer_list<const char*> keys) {
    if (!value.is_object() || value.size() != keys.size())
        throw std::invalid_argument("Unexpected segmentation manifest members");
    for (const auto* key : keys)
        if (!value.contains(key))
            throw std::invalid_argument(std::string("Missing segmentation manifest member: ") + key);
}

std::uint64_t read_unsigned(const Json& value, std::uint64_t maximum) {
    if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
        throw std::invalid_argument("Segmentation manifest requires a nonnegative integer");
    const auto number = value.get<std::uint64_t>();
    if (number > maximum)
        throw std::invalid_argument("Segmentation manifest integer exceeds limit");
    return number;
}

double read_real(const Json& value) {
    if (!value.is_number())
        throw std::invalid_argument("Segmentation manifest requires a finite number");
    const auto number = value.get<double>();
    if (!std::isfinite(number))
        throw std::invalid_argument("Segmentation manifest requires a finite number");
    return number;
}

std::optional<double> read_optional_real(const Json& value) {
    return value.is_null() ? std::nullopt : std::optional<double>{read_real(value)};
}

Json optional_real(const std::optional<double>& value) {
    return value ? Json(*value) : Json(nullptr);
}

Json spec_json(const SegmentationTensorSpec& s) {
    return {{"name", s.name}, {"dtype", enum_name(s.dtype, dtype_names)},
            {"layout", enum_name(s.layout, layout_names)}, {"channels", s.channels},
            {"min_height", s.min_height}, {"max_height", s.max_height},
            {"min_width", s.min_width}, {"max_width", s.max_width}, {"divisible_by", s.divisible_by}};
}

SegmentationTensorSpec read_spec(const Json& j) {
    require_keys(j, {"name", "dtype", "layout", "channels", "min_height", "max_height",
                     "min_width", "max_width", "divisible_by"});
    return {j.at("name").get<std::string>(), parse_enum<DType>(j.at("dtype"), dtype_names),
            parse_enum<Layout>(j.at("layout"), layout_names),
            static_cast<std::uint32_t>(read_unsigned(j.at("channels"), channel_limit)),
            static_cast<std::int64_t>(read_unsigned(j.at("min_height"), dimension_limit)),
            static_cast<std::int64_t>(read_unsigned(j.at("max_height"), dimension_limit)),
            static_cast<std::int64_t>(read_unsigned(j.at("min_width"), dimension_limit)),
            static_cast<std::int64_t>(read_unsigned(j.at("max_width"), dimension_limit)),
            static_cast<std::int64_t>(read_unsigned(j.at("divisible_by"), dimension_limit))};
}

Json star_json(const StarDistPostProcessOptions& o) {
    return {{"prob_threshold", o.prob_threshold}, {"nms_iou_threshold", o.nms_iou_threshold},
            {"min_area_pixels", o.min_area_pixels}, {"max_regions", o.max_regions},
            {"ray_scale", o.ray_scale}, {"max_candidates", o.max_candidates}};
}

StarDistPostProcessOptions read_star(const Json& j) {
    require_keys(j, {"prob_threshold", "nms_iou_threshold", "min_area_pixels", "max_regions",
                     "ray_scale", "max_candidates"});
    return {read_real(j.at("prob_threshold")), read_real(j.at("nms_iou_threshold")),
            read_unsigned(j.at("min_area_pixels"), UINT32_MAX),
            static_cast<std::size_t>(read_unsigned(j.at("max_regions"), region_limit)),
            read_real(j.at("ray_scale")),
            static_cast<std::size_t>(read_unsigned(j.at("max_candidates"), UINT32_MAX))};
}

Json cell_json(const CellposePostProcessOptions& o) {
    return {{"cellprob_threshold", o.cellprob_threshold}, {"n_iter", o.n_iter},
            {"step_size", o.step_size}, {"convergence_radius", o.convergence_radius},
            {"flow_error_threshold", o.flow_error_threshold}, {"min_area_pixels", o.min_area_pixels},
            {"max_regions", o.max_regions}};
}

CellposePostProcessOptions read_cell(const Json& j) {
    require_keys(j, {"cellprob_threshold", "n_iter", "step_size", "convergence_radius",
                     "flow_error_threshold", "min_area_pixels", "max_regions"});
    return {read_real(j.at("cellprob_threshold")),
            static_cast<std::uint32_t>(read_unsigned(j.at("n_iter"), UINT32_MAX)),
            read_real(j.at("step_size")), read_real(j.at("convergence_radius")),
            read_real(j.at("flow_error_threshold")), read_unsigned(j.at("min_area_pixels"), UINT32_MAX),
            static_cast<std::size_t>(read_unsigned(j.at("max_regions"), region_limit))};
}

struct TensorDimensions {
    std::int64_t height, width, channels;
};

bool planar(Layout layout) { return layout == Layout::NCHW || layout == Layout::CHW; }

std::vector<std::int64_t> tensor_shape(Layout layout, TensorDimensions d) {
    switch (layout) {
    case Layout::NCHW: return {1, d.channels, d.height, d.width};
    case Layout::NHWC: return {1, d.height, d.width, d.channels};
    case Layout::CHW: return {d.channels, d.height, d.width};
    case Layout::HWC: return {d.height, d.width, d.channels};
    case Layout::HW: return {d.height, d.width};
    }
    throw std::invalid_argument("Unknown segmentation tensor layout");
}

TensorDimensions dimensions(const SegmentationTensor& tensor) {
    const auto& s = tensor.shape;
    switch (tensor.layout) {
    case Layout::NCHW:
        if (s.size() == 4 && s[0] == 1) return {s[2], s[3], s[1]};
        break;
    case Layout::NHWC:
        if (s.size() == 4 && s[0] == 1) return {s[1], s[2], s[3]};
        break;
    case Layout::CHW:
        if (s.size() == 3) return {s[1], s[2], s[0]};
        break;
    case Layout::HWC:
        if (s.size() == 3) return {s[0], s[1], s[2]};
        break;
    case Layout::HW:
        if (s.size() == 2) return {s[0], s[1], 1};
        break;
    }
    throw std::invalid_argument("Segmentation tensor shape differs from its layout or batch is not one");
}

bool fits(const SegmentationTensorSpec& s, TensorDimensions d, std::uint32_t input_channels) {
    return d.channels == (s.channels ? s.channels : input_channels) &&
           (s.layout != Layout::HW || d.channels == 1) &&
           d.height >= s.min_height && d.height <= s.max_height && d.height % s.divisible_by == 0 &&
           d.width >= s.min_width && d.width <= s.max_width && d.width % s.divisible_by == 0;
}

std::size_t offset(Layout layout, std::size_t spatial, std::size_t channels,
                   std::size_t pixel, std::size_t channel) {
    return planar(layout) ? channel * spatial + pixel : pixel * channels + channel;
}

void require_finite_values(const SegmentationTensor& tensor, const std::atomic<bool>* cancelled) {
    std::visit([&](const auto& values) {
        using T = typename std::decay_t<decltype(values)>::value_type;
        if constexpr (std::is_floating_point_v<T>) {
            for (std::size_t i = 0; i < values.size(); ++i) {
                if (!(i & 4095u))
                    workflow_checkpoint(cancelled);
                if (!std::isfinite(values[i]))
                    throw std::invalid_argument("Nonfinite segmentation tensor value");
            }
        }
    }, tensor.storage);
}

const SegmentationTensorSpec& output_spec(const SegmentationModelManifest& m, const char* name) {
    const auto found = std::find_if(m.outputs.begin(), m.outputs.end(),
                                    [name](const auto& spec) { return spec.name == name; });
    if (found == m.outputs.end())
        throw std::invalid_argument(std::string("Missing segmentation output specification: ") + name);
    return *found;
}

void require_regions(std::size_t maximum) {
    if (!maximum || maximum > region_limit)
        throw std::invalid_argument("Segmentation region limit must be 1..1000000");
}

float to_float(double value) {
    if (std::isfinite(value) && std::abs(value) > std::numeric_limits<float>::max())
        throw std::invalid_argument("Segmentation input exceeds Float32 range");
    return static_cast<float>(value);
}

float percentile(const std::vector<float>& sorted, double percent) {
    // Dividing the binary64 representation of 99.9 rounds one step above
    // the fraction used by the admitted InstanSeg normalization.
    const auto fraction = percent == 99.9 ? 0.999 : percent / 100.0;
    const auto rank = fraction * static_cast<double>(sorted.size() - 1);
    const auto i = static_cast<std::size_t>(rank);
    const double lo = sorted[i], hi = sorted[std::min(i + 1, sorted.size() - 1)];
    return static_cast<float>(lo + (hi - lo) * (rank - static_cast<double>(i)));
}

void normalize(std::vector<float>& values, Layout layout, std::size_t pixels, std::size_t channels,
               const SegmentationNormalization& norm, std::size_t used, std::size_t work_bytes,
               const std::atomic<bool>* cancelled) {
    if (norm.kind == Normalization::None)
        return;
    const bool grouped = norm.per_channel && norm.kind != Normalization::ScaleOffset;
    const auto count = grouped ? pixels : values.size();
    std::vector<float> sorted;
    if (norm.kind == Normalization::PercentileClip) {
        label_charge(used, count, sizeof(float), work_bytes);
        sorted.reserve(count);
    }
    for (std::size_t c = 0; c < (grouped ? channels : 1); ++c) {
        const auto index = [&](std::size_t i) {
            return grouped ? offset(layout, pixels, channels, i, c) : i;
        };
        double base = 0.0, denominator = 1.0;
        if (norm.kind != Normalization::ScaleOffset) {
            double low = std::numeric_limits<double>::infinity(), high = -low;
            double mean = 0.0, variance_sum = 0.0;
            std::size_t count_finite = 0;
            sorted.clear();
            for (std::size_t i = 0; i < count; ++i) {
                if (!(i & 4095u))
                    workflow_checkpoint(cancelled);
                const auto value = values[index(i)];
                if (!std::isfinite(value))
                    continue;
                ++count_finite;
                if (norm.kind == Normalization::PercentileClip)
                    sorted.push_back(value);
                else if (norm.kind == Normalization::ZScore) {
                    const auto delta = value - mean;
                    mean += delta / static_cast<double>(count_finite);
                    variance_sum += delta * (value - mean);
                } else {
                    low = std::min(low, static_cast<double>(value));
                    high = std::max(high, static_cast<double>(value));
                }
            }
            if (!count_finite)
                continue;
            if (norm.kind == Normalization::PercentileClip) {
                std::size_t comparisons = 0;
                std::sort(sorted.begin(), sorted.end(), [&](float a, float b) {
                    if (!(comparisons++ & 4095u))
                        workflow_checkpoint(cancelled);
                    return a < b;
                });
                base = percentile(sorted, norm.low_percentile);
                denominator = percentile(sorted, norm.high_percentile) - base + norm.epsilon;
            } else if (norm.kind == Normalization::ZScore) {
                base = mean;
                denominator = std::max(norm.epsilon, std::sqrt(variance_sum / static_cast<double>(count_finite)));
            } else {
                base = low;
                denominator = std::max(norm.epsilon, high - low);
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            auto& value = values[index(i)];
            if (!std::isfinite(value))
                continue;
            double normalized = norm.kind == Normalization::ScaleOffset
                ? value * norm.scale + norm.offset : (value - base) / denominator;
            if (norm.clip && (norm.kind == Normalization::PercentileClip || norm.kind == Normalization::MinMax))
                normalized = std::clamp(normalized, 0.0, 1.0);
            if (!std::isfinite(normalized))
                throw std::invalid_argument("Nonfinite normalized segmentation input");
            value = to_float(normalized);
        }
    }
}
} // namespace

std::string_view segmentation_model_architecture_name(SegmentationModelArchitecture architecture) {
    return enum_name(architecture, architecture_names);
}

bool is_admitted_open_license_spdx(std::string_view spdx) {
    constexpr std::array<std::string_view, 21> admitted{{
        "MIT", "BSD-2-Clause", "BSD-3-Clause", "Apache-2.0", "ISC", "Unlicense", "0BSD",
        "CC0-1.0", "CC-BY-4.0", "GPL-2.0-only", "GPL-2.0-or-later", "GPL-3.0-only",
        "GPL-3.0-or-later", "LGPL-2.1-only", "LGPL-2.1-or-later", "LGPL-3.0-only",
        "LGPL-3.0-or-later", "AGPL-3.0-only", "AGPL-3.0-or-later", "MPL-2.0", "Zlib"}};
    return std::find(admitted.begin(), admitted.end(), spdx) != admitted.end();
}

void SegmentationTensorSpec::validate() const {
    require_name(name);
    enum_name(dtype, dtype_names);
    enum_name(layout, layout_names);
    if (channels > channel_limit || (layout == Layout::HW && channels > 1) ||
        min_height < 1 || min_height > max_height || max_height > dimension_limit ||
        min_width < 1 || min_width > max_width || max_width > dimension_limit ||
        divisible_by < 1 || divisible_by > dimension_limit ||
        (min_height - 1) / divisible_by == max_height / divisible_by ||
        (min_width - 1) / divisible_by == max_width / divisible_by)
        throw std::invalid_argument("Invalid segmentation tensor axes or divisibility");
}

SegmentationTensor SegmentationTensor::float32(std::string name, Layout layout,
    std::vector<std::int64_t> shape, std::vector<float> data) {
    return {std::move(name), DType::Float32, layout, std::move(shape), std::move(data)};
}

SegmentationTensor SegmentationTensor::uint32(std::string name, Layout layout,
    std::vector<std::int64_t> shape, std::vector<std::uint32_t> data) {
    return {std::move(name), DType::UInt32, layout, std::move(shape), std::move(data)};
}

SegmentationTensor SegmentationTensor::int32(std::string name, Layout layout,
    std::vector<std::int64_t> shape, std::vector<std::int32_t> data) {
    return {std::move(name), DType::Int32, layout, std::move(shape), std::move(data)};
}

std::size_t SegmentationTensor::element_count() const {
    if (shape.empty())
        throw std::invalid_argument("Empty segmentation tensor shape");
    std::size_t count = 1;
    for (auto size : shape) {
        if (size <= 0 || static_cast<std::uint64_t>(size) > std::numeric_limits<std::size_t>::max() / count)
            throw std::invalid_argument("Invalid segmentation tensor element count");
        count *= static_cast<std::size_t>(size);
    }
    return count;
}

std::size_t SegmentationTensor::payload_bytes() const {
    return name.capacity() + shape.capacity() * sizeof(std::int64_t) +
        std::visit([](const auto& values) {
            return values.capacity() * sizeof(typename std::decay_t<decltype(values)>::value_type);
        }, storage);
}

std::uint32_t SegmentationTensor::channel_count() const {
    const auto channels = dimensions(*this).channels;
    if (channels < 1 || channels > channel_limit)
        throw std::invalid_argument("Invalid segmentation tensor channel count");
    return static_cast<std::uint32_t>(channels);
}

void SegmentationTensor::validate(bool require_finite) const {
    require_name(name);
    static_cast<void>(channel_count());
    if (storage.valueless_by_exception() || storage.index() != static_cast<std::size_t>(dtype) ||
        element_count() != std::visit([](const auto& values) { return values.size(); }, storage))
        throw std::invalid_argument("Segmentation tensor storage differs from dtype or shape");
    if (require_finite)
        require_finite_values(*this, nullptr);
}

bool SegmentationTensor::matches_spec(const SegmentationTensorSpec& spec, std::int64_t height,
                                      std::int64_t width, std::uint32_t input_channels) const {
    try {
        spec.validate();
        validate(false);
        const auto d = dimensions(*this);
        return name == spec.name && dtype == spec.dtype && layout == spec.layout &&
               d.height == height && d.width == width && fits(spec, d, input_channels);
    } catch (const std::invalid_argument&) {
        return false;
    }
}

std::string SegmentationTensor::sha256() const {
    validate(false);
    Sha256 hash;
    label_hash_text(hash, "qpx.segmentation-tensor/1");
    label_hash_text(hash, name);
    hash.integer(static_cast<std::uint64_t>(dtype));
    hash.integer(static_cast<std::uint64_t>(layout));
    hash.integer(shape.size());
    for (auto size : shape)
        hash.integer(static_cast<std::uint64_t>(size));
    std::visit([&](const auto& values) {
        using T = typename std::decay_t<decltype(values)>::value_type;
        for (auto value : values) {
            if constexpr (std::is_same_v<T, float>) {
                std::uint32_t bits;
                std::memcpy(&bits, &value, sizeof(bits));
                hash.integer(bits);
            } else if constexpr (std::is_same_v<T, double>)
                label_hash_real(hash, value);
            else
                hash.integer(static_cast<std::uint64_t>(value));
        }
    }, storage);
    return hash.finish();
}

const std::vector<float>& SegmentationTensor::as_float32() const {
    const auto* values = std::get_if<std::vector<float>>(&storage);
    if (dtype != DType::Float32 || !values)
        throw std::invalid_argument("Expected Float32 segmentation tensor");
    return *values;
}

const std::vector<std::uint32_t>& SegmentationTensor::as_uint32() const {
    const auto* values = std::get_if<std::vector<std::uint32_t>>(&storage);
    if (dtype != DType::UInt32 || !values)
        throw std::invalid_argument("Expected UInt32 segmentation tensor");
    return *values;
}

void SegmentationNormalization::validate() const {
    enum_name(kind, normalization_names);
    if (!(low_percentile >= 0.0 && high_percentile <= 100.0 && low_percentile < high_percentile) ||
        !positive(epsilon) || !std::isfinite(scale) || !std::isfinite(offset))
        throw std::invalid_argument("Invalid segmentation normalization parameters");
}

void SegmentationChannelSpec::validate() const {
    if (!min_channels || min_channels > max_channels || max_channels > channel_limit ||
        (!channel_names.empty() && (channel_names.size() < min_channels || channel_names.size() > max_channels)))
        throw std::invalid_argument("Invalid segmentation channel contract");
    for (const auto& name : channel_names)
        require_name(name);
}

void SegmentationPixelSizeSpec::validate() const {
    for (const auto& value : {expected_um, min_um, max_um})
        if (value && !positive(*value))
            throw std::invalid_argument("Segmentation pixel sizes must be positive and finite");
    if (!unit_interval(relative_tolerance) || (min_um && max_um && *min_um > *max_um) ||
        (expected_um && ((min_um && *expected_um < *min_um) || (max_um && *expected_um > *max_um))))
        throw std::invalid_argument("Invalid segmentation pixel size contract");
}

void SegmentationPixelSizeSpec::validate_calibration(std::optional<double> w, std::optional<double> h) const {
    validate();
    if (!w && !h && !required && !expected_um && !min_um && !max_um)
        return;
    if (!w || !h || !positive(*w) || !positive(*h))
        throw std::invalid_argument("Segmentation model requires paired positive XY calibration");
    if (require_isotropic && std::abs(*w - *h) > relative_tolerance * std::max(*w, *h))
        throw std::invalid_argument("Segmentation model requires isotropic XY calibration");
    for (const auto size : {*w, *h})
        if ((min_um && size < *min_um) || (max_um && size > *max_um) ||
            (expected_um && std::abs(size - *expected_um) > relative_tolerance * *expected_um))
            throw std::invalid_argument("Image calibration differs from the segmentation model contract");
}

void StarDistPostProcessOptions::validate() const {
    require_regions(max_regions);
    if (!unit_interval(prob_threshold) || !unit_interval(nms_iou_threshold) || !positive(ray_scale) ||
        !min_area_pixels || min_area_pixels > UINT32_MAX || !max_candidates || max_candidates > UINT32_MAX)
        throw std::invalid_argument("Invalid StarDist post-processing options");
}

void CellposePostProcessOptions::validate() const {
    require_regions(max_regions);
    if (!std::isfinite(cellprob_threshold) || !n_iter || n_iter > 10000 || !positive(step_size) ||
        !(std::isfinite(convergence_radius) && convergence_radius >= 0.0) ||
        !(std::isfinite(flow_error_threshold) && flow_error_threshold >= 0.0) ||
        !min_area_pixels || min_area_pixels > UINT32_MAX)
        throw std::invalid_argument("Invalid Cellpose post-processing options");
}

void SegmentationModelManifest::validate() const {
    if (schema != "qpx.segmentation-model-manifest/1")
        throw std::invalid_argument("Unsupported segmentation model manifest schema");
    require_name(model_id);
    require_name(version);
    require_name(provider_id);
    detail::bounded_utf8(license_notice, 8192);
    if (material_category != SegmentationMaterialCategory::AdmittedOpen ||
        !is_admitted_open_license_spdx(license_spdx))
        throw std::invalid_argument("Segmentation model material must have an admitted open SPDX license");
    if (!is_sha256(weights_sha256))
        throw std::invalid_argument("Segmentation model requires an exact lowercase weights SHA-256");
    detail::bounded_utf8(weights_path, 32768);
    switch (weights_kind) {
    case SegmentationWeightsKind::File:
        if (weights_path.empty() || !weights_max_bytes || weights_max_bytes > weights_limit)
            throw std::invalid_argument("Invalid file-backed segmentation weights contract");
        break;
    case SegmentationWeightsKind::Synthetic:
        if (!weights_path.empty())
            throw std::invalid_argument("Synthetic segmentation weights cannot have a file path");
        break;
    default:
        throw std::invalid_argument("Unknown segmentation weights kind");
    }
    channels.validate();
    pixel_size.validate();
    normalization.validate();
    stardist_defaults.validate();
    cellpose_defaults.validate();
    input.validate();
    if (input.dtype != DType::Float32 ||
        (input.channels && (input.channels < channels.min_channels || input.channels > channels.max_channels)) ||
        (input.layout == Layout::HW && !input.channels && channels.max_channels != 1))
        throw std::invalid_argument("Invalid segmentation model input dtype or channels");
    if (outputs.empty() || outputs.size() > 128)
        throw std::invalid_argument("Invalid segmentation model output count");
    std::set<std::string_view> names;
    auto min_height = input.min_height, max_height = input.max_height;
    auto min_width = input.min_width, max_width = input.max_width;
    auto divisor = input.divisible_by;
    for (const auto& spec : outputs) {
        spec.validate();
        if (!names.insert(spec.name).second)
            throw std::invalid_argument("Duplicate segmentation output tensor name");
        if (spec.layout == Layout::HW && !spec.channels &&
            (input.channels ? input.channels : channels.max_channels) != 1)
            throw std::invalid_argument("An HW output matching input channels requires single-channel input");
        min_height = std::max(min_height, spec.min_height);
        max_height = std::min(max_height, spec.max_height);
        min_width = std::max(min_width, spec.min_width);
        max_width = std::min(max_width, spec.max_width);
        const auto factor = spec.divisible_by / std::gcd(divisor, spec.divisible_by);
        if (divisor > dimension_limit / factor)
            throw std::invalid_argument("Segmentation tensor divisibility constraints share no crop");
        divisor *= factor;
    }
    const auto first_height = ((min_height - 1) / divisor + 1) * divisor;
    const auto first_width = ((min_width - 1) / divisor + 1) * divisor;
    if (first_height > max_height || first_width > max_width)
        throw std::invalid_argument("Segmentation tensor spatial constraints share no crop");
    detail::label_pixels(first_width, first_height);
    const auto require_output = [&](const char* name, std::uint32_t count) {
        const auto& spec = output_spec(*this, name);
        if (spec.dtype != DType::Float32 || spec.channels != count)
            throw std::invalid_argument(std::string("Invalid segmentation output contract: ") + name);
    };
    switch (architecture) {
    case Architecture::InstanSeg: {
        const auto& spec = output_spec(*this, "labels");
        if (spec.channels != 1 || (spec.dtype != DType::Float32 && spec.dtype != DType::UInt32 &&
                                   spec.dtype != DType::Int32))
            throw std::invalid_argument("Invalid InstanSeg label tensor contract");
        break;
    }
    case Architecture::StarDist2D: {
        require_output("prob", 1);
        const auto& spec = output_spec(*this, "dist");
        if (spec.dtype != DType::Float32 || spec.channels < 3)
            throw std::invalid_argument("StarDist requires at least three Float32 rays");
        break;
    }
    case Architecture::Cellpose2D:
        require_output("flows", 2);
        require_output("cellprob", 1);
        break;
    default:
        throw std::invalid_argument("Unknown segmentation model architecture");
    }
}

void SegmentationModelManifest::validate_input_shape(std::int64_t height, std::int64_t width,
                                                     std::uint32_t input_channels) const {
    input.validate();
    if (input_channels < channels.min_channels || input_channels > channels.max_channels ||
        !fits(input, {height, width, input_channels}, input_channels))
        throw std::invalid_argument("Raw crop shape differs from the segmentation model input contract");
    detail::label_pixels(width, height);
    for (const auto& output : outputs) {
        output.validate();
        if (!fits(output, {height, width, output.channels ? output.channels : input_channels}, input_channels))
            throw std::invalid_argument("Crop shape differs from the segmentation model output contract");
    }
}

std::string SegmentationModelManifest::to_json() const {
    validate();
    auto output = Json::array();
    for (const auto& spec : outputs)
        output.push_back(spec_json(spec));
    return Json{{"schema", schema}, {"model_id", model_id}, {"version", version},
        {"architecture", enum_name(architecture, architecture_names)}, {"provider_id", provider_id},
        {"material_category", enum_name(material_category, material_names)},
        {"license_spdx", license_spdx}, {"license_notice", license_notice},
        {"weights_kind", enum_name(weights_kind, weights_names)}, {"weights_path", weights_path},
        {"weights_sha256", weights_sha256}, {"weights_max_bytes", weights_max_bytes},
        {"channels", {{"min_channels", channels.min_channels}, {"max_channels", channels.max_channels},
                      {"channel_names", channels.channel_names}, {"requires_finite", channels.requires_finite}}},
        {"pixel_size", {{"required", pixel_size.required}, {"expected_um", optional_real(pixel_size.expected_um)},
                        {"min_um", optional_real(pixel_size.min_um)}, {"max_um", optional_real(pixel_size.max_um)},
                        {"relative_tolerance", pixel_size.relative_tolerance},
                        {"require_isotropic", pixel_size.require_isotropic}}},
        {"require_rectangular_roi", require_rectangular_roi}, {"input", spec_json(input)},
        {"outputs", std::move(output)},
        {"normalization", {{"kind", enum_name(normalization.kind, normalization_names)},
                           {"low_percentile", normalization.low_percentile},
                           {"high_percentile", normalization.high_percentile}, {"epsilon", normalization.epsilon},
                           {"clip", normalization.clip}, {"per_channel", normalization.per_channel},
                           {"scale", normalization.scale}, {"offset", normalization.offset}}},
        {"stardist_defaults", star_json(stardist_defaults)}, {"cellpose_defaults", cell_json(cellpose_defaults)}}.dump();
}

SegmentationModelManifest SegmentationModelManifest::from_json(const std::string& text) {
    try {
        detail::StrictJson sax("segmentation model manifest");
        if (!Json::sax_parse(text, &sax))
            throw std::invalid_argument("Invalid segmentation model manifest JSON");
        const auto j = Json::parse(text);
        require_keys(j, {"schema", "model_id", "version", "architecture", "provider_id", "material_category",
                         "license_spdx", "license_notice", "weights_kind", "weights_path", "weights_sha256",
                         "weights_max_bytes", "channels", "pixel_size", "require_rectangular_roi", "input",
                         "outputs", "normalization", "stardist_defaults", "cellpose_defaults"});
        SegmentationModelManifest m;
        m.schema = j.at("schema").get<std::string>();
        m.model_id = j.at("model_id").get<std::string>();
        m.version = j.at("version").get<std::string>();
        m.architecture = parse_enum<Architecture>(j.at("architecture"), architecture_names);
        m.provider_id = j.at("provider_id").get<std::string>();
        m.material_category = parse_enum<SegmentationMaterialCategory>(j.at("material_category"), material_names);
        m.license_spdx = j.at("license_spdx").get<std::string>();
        m.license_notice = j.at("license_notice").get<std::string>();
        m.weights_kind = parse_enum<SegmentationWeightsKind>(j.at("weights_kind"), weights_names);
        m.weights_path = j.at("weights_path").get<std::string>();
        m.weights_sha256 = j.at("weights_sha256").get<std::string>();
        m.weights_max_bytes = read_unsigned(j.at("weights_max_bytes"), UINT64_MAX);
        const auto& c = j.at("channels");
        require_keys(c, {"min_channels", "max_channels", "channel_names", "requires_finite"});
        m.channels = {static_cast<std::uint32_t>(read_unsigned(c.at("min_channels"), channel_limit)),
                      static_cast<std::uint32_t>(read_unsigned(c.at("max_channels"), channel_limit)),
                      c.at("channel_names").get<std::vector<std::string>>(), c.at("requires_finite").get<bool>()};
        const auto& p = j.at("pixel_size");
        require_keys(p, {"required", "expected_um", "min_um", "max_um", "relative_tolerance", "require_isotropic"});
        m.pixel_size = {p.at("required").get<bool>(), read_optional_real(p.at("expected_um")),
                        read_optional_real(p.at("min_um")), read_optional_real(p.at("max_um")),
                        read_real(p.at("relative_tolerance")), p.at("require_isotropic").get<bool>()};
        m.require_rectangular_roi = j.at("require_rectangular_roi").get<bool>();
        m.input = read_spec(j.at("input"));
        const auto& out = j.at("outputs");
        if (!out.is_array() || out.size() > 128)
            throw std::invalid_argument("Invalid segmentation model output array");
        for (const auto& s : out)
            m.outputs.push_back(read_spec(s));
        const auto& n = j.at("normalization");
        require_keys(n, {"kind", "low_percentile", "high_percentile", "epsilon", "clip", "per_channel",
                         "scale", "offset"});
        m.normalization = {parse_enum<Normalization>(n.at("kind"), normalization_names),
                           read_real(n.at("low_percentile")), read_real(n.at("high_percentile")),
                           read_real(n.at("epsilon")), n.at("clip").get<bool>(), n.at("per_channel").get<bool>(),
                           read_real(n.at("scale")), read_real(n.at("offset"))};
        m.stardist_defaults = read_star(j.at("stardist_defaults"));
        m.cellpose_defaults = read_cell(j.at("cellpose_defaults"));
        m.validate();
        return m;
    } catch (const Json::exception& e) {
        throw std::invalid_argument(std::string("Invalid segmentation model manifest: ") + e.what());
    }
}

SegmentationModelManifest detail::read_segmentation_model_manifest(const WorkflowInput& source,
                                                                  const std::atomic<bool>* cancelled) {
    const auto snapshot = read_workflow_input(source, cancelled);
    if (hash_bytes(snapshot) != source.sha256())
        throw WorkflowInputChanged("Segmentation manifest bytes changed while being read");
    auto manifest = SegmentationModelManifest::from_json(snapshot);
    source.verify(false, cancelled);
    return manifest;
}

SegmentationModelManifest SegmentationModelManifest::load_file(const std::string& path,
    std::size_t max_bytes, const std::atomic<bool>* cancelled) {
    return detail::read_segmentation_model_manifest(detail::WorkflowInput(path, max_bytes, false, cancelled), cancelled);
}

std::string SegmentationModelManifest::sha256() const { return hash_bytes(to_json()); }

SegmentationModelManifest instanseg_single_channel_nuclei_manifest(std::string weights_path) {
    SegmentationModelManifest m;
    m.model_id = detail::instanseg_profile;
    m.version = "0.1.0";
    m.provider_id = torch_provider_id;
    m.license_spdx = "Apache-2.0";
    m.license_notice = "InstanSeg single_channel_nuclei, instanseg_models_v0.1.2 release, Apache License 2.0";
    m.weights_path = std::move(weights_path);
    m.weights_sha256 = detail::instanseg_weights_sha256;
    m.weights_max_bytes = 15783485;
    m.pixel_size.required = true;
    m.pixel_size.expected_um = 0.5;
    m.pixel_size.relative_tolerance = 0.0;
    m.input = {"input", DType::Float32, Layout::NCHW, 1, 32, 256, 32, 256, 1};
    m.outputs = {{"labels", DType::Float32, Layout::NCHW, 1, 32, 256, 32, 256, 1}};
    m.normalization.kind = Normalization::PercentileClip;
    m.validate();
    return m;
}

SegmentationTensor prepare_segmentation_input_tensor(const RawPixelBuffer& pixels,
    const SegmentationModelManifest& m, std::size_t work_bytes, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    m.validate();
    m.validate_input_shape(pixels.height(), pixels.width(), pixels.channels());
    detail::require_raw_lattice(pixels);
    const auto n = detail::label_pixels(pixels.width(), pixels.height());
    const auto channels = static_cast<std::size_t>(pixels.channels());
    std::size_t used = sizeof(SegmentationTensor) + m.input.name.size() + 4 * sizeof(std::int64_t);
    label_charge(used, n, channels * sizeof(float), work_bytes);
    std::vector<float> values(n * channels);
    std::visit([&](const auto& raw) {
        using T = typename std::decay_t<decltype(raw)>::value_type;
        for (std::size_t i = 0; i < n; ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            if (!pixels.valid()[i])
                throw std::invalid_argument("Segmentation input contains an invalid raw pixel");
            for (std::size_t c = 0; c < channels; ++c) {
                const auto sample = raw[i * channels + c];
                const auto value = [&] {
                    if constexpr (std::is_same_v<T, double>)
                        return to_float(sample);
                    else
                        return static_cast<float>(sample);
                }();
                if (m.channels.requires_finite && !std::isfinite(value))
                    throw std::invalid_argument("Segmentation input requires finite raw samples");
                values[offset(m.input.layout, n, channels, i, c)] = value;
            }
        }
    }, pixels.storage());
    normalize(values, m.input.layout, n, channels, m.normalization, used, work_bytes, cancelled);
    workflow_checkpoint(cancelled);
    return SegmentationTensor::float32(m.input.name, m.input.layout,
        tensor_shape(m.input.layout, {pixels.height(), pixels.width(), pixels.channels()}), std::move(values));
}

namespace {
constexpr double two_pi = 6.283185307179586476925286766559;
constexpr float synthetic_foreground = 0.35f;
constexpr char synthetic_version[] = "1";

std::string check_provider(const SegmentationModelManifest& m, const SegmentationModelProvider& provider) {
    if (provider.provider_id() != m.provider_id || !provider.supports_architecture(m.architecture))
        throw std::invalid_argument("Segmentation provider does not match the declared ID and architecture");
    auto version = provider.provider_version();
    require_name(version);
    return version;
}

template <class T>
SegmentationTensor output_tensor(const SegmentationTensorSpec& spec, TensorDimensions input,
                                 std::vector<T> values) {
    input.channels = spec.channels;
    return {spec.name, spec.dtype, spec.layout, tensor_shape(spec.layout, input), std::move(values)};
}

template <class T>
std::vector<T> convert_synthetic_labels(const std::vector<std::uint32_t>& labels,
                                        const std::atomic<bool>* cancelled) {
    std::vector<T> converted(labels.size());
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        converted[i] = static_cast<T>(labels[i]);
    }
    return converted;
}

// The seed scan, neighbor order and member traversal are fixed in the authored
// procedural providers. Each component is complete when the visitor is called.
template <class Brightness, class Visit>
void synthetic_components(std::size_t width, std::size_t height, const Brightness& brightness,
                          std::vector<std::uint32_t>& labels, const Visit& visit,
                          const std::atomic<bool>* cancelled) {
    const auto n = width * height;
    std::vector<std::uint32_t> queue;
    queue.reserve(n);
    std::uint32_t next = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        if (labels[i] || brightness(i) <= synthetic_foreground)
            continue;
        ++next;
        queue.clear();
        const auto push = [&](std::size_t at) {
            if (!labels[at] && brightness(at) > synthetic_foreground) {
                labels[at] = next;
                queue.push_back(static_cast<std::uint32_t>(at));
            }
        };
        push(i);
        for (std::size_t j = 0; j < queue.size(); ++j) {
            if (!(j & 4095u))
                workflow_checkpoint(cancelled);
            const auto at = static_cast<std::size_t>(queue[j]);
            const auto x = at % width, y = at / width;
            if (x) push(at - 1);
            if (x + 1 < width) push(at + 1);
            if (y) push(at - width);
            if (y + 1 < height) push(at + width);
        }
        visit(queue, next);
    }
}

class SyntheticProvider final : public SegmentationModelProvider {
  public:
    SyntheticProvider(std::string id, Architecture architecture)
        : id_(std::move(id)), architecture_(architecture) { require_name(id_); }

    std::string provider_id() const override { return id_; }
    std::string provider_version() const override { return synthetic_version; }
    bool supports_architecture(Architecture a) const override { return a == architecture_; }

    std::string runtime_sha256(const SegmentationModelManifest& m,
                               const std::atomic<bool>* cancelled) const override {
        workflow_checkpoint(cancelled);
        require_manifest(m);
        Sha256 hash;
        label_hash_text(hash, "qpx.synthetic-segmentation-provider/1");
        label_hash_text(hash, id_);
        label_hash_text(hash, synthetic_version);
        hash.integer(static_cast<std::uint64_t>(architecture_));
        return hash.finish();
    }

    SegmentationTensorMap infer(const SegmentationModelManifest& m, const SegmentationTensor& input,
                                std::size_t work_bytes, const std::atomic<bool>* cancelled) const override {
        workflow_checkpoint(cancelled);
        require_manifest(m);
        const auto d = dimensions(input);
        const auto channels = input.channel_count();
        m.validate_input_shape(d.height, d.width, channels);
        if (!input.matches_spec(m.input, d.height, d.width, channels))
            throw std::invalid_argument("Synthetic segmentation provider received the wrong input tensor");
        const auto w = static_cast<std::size_t>(d.width), h = static_cast<std::size_t>(d.height);
        const auto n = w * h;
        const auto& data = input.as_float32();
        const auto brightness = [&](std::size_t i) {
            const auto value = data[offset(input.layout, n, channels, i, 0)];
            return std::isfinite(value) ? value : 0.0f;
        };
        std::size_t used = 2048;
        SegmentationTensorMap result;
        if (architecture_ == Architecture::StarDist2D) {
            const auto& prob = output_spec(m, "prob");
            const auto& dist = output_spec(m, "dist");
            const auto rays = static_cast<std::size_t>(dist.channels);
            label_charge(used, n, (rays + 1) * sizeof(float), work_bytes);
            label_charge(used, rays, sizeof(std::array<double, 2>), work_bytes);
            std::vector<float> probabilities(n), distances(n * rays);
            std::vector<std::array<double, 2>> directions(rays);
            for (std::size_t k = 0; k < rays; ++k) {
                const auto angle = two_pi * static_cast<double>(k) / static_cast<double>(rays);
                directions[k] = {std::cos(angle), std::sin(angle)};
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (!(i & 4095u))
                    workflow_checkpoint(cancelled);
                const auto peak = brightness(i);
                if (peak <= 0.45f)
                    continue;
                const auto x = i % w, y = i / w;
                bool local = true;
                for (auto ny = y ? y - 1 : 0; local && ny <= std::min(y + 1, h - 1); ++ny) {
                    for (auto nx = x ? x - 1 : 0; nx <= std::min(x + 1, w - 1); ++nx) {
                        const auto neighbor = ny * w + nx;
                        const auto value = brightness(neighbor);
                        if (value > peak || (value == peak && neighbor < i)) {
                            local = false;
                            break;
                        }
                    }
                }
                if (!local)
                    continue;
                probabilities[i] = std::min(peak, 1.0f);
                for (std::size_t k = 0; k < rays; ++k) {
                    if (!(k & 63u))
                        workflow_checkpoint(cancelled);
                    for (std::size_t step = 1;; ++step) {
                        if (!(step & 4095u))
                            workflow_checkpoint(cancelled);
                        const auto radius = 0.5 * static_cast<double>(step);
                        const auto rx = std::floor(static_cast<double>(x) + directions[k][0] * radius + 0.5);
                        const auto ry = std::floor(static_cast<double>(y) + directions[k][1] * radius + 0.5);
                        if (rx < 0.0 || ry < 0.0 || rx >= static_cast<double>(w) || ry >= static_cast<double>(h) ||
                            brightness(static_cast<std::size_t>(ry) * w + static_cast<std::size_t>(rx)) <=
                                synthetic_foreground) {
                            distances[offset(dist.layout, n, rays, i, k)] = static_cast<float>(radius);
                            break;
                        }
                    }
                }
            }
            result.emplace(prob.name, output_tensor(prob, d, std::move(probabilities)));
            result.emplace(dist.name, output_tensor(dist, d, std::move(distances)));
        } else if (architecture_ == Architecture::Cellpose2D) {
            const auto& flows = output_spec(m, "flows");
            const auto& cellprob = output_spec(m, "cellprob");
            label_charge(used, n, 3 * sizeof(float) + 2 * sizeof(std::uint32_t), work_bytes);
            std::vector<std::uint32_t> labels(n);
            std::vector<float> flow(n * 2), probabilities(n, -4.0f);
            synthetic_components(w, h, brightness, labels, [&](const auto& members, std::uint32_t) {
                double sum_x = 0.0, sum_y = 0.0, total = 0.0;
                for (std::size_t j = 0; j < members.size(); ++j) {
                    if (!(j & 4095u))
                        workflow_checkpoint(cancelled);
                    const auto i = members[j];
                    const double weight = brightness(i);
                    total += weight;
                    sum_x += weight * static_cast<double>(i % w);
                    sum_y += weight * static_cast<double>(i / w);
                }
                const auto cx = sum_x / total, cy = sum_y / total;
                for (std::size_t j = 0; j < members.size(); ++j) {
                    if (!(j & 4095u))
                        workflow_checkpoint(cancelled);
                    const auto i = members[j];
                    const auto dy = cy - static_cast<double>(i / w), dx = cx - static_cast<double>(i % w);
                    const auto length = std::max(1.0, std::hypot(dy, dx));
                    flow[offset(flows.layout, n, 2, i, 0)] = static_cast<float>(dy / length);
                    flow[offset(flows.layout, n, 2, i, 1)] = static_cast<float>(dx / length);
                    probabilities[i] = 4.0f;
                }
            }, cancelled);
            result.emplace(flows.name, output_tensor(flows, d, std::move(flow)));
            result.emplace(cellprob.name, output_tensor(cellprob, d, std::move(probabilities)));
        } else {
            const auto& spec = output_spec(m, "labels");
            label_charge(used, n, 2 * sizeof(std::uint32_t), work_bytes);
            std::vector<std::uint32_t> labels(n);
            synthetic_components(w, h, brightness, labels, [&](const auto&, std::uint32_t code) {
                if ((spec.dtype == DType::Float32 && code > 16777216u) ||
                    (spec.dtype == DType::Int32 && code > static_cast<std::uint32_t>(INT32_MAX)))
                    throw WorkflowCaptureLimit("Synthetic labels exceed the exact output dtype");
            }, cancelled);
            if (spec.dtype == DType::Float32)
                result.emplace(spec.name, output_tensor(spec, d, convert_synthetic_labels<float>(labels, cancelled)));
            else if (spec.dtype == DType::Int32)
                result.emplace(spec.name, output_tensor(spec, d,
                    convert_synthetic_labels<std::int32_t>(labels, cancelled)));
            else
                result.emplace(spec.name, output_tensor(spec, d, std::move(labels)));
        }
        workflow_checkpoint(cancelled);
        return result;
    }

  private:
    void require_manifest(const SegmentationModelManifest& m) const {
        m.validate();
        check_provider(m, *this);
        if (m.weights_kind != SegmentationWeightsKind::Synthetic ||
            m.outputs.size() != (architecture_ == Architecture::InstanSeg ? 1u : 2u))
            throw std::invalid_argument("Procedural segmentation requires synthetic weights and only its declared heads");
    }
    std::string id_;
    Architecture architecture_;
};

SegmentationModelManifest synthetic_manifest(std::string model, std::string provider, Architecture architecture) {
    SegmentationModelManifest m;
    m.model_id = std::move(model);
    m.provider_id = std::move(provider);
    m.version = synthetic_version;
    m.architecture = architecture;
    m.license_spdx = "CC0-1.0";
    m.license_notice = "Authored procedural segmentation fixture metadata";
    m.weights_kind = SegmentationWeightsKind::Synthetic;
    m.weights_sha256 = hash_bytes("qpx.synthetic-segmentation-weights/1/" +
                                  std::string(segmentation_model_architecture_name(architecture)));
    m.weights_max_bytes = 0;
    m.input = {"input", DType::Float32, Layout::NCHW, 1};
    m.normalization.kind = Normalization::MinMax;
    return m;
}

#ifdef QUPATHXX_HAS_INSTANSEG
class LibTorchInstanSegProvider final : public SegmentationModelProvider {
  public:
    std::string provider_id() const override { return torch_provider_id; }
    std::string provider_version() const override { return "1"; }
    bool supports_architecture(Architecture a) const override { return a == Architecture::InstanSeg; }
    std::string runtime_sha256(const SegmentationModelManifest& m,
                               const std::atomic<bool>* cancelled) const override {
        require_manifest(m);
        return detail::instanseg_runtime_sha256(cancelled);
    }
    SegmentationTensorMap infer(const SegmentationModelManifest& m, const SegmentationTensor& input,
                                std::size_t work_bytes, const std::atomic<bool>* cancelled) const override {
        workflow_checkpoint(cancelled);
        require_manifest(m);
        const auto d = dimensions(input);
        if (!input.matches_spec(m.input, d.height, d.width, 1))
            throw std::invalid_argument("LibTorch InstanSeg input differs from the admitted profile");
        require_finite_values(input, cancelled);
        const auto weights = detail::capture_segmentation_model_weights(m, cancelled);
        std::size_t used = 2048;
        label_charge(used, static_cast<std::size_t>(weights->bytes()), 2, work_bytes);
        label_charge(used, input.element_count(), 2 * sizeof(float), work_bytes);
        const auto snapshot = detail::read_workflow_input(*weights, cancelled);
        if (hash_bytes(snapshot) != m.weights_sha256)
            throw WorkflowInputChanged("InstanSeg weights changed before inference");
        std::istringstream stream(snapshot, std::ios::in | std::ios::binary);
        auto values = input.as_float32();
        auto result = detail::instanseg_torch_forward(stream, values, d.width, d.height);
        weights->verify(false, cancelled);
        const auto& spec = m.outputs.front();
        SegmentationTensorMap outputs;
        outputs.emplace(spec.name, output_tensor(spec, d, std::move(result)));
        return outputs;
    }

  private:
    static void require_manifest(const SegmentationModelManifest& m) {
        if (m.to_json() != instanseg_single_channel_nuclei_manifest(m.weights_path).to_json())
            throw std::invalid_argument("LibTorch InstanSeg requires the exact admitted single-channel nuclei profile");
    }
};
#endif
} // namespace

void SegmentationModelRegistry::register_provider(std::shared_ptr<const SegmentationModelProvider> provider) {
    if (!provider)
        throw std::invalid_argument("Cannot register an empty segmentation provider");
    auto id = provider->provider_id();
    require_name(id);
    require_name(provider->provider_version());
    auto registered = std::make_shared<const ProviderRegistration>(ProviderRegistration{std::move(provider)});
    std::lock_guard<std::mutex> lock(mutex_);
    if (!providers_.emplace(std::move(id), registered).second)
        throw std::invalid_argument("Segmentation provider already registered");
}

bool SegmentationModelRegistry::unregister_provider(const std::string& id) {
    decltype(providers_)::node_type removed;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        removed = providers_.extract(id);
    }
    return !removed.empty();
}

std::shared_ptr<const SegmentationModelProvider> SegmentationModelRegistry::find_provider(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = providers_.find(id);
    return found == providers_.end() ? nullptr : found->second->provider;
}

std::vector<std::string> SegmentationModelRegistry::provider_ids() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> ids;
    ids.reserve(providers_.size());
    for (const auto& entry : providers_)
        ids.push_back(entry.first);
    return ids;
}

void SegmentationModelRegistry::register_manifest(SegmentationModelManifest manifest) {
    manifest.validate();
    auto owned = std::make_shared<const SegmentationModelManifest>(std::move(manifest));
    std::lock_guard<std::mutex> lock(mutex_);
    if (!manifests_.emplace(owned->model_id, owned).second)
        throw std::invalid_argument("Segmentation model manifest already registered");
}

bool SegmentationModelRegistry::unregister_manifest(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return manifests_.erase(id) != 0;
}

std::shared_ptr<const SegmentationModelManifest> SegmentationModelRegistry::find_manifest(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = manifests_.find(id);
    return found == manifests_.end() ? nullptr : found->second;
}

std::vector<std::string> SegmentationModelRegistry::manifest_ids() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> ids;
    ids.reserve(manifests_.size());
    for (const auto& entry : manifests_)
        ids.push_back(entry.first);
    return ids;
}

SegmentationModelRegistry& SegmentationModelRegistry::global() {
    static SegmentationModelRegistry registry;
#ifdef QUPATHXX_HAS_INSTANSEG
    [[maybe_unused]] static const bool initialized = [&] {
        registry.register_provider(std::make_shared<const LibTorchInstanSegProvider>());
        return true;
    }();
#endif
    return registry;
}

ScopedSegmentationModelRegistration::ScopedSegmentationModelRegistration(
    std::shared_ptr<const SegmentationModelProvider> provider, std::optional<SegmentationModelManifest> manifest,
    SegmentationModelRegistry& registry)
    : registry_(registry) {
    if (!provider && !manifest)
        throw std::invalid_argument("Empty scoped segmentation registration");
    if (provider) {
        provider_id_ = provider->provider_id();
        require_name(provider_id_);
        require_name(provider->provider_version());
        provider_ = std::make_shared<const SegmentationModelRegistry::ProviderRegistration>(
            SegmentationModelRegistry::ProviderRegistration{std::move(provider)});
    }
    if (manifest) {
        manifest->validate();
        model_id_ = manifest->model_id;
        manifest_ = std::make_shared<const SegmentationModelManifest>(std::move(*manifest));
    }
    std::lock_guard<std::mutex> lock(registry_.mutex_);
    if ((provider_ && registry_.providers_.count(provider_id_)) ||
        (manifest_ && registry_.manifests_.count(model_id_)))
        throw std::invalid_argument("Scoped segmentation registration ID already registered");
    if (provider_)
        registry_.providers_.emplace(provider_id_, provider_);
    try {
        if (manifest_)
            registry_.manifests_.emplace(model_id_, manifest_);
    } catch (...) {
        if (provider_)
            registry_.providers_.erase(provider_id_);
        throw;
    }
}

ScopedSegmentationModelRegistration::ScopedSegmentationModelRegistration(
    SegmentationModelManifest manifest, SegmentationModelRegistry& registry)
    : ScopedSegmentationModelRegistration(nullptr, std::move(manifest), registry) {}

ScopedSegmentationModelRegistration::~ScopedSegmentationModelRegistration() {
    std::lock_guard<std::mutex> lock(registry_.mutex_);
    const auto provider = registry_.providers_.find(provider_id_);
    if (provider != registry_.providers_.end() && provider->second == provider_)
        registry_.providers_.erase(provider);
    const auto manifest = registry_.manifests_.find(model_id_);
    if (manifest != registry_.manifests_.end() && manifest->second == manifest_)
        registry_.manifests_.erase(manifest);
}

std::shared_ptr<const SegmentationModelProvider> make_synthetic_stardist_provider(std::string id) {
    return std::make_shared<const SyntheticProvider>(std::move(id), Architecture::StarDist2D);
}

std::shared_ptr<const SegmentationModelProvider> make_synthetic_cellpose_provider(std::string id) {
    return std::make_shared<const SyntheticProvider>(std::move(id), Architecture::Cellpose2D);
}

std::shared_ptr<const SegmentationModelProvider> make_synthetic_instanseg_provider(std::string id) {
    return std::make_shared<const SyntheticProvider>(std::move(id), Architecture::InstanSeg);
}

SegmentationModelManifest make_synthetic_stardist_manifest(
    std::string model, std::uint32_t n_rays, std::string provider) {
    auto m = synthetic_manifest(std::move(model), std::move(provider), Architecture::StarDist2D);
    m.outputs = {{"prob", DType::Float32, Layout::HW, 1}, {"dist", DType::Float32, Layout::NCHW, n_rays}};
    m.validate();
    return m;
}

SegmentationModelManifest make_synthetic_cellpose_manifest(std::string model, std::string provider) {
    auto m = synthetic_manifest(std::move(model), std::move(provider), Architecture::Cellpose2D);
    m.outputs = {{"flows", DType::Float32, Layout::NCHW, 2}, {"cellprob", DType::Float32, Layout::HW, 1}};
    m.validate();
    return m;
}

SegmentationModelManifest make_synthetic_instanseg_manifest(std::string model, std::string provider) {
    auto m = synthetic_manifest(std::move(model), std::move(provider), Architecture::InstanSeg);
    m.outputs = {{"labels", DType::Float32, Layout::NCHW, 1}};
    m.validate();
    return m;
}

std::shared_ptr<const detail::WorkflowInput> detail::capture_segmentation_model_weights(
    const SegmentationModelManifest& m, const std::atomic<bool>* cancelled) {
    if (m.weights_kind == SegmentationWeightsKind::Synthetic)
        return {};
    try {
        auto input = std::make_shared<const WorkflowInput>(m.weights_path, m.weights_max_bytes, false, cancelled);
        if (input->sha256() != m.weights_sha256)
            throw WorkflowInputChanged("Segmentation weights differ from the declared SHA-256");
        return input;
    } catch (const WorkflowInputChanged&) {
        throw;
    } catch (const WorkflowCancelled&) {
        throw;
    } catch (const std::runtime_error& e) {
        throw WorkflowInputChanged(std::string("Segmentation weights are unavailable: ") + e.what());
    } catch (const std::invalid_argument& e) {
        throw WorkflowInputChanged(std::string("Segmentation weights cannot be captured: ") + e.what());
    }
}

SegmentationModelExecutionResult detail::execute_captured_segmentation_model(
    const RawPixelBuffer& pixels, const SegmentationModelManifest& m, const SegmentationModelProvider& provider,
    const WorkflowInput* weights, const std::optional<StarDistPostProcessOptions>& star_override,
    const std::optional<CellposePostProcessOptions>& cell_override, std::size_t max_regions,
    std::size_t work_bytes, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    const auto manifest_sha = m.sha256();
    const auto provider_version = check_provider(m, provider);
    require_regions(max_regions);
    if ((star_override && m.architecture != Architecture::StarDist2D) ||
        (cell_override && m.architecture != Architecture::Cellpose2D))
        throw std::invalid_argument("Segmentation override differs from the model architecture");
    const auto star = star_override.value_or(m.stardist_defaults);
    const auto cell = cell_override.value_or(m.cellpose_defaults);
    star.validate();
    cell.validate();
    if (m.weights_kind == SegmentationWeightsKind::File) {
        if (!weights || weights->sha256() != m.weights_sha256)
            throw WorkflowInputChanged("Segmentation weights differ from the declared SHA-256");
        weights->verify(false, cancelled);
    }

    const auto input = prepare_segmentation_input_tensor(pixels, m, work_bytes, cancelled);
    const auto width = pixels.width(), height = pixels.height();
    std::size_t used = sizeof(input);
    label_charge(used, input.payload_bytes(), 1, work_bytes);
    const auto runtime = provider.runtime_sha256(m, cancelled);
    if (!is_sha256(runtime))
        throw std::runtime_error("Segmentation provider returned an invalid runtime SHA-256");
    workflow_checkpoint(cancelled);
    const auto outputs = provider.infer(m, input, work_bytes - used, cancelled);
    workflow_checkpoint(cancelled);
    if (outputs.size() != m.outputs.size())
        throw std::invalid_argument("Segmentation provider returned missing or undeclared outputs");
    for (const auto& spec : m.outputs) {
        const auto found = outputs.find(spec.name);
        if (found == outputs.end() || !found->second.matches_spec(spec, height, width, pixels.channels()))
            throw std::invalid_argument("Segmentation output differs from its declared specification: " + spec.name);
        label_charge(used, sizeof(*found) + 4 * sizeof(void*) + found->first.capacity(), 1, work_bytes);
        label_charge(used, found->second.payload_bytes(), 1, work_bytes);
        require_finite_values(found->second, cancelled);
    }
    auto post = [&] {
        const auto remaining = work_bytes - used;
        switch (m.architecture) {
        case Architecture::StarDist2D: {
            auto effective = star;
            effective.max_regions = std::min(star.max_regions, max_regions);
            return postprocess_stardist_2d(outputs.at("prob"), outputs.at("dist"), width, height,
                                           effective, remaining, cancelled);
        }
        case Architecture::Cellpose2D: {
            auto effective = cell;
            effective.max_regions = std::min(cell.max_regions, max_regions);
            return postprocess_cellpose_2d(outputs.at("flows"), outputs.at("cellprob"), width, height,
                                           effective, remaining, cancelled);
        }
        case Architecture::InstanSeg:
            return postprocess_instanseg_labels(outputs.at("labels"), width, height, max_regions,
                                                remaining, cancelled);
        }
        throw std::invalid_argument("Unknown segmentation architecture");
    }();
    Sha256 hash;
    label_hash_text(hash, "qpx.segmentation-model-run/1");
    for (const auto& field : {m.model_id, m.version, m.provider_id, manifest_sha, m.weights_sha256, runtime})
        label_hash_text(hash, field);
    label_hash_text(hash, provider_version);
    hash.integer(static_cast<std::uint64_t>(m.architecture));
    hash.integer(max_regions);
    if (m.architecture == Architecture::StarDist2D)
        label_hash_text(hash, star_json(star).dump());
    if (m.architecture == Architecture::Cellpose2D)
        label_hash_text(hash, cell_json(cell).dump());
    label_hash_text(hash, post.raster.sha256());
    hash.integer(post.source_labels.size());
    for (auto source : post.source_labels)
        hash.integer(source);
    label_hash_text(hash, post.sha256);
    if (weights)
        weights->verify(false, cancelled);
    workflow_checkpoint(cancelled);
    return {m, manifest_sha, runtime, m.weights_sha256, std::move(post), hash.finish()};
}

SegmentationModelExecutionResult execute_segmentation_model(
    const RawPixelBuffer& pixels, const SegmentationModelManifest& m, const SegmentationModelProvider& provider,
    const std::optional<StarDistPostProcessOptions>& star, const std::optional<CellposePostProcessOptions>& cell,
    std::size_t max_regions, std::size_t work_bytes, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    m.validate();
    check_provider(m, provider);
    const auto weights = detail::capture_segmentation_model_weights(m, cancelled);
    return detail::execute_captured_segmentation_model(pixels, m, provider, weights.get(), star, cell,
                                                       max_regions, work_bytes, cancelled);
}
} // namespace qpx
