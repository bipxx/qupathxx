# Remaining gaps checklist

**G01-G05: 5/5 complete for the selected Windows research scope.**
Closed2026-11-08 with [candidate7](https://github.com/bipxx/qupathxx/releases/tag/v0.1.0-windows-candidate.7).
This checklist owns the five acceptance targets; linked receipts own detailed
checks. Completion does not mean100% QuPath parity or universal biological,
hardware, format or platform qualification.

## Current open gaps (2026-11-20)

The [current delivery plan](current-task.md#current-delivery-plan) records the
milestone status and how to select the next workflow. G01–G05 below and all 22
selected fluorescence and spatial-omics contracts are complete. The remaining
format and application rows are candidates for a named workflow.
[Expansion closeout](feature-expansion-plan.md#execution-breakdown-for-the-remaining-10-items)

### Deferred by owner

Live OMERO raster-mask exchange is outside the current milestone. OMERO.web
rendered the PUMA mask in Colab, and Windows replay preserved the captured
raster and geometry exactly. The public Windows HTTPS check is deferred.
[Colab and Windows replay](current-task.md#verified-in-colab---render-the-puma-mask-through-omeroweb)

### Recent format verification

The optional grayscale-alpha PNG writer preserves both original samples at
8 and 16 bits, including grayscale values under zero alpha, and round-trips
the calibrated crop through the native PNG reader.
[Crop replay](current-task.md#verified-locally---preserve-grayscale-alpha-png-crops)

SpatialData table 0.2 expression rows attach to
saved polygons by exact `(region, instance)` identity. The join preserves both
integer and UTF-8 string IDs, including distinct values such as `001` and `1`,
and checks the stored ID type. The owned matrix preserves observation order
and exact values, and its links reopen offline. Explicit region provenance
distinguishes named elements with identical shape files.
[Offline polygon cohorts](current-task.md#verified-locally---aggregate-expression-by-saved-spatialdata-polygon-ids) ·
[String ID replay](current-task.md#verified-locally---join-spatialdata-string-instance-ids-without-numeric-coercion) ·
[SpatialData table replay](current-task.md#verified-locally---attach-spatialdata-expression-rows-to-saved-polygons) ·
[Named region replay](current-task.md#verified-locally---link-byte-identical-spatialdata-regions-by-name)

SpatialData Shapes reader 1.3.0 reads a single declared Parquet index when
`id` is omitted, including materialized string and integer columns. The reader
registers polygons from guarded raster descriptors and checks saved image dimensions.
The CLI can discover the sibling shapes descriptor directly from the Parquet path.
[Label raster registration in 1.4.0](current-task.md#verified-locally---register-polygons-against-a-spatialdata-label-raster) ·
[Descriptor replay](current-task.md#verified-locally---find-the-spatialdata-shapes-descriptor-from-its-parquet-path) ·
[Index replay](current-task.md#verified-locally---resolve-materialized-spatialdata-shape-indices) ·
[Raster replay](current-task.md#verified-locally---register-shapes-from-the-paired-spatialdata-raster-metadata)

The optional WKT and WKB polygon writers preserve binary64
XY, holes, multipart regions and ordered selections in an explicit image frame.
[Polygon replay](current-task.md#verified-locally---export-standalone-wkt-and-wkb-annotations)

The optional JPEG preview writer exports an opaque saved
display crop with level-adjusted calibration in its receipt.
[JPEG replay](current-task.md#verified-locally---export-a-jpeg-review-crop-from-a-saved-project)

The optional PNG ICC reader and writer round-trip exact
8-/16-bit RGB and RGBA samples with the original profile and calibrated pitch.
[ICC crop replay](current-task.md#verified-locally---round-trip-icc-tagged-png-crops)

The optional plain TIFF writer preserves exact scalar
crop samples and calibrated XY pitch in standard TIFF tags.
[Plain TIFF replay](current-task.md#verified-locally---export-calibrated-scalar-crops-as-plain-tiff)

The optional OME-TIFF and OME-BigTIFF stack writers copy
stored source pyramid levels as SubIFDs. [Pyramid verification](current-task.md#verified-locally---copy-stored-levels-into-ome-tiff-subifds)

The optional OME-Zarr stack writer copies aligned crops
across stored source pyramid levels. Exact samples and calibrated geometry
passed independent and native readback. [Pyramid replay](current-task.md#verified-locally---preserve-stored-levels-in-ome-zarr-pyramid-exports)
The shared host also accepts aligned OME-Zarr 0.4 pyramids for OME-Zarr,
OME-TIFF and OME-BigTIFF. The provenance records the original grid and
calibrated Z origin. Current writers preserve translated time as explicit
timestamps. [0.4 replay](current-task.md#verified-locally---preserve-translated-ome-zarr-z-and-time-coordinates)

The optional OME-Zarr stack writer preserves complete
irregular timestamps in the documented QuPathxx attribute. NGFF 0.5 readers
see the usual time indices and pixels. [Native timing replay](current-task.md#verified-locally---preserve-irregular-ome-zarr-time-coordinates)

The optional OME-TIFF and OME-BigTIFF stack writers
preserve complete irregular timestamp selections through native export and
reopen. [Timing replay](current-task.md#verified-locally---round-trip-irregular-ome-tiff-timestamps)
Classic TIFF and BigTIFF can retain complete selected per-plane acquisition
timestamps. [Plane replay](current-task.md#verified-locally---export-distinct-ome-tiff-timestamps-by-plane)
OME-Zarr 0.5 exports and native reopen retain complete distinct plane times
through a versioned QuPathxx time attribute.
[OME-Zarr replay](current-task.md#verified-locally---round-trip-distinct-ome-zarr-plane-timestamps)
Raw TIFF and OME-Zarr crop reports also retain complete selected channel timing
in verified ZIP receipts. [Raw crop replay](current-task.md#verified-locally---report-exact-times-on-selected-raw-crop-channels)
Raw OME-TIFF crops preserve known times with a `null` for each missing channel.
The ZIP retains the table on offline verification and extracts exact NPY bytes.
[Partial timing replay](current-task.md#verified-locally---keep-known-raw-crop-timestamps-with-missing-tiff-timing)

The optional OME-Zarr stack writer accepts an explicit
budget up to 8 GiB. The native project route reopened a 1,025-plane directory
store above 4 GiB. [Wide OME-Zarr replay](current-task.md#verified-locally---export-large-ome-zarr-directory-stacks)

The optional OME-BigTIFF stack writer supports an explicit
file budget up to 8 GiB. A 1,025-plane output crossed the 32-bit strip offset
limit and reopened through the native project route. [BigTIFF replay](current-task.md#verified-locally---export-calibrated-ome-bigtiff-stacks-above-4-gib)

The optional Windows x64 OME-TIFF stack writer
publishes contiguous Z and time crop selections in one classic TIFF file.
[OME-TIFF delivery receipt](current-task.md#verified-locally---export-regular-z-and-time-stacks-as-ome-tiff)

The shared CLI catalogue now distinguishes file and directory writers and
reports Z/T stack support. All four writer ABIs passed catalogue and export
routing checks. [Discovery delivery receipt](current-task.md#verified-locally---discover-image-writer-destinations-and-stack-support)

The optional Windows x64 OME-Zarr stack writer
publishes contiguous Z and time ranges as a level-zero TCZYX local store.
[Stack writer delivery receipt](current-task.md#verified-locally---export-regular-z-and-time-stacks-as-ome-zarr)

The separate OME-Zarr directory writer publishes one level-zero CYX crop.
[Directory writer delivery receipt](current-task.md#verified-locally---publish-raw-ome-zarr-crops-as-directory-stores)

The optional Windows x64 PNG RGBA writer preserves
straight-alpha UInt8 and UInt16 crop samples from the native PNG reader.
[PNG delivery receipt](current-task.md#verified-locally---preserve-straight-alpha-in-raw-png-crops)

The optional Windows x64 Loom reader restores exact
stored entries, including explicit zeros and signed floating-point zero.
Version 1.1.0 also restores embedded XY coordinates when the stored frame
matches the saved image, so framed native exports need no positions TSV.
Version 1.2.0 also preserves an explicitly selected observation name attribute
through saved-project reattachment and Loom export. [Name replay](current-task.md#verified-locally---replay-loom-observation-labels-through-a-saved-project)
[Delivery receipt](current-task.md#verified-locally---reattach-native-loom-exports-without-a-positions-tsv) ·
[Sparse reader contract](../plugins/loom/SPARSE.md) ·
[Loom writer contract](../plugins/loom/writer/README.md)

The native H5AD reattachment route verifies the writer's embedded frame and
value domain before indexing. It now retains feature names and types as well
as ordered IDs, exact values and XY positions.
[H5AD delivery receipt](current-task.md#verified-locally---preserve-h5ad-feature-names-and-types-on-project-replay)

### Other format and integration candidates

Promote an additional profile when a named workflow needs it and the format,
implementation, dependencies and fixtures meet the admission rules.

| Area | Remaining work |
| --- | --- |
| Image export | Pyramid sources outside the aligned integer-scale profiles need separate mapping rules. Additional PNG color/alpha layouts, JPEG beyond the saved display crop and plain TIFF beyond the calibrated scalar profile need a named precision, color, alpha or metadata contract. [X02](format-plugin-coverage-plan.md#project-exchange-exports-and-long-tail-intake) |
| Scientific image readers | Review HEIF/HEIC codec obligations, a defined raw-binary sidecar, CellH5 and other published HDF5 image schemas, and additional TIFF acquisition metadata and image collections. Named extensions to existing readers include general BDV affine/tile/angle mapping, further NGFF codecs/layouts, and volume geometry or encodings outside the supported subsets. [I01–I26](format-plugin-coverage-plan.md#image-and-scientific-array-candidates) |
| Whole-slide and medical imaging | More scanner-specific OpenSlide layouts, companion sets and calibration evidence. Philips iSyntax and further vendor microscopy variants require admission review. General medical DICOM and DICOM SEG/SR require separate coordinate, identity and data contracts. [W01–W06](format-plugin-coverage-plan.md#whole-slide-and-vendor-format-coverage) · [A10](format-plugin-coverage-plan.md#matrix-spatial-data-and-annotation-candidates) |
| Matrix, annotation and project exchange | Additional AnnData/Loom encodings, multimodal H5MU composition, NGFF tables and shapes beyond the selected SpatialData polygon element, additional ROI/XML and label profiles, and named QuPath project or saved-data cases. WKT/WKB beyond image-pixel polygons and additional SVG profiles need explicit geometry or rendering contracts. The 10x feature-barcode HDF5 row is deferred on schema terms. Vendor spatial bundles can use admitted generic exports. [M/A rows](format-plugin-coverage-plan.md#matrix-spatial-data-and-annotation-candidates) · [X01/X03](format-plugin-coverage-plan.md#project-exchange-exports-and-long-tail-intake) |
| Remote integration | Authenticated private OMERO, write-back, DICOMweb, IIIF and HTTP/object-store/S3 providers each need a concrete workflow and their own contract. [X04](format-plugin-coverage-plan.md#project-exchange-exports-and-long-tail-intake) |
| Long-tail intake | Camera RAW/DNG, video, PDF/EPS/full SVG, spreadsheets and R/Seurat exchange remain unreviewed candidates. [X05](format-plugin-coverage-plan.md#project-exchange-exports-and-long-tail-intake) |

### Application and qualification candidates

| Area | Remaining work |
| --- | --- |
| Editing, migration and display | Named failures in overlap/hierarchy editing or saved project migration. ICC and advanced fluorescence display, DPI/resize, text and dense navigation belong to the display and UI work. [R3–R5](api-delivery-plan.md#execution-order-for-finishing-the-remaining-work) · [UI backlog](ui-feature-coverage.md#comparison-with-vs-code-remaining-usability-priorities) |
| Analysis and interoperability | New specimen/domain checks for cells and tissue; named stain estimation or model registry needs; additional classifier features, resampling or independent labelled comparisons; tiled spatial aggregation; difficult TMA dearraying and per-case pooling. Model runtime integration, including Cellpose/StarDist, requires a named workflow and eligible inputs. [R6–R10/R15](api-delivery-plan.md#execution-order-for-finishing-the-remaining-work) |
| Scale and automation | Full-versus-tiled seam and resume evidence for the next large workload, longer process/GPU and export bounds, and cold/warm latency. Extend native job dependencies, retry or portable/distributed execution only for a demonstrated need. [R11/R12/R16](api-delivery-plan.md#execution-order-for-finishing-the-remaining-work) |
| Distribution and scientific claims | Matching packages for newly selected work, deliberate Linux/macOS support cells, and fresh-machine or stable-release qualification where selected. Broader biological accuracy requires independently labelled specimens and agreed tolerances; broader speed claims require a named workload and hardware. [R1/R13/R14](api-delivery-plan.md#execution-order-for-finishing-the-remaining-work) |

Java/Groovy and QuPath Java extensions are outside scope. Noncommercial,
restricted and unknown-license materials are ineligible for implementation
or release inputs. [Reader license policy](reader-license-policy.md)

## Accepted scope and evidence

The owner's close-all request selected finite targets before execution in
[current-task.md](current-task.md): a matched ROI comparison; real coarse
whole-slide tissue plus dense/sustained resource checks; a separate second-slide
scientific panel; a matching Windows binary handoff; and the actual saved-data
compatibility failure. No panel cases were replaced after observing outputs.

| Done | ID | Closed target | Decisive evidence |
| --- | --- | --- | --- |
| [x] | G01 | Current-source selected-ROI comparison | Six alternating nonconcurrent pairs: native305.6ms /QuPath313.1ms, exact RGB/partitions for2,237 cells. Ranges overlap under load, so no general speed claim. [Comparison](benchmarks/current-source-speed/README.md). Candidate7 changes only private import code/tests/CMake source registration; all scientific authorities match the measured inputs. [Source delta](benchmarks/all-five-gaps/source-scope.json). |
| [x] | G02 | Representative whole-slide, dense and sustained resource acceptance | Canonical CMU-1 tile256/512 masks/labels/input hashes and independent threshold agree; cancellation and8 stale/cancel/publication controls pass. Ten-minute run:2,768 identical results,1.07MiB post-warmup private range within32MiB bound.100,001-object/600-frame viewer passes; actual process GPU counter peak87.88MB committed is recorded separately from native payload. [Resource evidence](benchmarks/all-five-gaps/README.md#g02-dense-and-sustained-whole-slide-resource-acceptance). |
| [x] | G03 | Independent second-slide scientific/feature panel | Frozen CC0 CMU-2 three-crop panel:2,258/2,266/2,208 cells (6,732 total), exact RGB/counts/canonical nucleus-body partitions/calibration versus QuPath.20,196 nucleus/cell/cytoplasm domains pass independent RGB/float32-OD means, pixel counts and calibrated sample areas at1e-10. [Plan/results](benchmarks/all-five-gaps/README.md#g03-independent-second-slide-scientific-panel). |
| [x] | G04 | Matching supported engineering binary handoff | Candidate7 wheel/native/source and open dependency/notices inventory published;14 asset sizes/SHA256 digests match before/after publication and tag points to0ff8c5c3.69 immutable wheel members and actual DLL origins verified; installed/standalone density/import/reuse and558-cell preservation pass. Uninstall preserves all33 generated files. [Publication](benchmarks/all-five-gaps/publication.json), [installation](benchmarks/all-five-gaps/installation.json), [removal](benchmarks/all-five-gaps/removal.json). |
| [x] | G05 | Retained QuPath0.7.0 saved-data compatibility failure | C++ vertex-touch decomposition preserves coordinates/nonzero-winding fill, reports2 normalizations and requires explicit loss admission. All558 cells/559 objects and22,880 bit-exact stored measurements, names/classes/parents/calibration and reopen agree with actual upstream data. Native crossing/spike/quota/cancel controls and5 importer regressions pass. Unnamed source objects stay unnamed. [Preservation](benchmarks/all-five-gaps/import-preservation.json), [contract](annotation-migration.md#saved-polygonroi-vertex-touches). |

Candidate7 native tree:
`b633f9924589299be1a4900f3f4afc37aa12d270251822f0bcaffe04c67869fc`
(**571 exact raw compiler inputs**). The public source tag targets
`0ff8c5c3257c9084a8f77cad0126f6104f6a5cb1`. Native embeds its historical
`f110c183+dirty` build label; exact raw source/runtime receipts are authoritative.
Candidate6 and earlier releases remain frozen. All38 costly binding objects were
reused byte-for-byte; no Python product/domain logic was introduced.

## Completed baseline to preserve

- [x] NC01-NC28 native application/workflow consolidation:28/28 complete.
  [Acceptance](consolidation-coverage.md), [boundary](consolidation-python-boundary.md).
- [x] Delivered density/neighborhoods/signed distances/project-density resume,
  native NuCLS import and training cohort controls stay delivered.
- [x] Earlier exact contour optimization and its observed11.2% local reduction
  retain their own source scope; do not add percentages across batches.
  [Contour evidence](benchmarks/contour-optimization/README.md).
- [x] Published candidate5/6 packaging retains its historical qualification;
  candidate7 owns the newer source handoff.

## Support boundaries and optional expansion

The [eight-gap expansion checklist](feature-expansion-plan.md) records the 22
completed contracts selected after the real fluorescence/omics demonstration.
The older optional categories below remain a
reference: ICC/cosmetic parity, external model ecosystems and distributed execution
are not automatically selected by the eight-gap plan. Proprietary and NC records
remain [separate from the open implementation](licensing/restricted-materials.md).

[Candidate7 limits](benchmarks/all-five-gaps/KNOWN-LIMITS.md) remain explicit:
local Windows x64/CPython3.12 engineering support, requiring MSVC x64 runtime and
OpenGL3.2. The selected whole-slide route is bounded coarse tissue, not level-zero
whole-slide cell streaming. Ten-minute stability and one host do not prove all
lifetimes/hardware/drivers. Exact second-slide comparisons do not prove
pathologist ground-truth biological accuracy. General speed superiority,
fresh-host/signing/stable release and Linux/macOS support are not claimed.
Unsupported arbitrary polygon crossings/spikes and exceeded limits still refuse;
only the reviewed vertex-touch representation is admitted through explicit losses.
These are declared boundaries, not unfinished checks for the five selected exits.

The following remain **optional, unselected categories**, not parity obligations:

| Selected | ID | Optional research need | Reuse first |
| --- | --- | --- | --- |
| [ ] | O01 | Advanced fluorescence/ICC/monitor-DPI/international text | Current channel/display/font/tile pipeline; preserve measurement pixels and overlay registration. R3. |
| [ ] | O02 | Additional models/schemas or Cellpose/StarDist/OMERO/ImageJ exchange | Native model/import/export services and one named feature/prediction or round-trip contract. R8/R15. |
| [ ] | O03 | Tiled spatial aggregation or additional TMA study workflows | Delivered spatial index/density/distances and TMA proposal/editor/batch APIs. R9/R10. |
| [ ] | O04 | General multi-stage dependencies/retries/pipeline replay | Current native requests/jobs/persistence; density resume/import are already delivered. R11. |
| [ ] | O05 | Distributed execution or broader extension/platform infrastructure | Select only for a measured workload/user need; reuse native jobs/archives and qualify the actual host/package. R14-R16. |

The [workflow inventory](feature-matrix.md) and R0-R16 retain finer possibilities.
Cosmetic equivalence, proprietary readers and100% feature parity remain outside
scope. Do not automatically reopen completed checks or start an optional category.

## Waste review and stop rule

Reuse passed kernel/route evidence at its actual source boundary. The new code is
private C++; unchanged scientific inputs are enumerated, not retimed repeatedly.
The first OD observer used the wrong per-pixel precision; its successful saved
archive supplied the corrected oracle without redetection or tolerance relaxation.
A strict name check found a real null-name bug, fixed natively. Final review
replaced cancellation-prone area orientation with a robust predicate; one local
preparation was superseded and preserved, never published.38 binding objects
survived all narrow corrections. Release lookup uses UTF8 and the existing draft
ID, with no duplicate upload. Raw failures remain local; detailed evidence is in
[the closeout](benchmarks/all-five-gaps/README.md).

**Stop this batch.** New work requires a concrete user workflow or demonstrated
blocker, one finite acceptance target and source-appropriate checks. Keep this
checklist and current-task updated rather than starting another ledger/campaign.
