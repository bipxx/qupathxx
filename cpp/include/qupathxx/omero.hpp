#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "qupathxx/raw_image.hpp"
namespace qpx {
struct OmeroLimits {
    std::size_t json_bytes = 2u * 1024 * 1024, preview_bytes = 16u * 1024 * 1024,
                max_preview_pixels = 1024u * 1024;
    std::uint32_t timeout_ms = 15000;
    void validate() const;
};
struct OmeroTlsOptions {
    // A PEM CA bundle replaces Windows system root trust when supplied.
    std::string ca_bundle_path;
    bool check_revocation = true;
    bool require_tls12_or_higher = true;
    void validate() const;
};
// Bounded anonymous GET transport. Implementations disable cookies, automatic
// redirects and implicit authentication. The client admits same-server redirects.
struct OmeroHttpResponse {
    std::uint32_t status = 0;
    std::string content_type, location;
    std::vector<std::uint8_t> body;
};
class OmeroTransport {
  public:
    virtual ~OmeroTransport() = default;
    virtual OmeroHttpResponse get(const std::string& https_url, std::size_t byte_limit,
                                  std::uint32_t timeout_ms, const std::atomic<bool>* cancelled) = 0;
};
// The opt-in session is separate from the anonymous GET route. Only the client
// that successfully opened a session owns its close.
class OmeroSessionTransport : public OmeroTransport {
  public:
    virtual void begin_session(const std::string& https_base) = 0;
    virtual void end_session() noexcept = 0;
    virtual OmeroHttpResponse session_get(const std::string&, std::size_t, std::uint32_t,
                                          const std::atomic<bool>*) = 0;
    virtual OmeroHttpResponse post_login(const std::string& form, std::size_t, std::uint32_t,
                                         const std::atomic<bool>*) = 0;
    virtual OmeroHttpResponse post_roi_update(const std::string& json, const std::string& csrf,
                                              std::size_t, std::uint32_t, const std::atomic<bool>*);
};
std::shared_ptr<OmeroTransport> native_omero_transport();
std::shared_ptr<OmeroTransport> native_omero_transport(const OmeroTlsOptions&);
struct OmeroLogin {
    std::uint32_t server_id = 0;
    std::string username, password;
};
struct OmeroObject {
    std::uint64_t id = 0;
    std::string name;
};
struct OmeroPage {
    std::vector<OmeroObject> objects;
    std::uint64_t offset = 0, total = 0;
};
struct OmeroQuantity {
    double value = 0;
    std::string unit;
};
struct OmeroImageInfo {
    std::uint64_t id = 0, pixels_id = 0, width = 0, height = 0;
    std::uint32_t channels = 0, z_planes = 0, timepoints = 0;
    std::string name, pixel_type, metadata_sha256;
    // Only an explicit anonymous NGFF externalInfo association is admitted.
    std::optional<std::string> ngff_url;
    std::optional<OmeroQuantity> physical_x, physical_y;
};
struct OmeroRawOptions {
    // Native Zarr sampling workspace; codec opening has its own bounded host
    // workspace. These are operation budgets, not a process-RSS guarantee.
    std::size_t work_bytes = 256u * 1024 * 1024, transfer_bytes = 64u * 1024 * 1024;
    std::uint32_t max_chunks = 256;
    void validate() const;
};
class OmeroRawBlock {
  public:
    const RawPixelBuffer& pixels() const;
    const RawImageMetadata& metadata() const;
    const RawRegionRequest& request() const;
    const OmeroImageInfo& image() const;
    const std::string& receipt_json() const;
    const std::string& sha256() const;

  private:
    struct Data;
    std::shared_ptr<const Data> data_;
    explicit OmeroRawBlock(std::shared_ptr<const Data>);
    friend class OmeroClient;
};
class OmeroRois;
struct OmeroRoiOptions {
    std::optional<std::uint32_t> z, t;
    std::size_t max_mask_pixels = 16u * 1024 * 1024, mask_bytes = 64u * 1024 * 1024;
};
class OmeroPreview {
  public:
    const OmeroImageInfo& image() const;
    const std::string& server() const;
    const std::vector<std::uint8_t>& jpeg() const;
    const std::string& sha256() const;

  private:
    struct Data;
    std::shared_ptr<const Data> data_;
    explicit OmeroPreview(std::shared_ptr<const Data>);
    friend class OmeroClient;
};
// OMERO.web JSON API v0 reads and opt-in OMERO.iviewer updates. Each client has one native owner thread.
// Metadata and rendered thumbnails are distinct from original raw samples.
class OmeroClient {
  public:
    explicit OmeroClient(std::string https_server, std::shared_ptr<OmeroTransport>,
                         OmeroLimits = {});
    ~OmeroClient();
    OmeroClient(const OmeroClient&) = delete;
    void connect(const std::atomic<bool>* cancelled = nullptr);
    void connect_authenticated(const OmeroLogin&, const std::atomic<bool>* cancelled = nullptr);
    const std::string& server() const;
    OmeroPage projects(std::uint64_t offset = 0, std::uint32_t limit = 100,
                       const std::atomic<bool>* cancelled = nullptr);
    OmeroPage datasets(std::uint64_t project, std::uint64_t offset = 0, std::uint32_t limit = 100,
                       const std::atomic<bool>* cancelled = nullptr);
    OmeroPage images(std::uint64_t dataset, std::uint64_t offset = 0, std::uint32_t limit = 100,
                     const std::atomic<bool>* cancelled = nullptr);
    OmeroImageInfo image(std::uint64_t id, const std::atomic<bool>* cancelled = nullptr);
    std::shared_ptr<const OmeroPreview> preview(std::uint64_t id,
                                                const std::atomic<bool>* cancelled = nullptr);
    // Level-zero, in-bounds blocks only. Never rendered pixels or a partial
    // store presented as a complete image. Uses the native NGFF authority.
    std::shared_ptr<const OmeroRawBlock> raw(std::uint64_t, const RawRegionRequest&,
                                             OmeroRawOptions = {},
                                             const std::atomic<bool>* cancelled = nullptr);
    std::shared_ptr<const OmeroRois> rois(std::uint64_t, OmeroRoiOptions = {},
                                          const std::atomic<bool>* cancelled = nullptr);
    // Existing same-type vector edits with exact source validation and readback.
    std::string write_roi_edits(std::uint64_t, const std::string& edited_geojson, OmeroRoiOptions = {},
                                const std::atomic<bool>* cancelled = nullptr);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<std::uint8_t> json_get(const std::string&, const std::atomic<bool>*);
    void require_private_session() const;
    std::vector<std::uint8_t> submit_roi_update(const std::string&, const std::atomic<bool>*);
    OmeroHttpResponse store_get(const std::string& base, const std::string& key, std::size_t cap,
                                const std::atomic<bool>*);
    std::vector<std::uint8_t> mask_get(std::uint64_t shape, std::size_t cap,
                                       const std::atomic<bool>*);
};
std::string omero_image_json(const OmeroImageInfo&);
void save_omero_preview(const OmeroPreview&, const std::string& new_jpeg,
                        const std::atomic<bool>* cancelled = nullptr);
// Uses the existing admitted JPEG reader, then embeds an uncalibrated RGB preview.
// The project cannot expose the server's original quantitative raw capability.
void save_omero_preview_project(const OmeroPreview&, const std::string& new_project,
                                OmeroLimits = {}, const std::atomic<bool>* cancelled = nullptr);
// Owned HWC .npy plus an independently exported exact source/selection receipt.
void save_omero_raw(const OmeroRawBlock&, const std::string& new_numpy,
                    const std::atomic<bool>* cancelled = nullptr);
void save_omero_raw_receipt(const OmeroRawBlock&, const std::string& new_json,
                            const std::atomic<bool>* cancelled = nullptr);
// Publish the same NPY and receipt together in one new, atomic ZIP file.
void save_omero_raw_bundle(const OmeroRawBlock&, const std::string& new_zip,
                           const std::atomic<bool>* cancelled = nullptr);
// Check the native bundle offline and return its original, verified receipt.
std::string verify_omero_raw_bundle(const std::string& zip,
                                   const std::atomic<bool>* cancelled = nullptr);
// Publish the exact verified NPY member to a new file and return the receipt.
std::string extract_omero_raw_bundle(const std::string& zip, const std::string& new_npy,
                                    const std::atomic<bool>* cancelled = nullptr);
} // namespace qpx
