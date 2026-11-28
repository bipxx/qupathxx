#pragma once

#include "qupathxx/label_raster.hpp"
#include "qupathxx/raw_image.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace qpx {

enum class SegmentationModelArchitecture { InstanSeg, StarDist2D, Cellpose2D };
enum class SegmentationMaterialCategory { AdmittedOpen, NonCommercial, Proprietary, Unreviewed };
enum class SegmentationWeightsKind { File, Synthetic };
enum class SegmentationTensorDType { Float32, Float64, Int32, UInt32, UInt8, UInt16 };
enum class SegmentationTensorLayout { NCHW, NHWC, CHW, HWC, HW };
enum class SegmentationNormalizationKind { None, PercentileClip, ZScore, MinMax, ScaleOffset };

std::string_view segmentation_model_architecture_name(SegmentationModelArchitecture);
bool is_admitted_open_license_spdx(std::string_view spdx);

struct SegmentationTensorSpec {
    std::string name;
    SegmentationTensorDType dtype = SegmentationTensorDType::Float32;
    SegmentationTensorLayout layout = SegmentationTensorLayout::NCHW;
    std::uint32_t channels = 0;
    std::int64_t min_height = 1, max_height = 16384;
    std::int64_t min_width = 1, max_width = 16384;
    std::int64_t divisible_by = 1;
    void validate() const;
};

struct SegmentationTensor {
    using Storage = std::variant<std::vector<float>, std::vector<double>, std::vector<std::int32_t>,
                                 std::vector<std::uint32_t>, std::vector<std::uint8_t>,
                                 std::vector<std::uint16_t>>;
    std::string name;
    SegmentationTensorDType dtype = SegmentationTensorDType::Float32;
    SegmentationTensorLayout layout = SegmentationTensorLayout::NCHW;
    std::vector<std::int64_t> shape;
    Storage storage;

    static SegmentationTensor float32(std::string, SegmentationTensorLayout,
                                      std::vector<std::int64_t>, std::vector<float>);
    static SegmentationTensor uint32(std::string, SegmentationTensorLayout,
                                     std::vector<std::int64_t>, std::vector<std::uint32_t>);
    static SegmentationTensor int32(std::string, SegmentationTensorLayout,
                                    std::vector<std::int64_t>, std::vector<std::int32_t>);
    std::size_t element_count() const;
    std::size_t payload_bytes() const;
    std::uint32_t channel_count() const;
    void validate(bool require_finite = true) const;
    bool matches_spec(const SegmentationTensorSpec&, std::int64_t expected_height,
                      std::int64_t expected_width, std::uint32_t input_channels) const;
    std::string sha256() const;
    const std::vector<float>& as_float32() const;
    const std::vector<std::uint32_t>& as_uint32() const;
};

using SegmentationTensorMap = std::map<std::string, SegmentationTensor>;

struct SegmentationNormalization {
    SegmentationNormalizationKind kind = SegmentationNormalizationKind::None;
    double low_percentile = 0.1, high_percentile = 99.9, epsilon = 1e-6;
    bool clip = false, per_channel = true;
    double scale = 1.0, offset = 0.0;
    void validate() const;
};

struct SegmentationChannelSpec {
    std::uint32_t min_channels = 1, max_channels = 1;
    std::vector<std::string> channel_names;
    bool requires_finite = true;
    void validate() const;
};

struct SegmentationPixelSizeSpec {
    bool required = false;
    std::optional<double> expected_um, min_um, max_um;
    double relative_tolerance = 1e-6;
    bool require_isotropic = true;
    void validate() const;
    void validate_calibration(std::optional<double> pixel_width_um,
                              std::optional<double> pixel_height_um) const;
};

struct StarDistPostProcessOptions {
    double prob_threshold = 0.5, nms_iou_threshold = 0.4;
    std::uint64_t min_area_pixels = 1;
    std::size_t max_regions = 10000;
    double ray_scale = 1.0;
    std::size_t max_candidates = 100000;
    void validate() const;
};

struct CellposePostProcessOptions {
    double cellprob_threshold = 0.0;
    std::uint32_t n_iter = 200;
    double step_size = 1.0, convergence_radius = 1.5, flow_error_threshold = 0.4;
    std::uint64_t min_area_pixels = 1;
    std::size_t max_regions = 10000;
    void validate() const;
};

struct SegmentationModelManifest {
    std::string schema = "qpx.segmentation-model-manifest/1";
    std::string model_id, version;
    SegmentationModelArchitecture architecture = SegmentationModelArchitecture::InstanSeg;
    std::string provider_id;
    SegmentationMaterialCategory material_category = SegmentationMaterialCategory::AdmittedOpen;
    std::string license_spdx, license_notice;
    SegmentationWeightsKind weights_kind = SegmentationWeightsKind::File;
    std::string weights_path, weights_sha256;
    std::uint64_t weights_max_bytes = 512ull * 1024 * 1024;
    SegmentationChannelSpec channels;
    SegmentationPixelSizeSpec pixel_size;
    bool require_rectangular_roi = true;
    SegmentationTensorSpec input;
    std::vector<SegmentationTensorSpec> outputs;
    SegmentationNormalization normalization;
    StarDistPostProcessOptions stardist_defaults;
    CellposePostProcessOptions cellpose_defaults;

    void validate() const;
    void validate_input_shape(std::int64_t height, std::int64_t width,
                              std::uint32_t input_channels) const;
    std::string to_json() const;
    static SegmentationModelManifest from_json(const std::string& json_text);
    static SegmentationModelManifest load_file(const std::string& path, std::size_t max_bytes = 65536,
                                               const std::atomic<bool>* cancelled = nullptr);
    std::string sha256() const;
};

SegmentationModelManifest instanseg_single_channel_nuclei_manifest(std::string weights_path);
SegmentationTensor prepare_segmentation_input_tensor(
    const RawPixelBuffer&, const SegmentationModelManifest&,
    std::size_t work_bytes = 256u * 1024 * 1024, const std::atomic<bool>* cancelled = nullptr);

struct SegmentationPostProcessResult {
    LabelRaster raster;
    std::vector<std::uint32_t> source_labels;
    std::uint64_t candidates_considered = 0, candidates_suppressed = 0;
    std::uint64_t rejected_small = 0, rejected_flow_error = 0;
    std::string sha256;
};

SegmentationPostProcessResult postprocess_instanseg_labels(
    const SegmentationTensor& labels, std::int64_t width, std::int64_t height,
    std::size_t max_regions = 10000, std::size_t work_bytes = 256u * 1024 * 1024,
    const std::atomic<bool>* cancelled = nullptr);
SegmentationPostProcessResult postprocess_stardist_2d(
    const SegmentationTensor& prob, const SegmentationTensor& dist,
    std::int64_t width, std::int64_t height, const StarDistPostProcessOptions& options = {},
    std::size_t work_bytes = 256u * 1024 * 1024, const std::atomic<bool>* cancelled = nullptr);
SegmentationPostProcessResult postprocess_cellpose_2d(
    const SegmentationTensor& flows, const SegmentationTensor& cellprob,
    std::int64_t width, std::int64_t height, const CellposePostProcessOptions& options = {},
    std::size_t work_bytes = 256u * 1024 * 1024, const std::atomic<bool>* cancelled = nullptr);

class SegmentationModelProvider {
  public:
    virtual ~SegmentationModelProvider() = default;
    virtual std::string provider_id() const = 0;
    virtual std::string provider_version() const = 0;
    virtual bool supports_architecture(SegmentationModelArchitecture) const = 0;
    virtual std::string runtime_sha256(const SegmentationModelManifest&,
                                       const std::atomic<bool>* cancelled) const = 0;
    virtual SegmentationTensorMap infer(const SegmentationModelManifest&, const SegmentationTensor& input,
                                        std::size_t work_bytes, const std::atomic<bool>* cancelled) const = 0;
};

class SegmentationModelRegistry {
  public:
    void register_provider(std::shared_ptr<const SegmentationModelProvider>);
    bool unregister_provider(const std::string& id);
    std::shared_ptr<const SegmentationModelProvider> find_provider(const std::string& id) const;
    std::vector<std::string> provider_ids() const;
    void register_manifest(SegmentationModelManifest);
    bool unregister_manifest(const std::string& id);
    std::shared_ptr<const SegmentationModelManifest> find_manifest(const std::string& id) const;
    std::vector<std::string> manifest_ids() const;
    static SegmentationModelRegistry& global();

  private:
    struct ProviderRegistration {
        std::shared_ptr<const SegmentationModelProvider> provider;
    };
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<const ProviderRegistration>> providers_;
    std::map<std::string, std::shared_ptr<const SegmentationModelManifest>> manifests_;
    friend class ScopedSegmentationModelRegistration;
};

// Removes only the entries installed by this scope. The registry must outlive it.
class ScopedSegmentationModelRegistration {
  public:
    explicit ScopedSegmentationModelRegistration(
        std::shared_ptr<const SegmentationModelProvider>,
        std::optional<SegmentationModelManifest> = std::nullopt,
        SegmentationModelRegistry& = SegmentationModelRegistry::global());
    explicit ScopedSegmentationModelRegistration(
        SegmentationModelManifest, SegmentationModelRegistry& = SegmentationModelRegistry::global());
    ~ScopedSegmentationModelRegistration();
    ScopedSegmentationModelRegistration(const ScopedSegmentationModelRegistration&) = delete;
    ScopedSegmentationModelRegistration& operator=(const ScopedSegmentationModelRegistration&) = delete;

  private:
    SegmentationModelRegistry& registry_;
    std::string provider_id_, model_id_;
    std::shared_ptr<const SegmentationModelRegistry::ProviderRegistration> provider_;
    std::shared_ptr<const SegmentationModelManifest> manifest_;
};

std::shared_ptr<const SegmentationModelProvider> make_synthetic_stardist_provider(
    std::string provider_id = "org.qupathxx.synthetic-stardist");
std::shared_ptr<const SegmentationModelProvider> make_synthetic_cellpose_provider(
    std::string provider_id = "org.qupathxx.synthetic-cellpose");
std::shared_ptr<const SegmentationModelProvider> make_synthetic_instanseg_provider(
    std::string provider_id = "org.qupathxx.synthetic-instanseg");
SegmentationModelManifest make_synthetic_stardist_manifest(
    std::string model_id = "org.qupathxx.synthetic-stardist-nuclei", std::uint32_t n_rays = 32,
    std::string provider_id = "org.qupathxx.synthetic-stardist");
SegmentationModelManifest make_synthetic_cellpose_manifest(
    std::string model_id = "org.qupathxx.synthetic-cellpose-cells",
    std::string provider_id = "org.qupathxx.synthetic-cellpose");
SegmentationModelManifest make_synthetic_instanseg_manifest(
    std::string model_id = "org.qupathxx.synthetic-instanseg-nuclei",
    std::string provider_id = "org.qupathxx.synthetic-instanseg");

struct SegmentationModelExecutionResult {
    SegmentationModelManifest manifest;
    std::string manifest_sha256, runtime_sha256, weights_sha256;
    SegmentationPostProcessResult postprocess;
    std::string result_sha256;
};

SegmentationModelExecutionResult execute_segmentation_model(
    const RawPixelBuffer&, const SegmentationModelManifest&, const SegmentationModelProvider&,
    const std::optional<StarDistPostProcessOptions>& stardist_override = std::nullopt,
    const std::optional<CellposePostProcessOptions>& cellpose_override = std::nullopt,
    std::size_t max_regions = 10000, std::size_t work_bytes = 256u * 1024 * 1024,
    const std::atomic<bool>* cancelled = nullptr);

namespace detail {
class WorkflowInput;
SegmentationModelManifest read_segmentation_model_manifest(const WorkflowInput&, const std::atomic<bool>*);
std::shared_ptr<const WorkflowInput> capture_segmentation_model_weights(
    const SegmentationModelManifest&, const std::atomic<bool>*);
SegmentationModelExecutionResult execute_captured_segmentation_model(
    const RawPixelBuffer&, const SegmentationModelManifest&, const SegmentationModelProvider&,
    const WorkflowInput*, const std::optional<StarDistPostProcessOptions>&,
    const std::optional<CellposePostProcessOptions>&, std::size_t max_regions, std::size_t work_bytes,
    const std::atomic<bool>*);
}
} // namespace qpx
