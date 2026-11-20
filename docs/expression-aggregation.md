# Regional expression summaries and pseudobulk

A02 reduces an existing native expression matrix over explicit captured cohorts.
Raw sums remain `uint64`, including values above 2^53. Means use binary64; empty
cohorts have sum zero and an absent mean (a blank CSV field). Sparse absence and
explicit stored zero are measured zeros and remain in the observation denominator.
No original counts, observation coordinates or ROI geometry are changed.

Consumers are the native batch CLI, installed C++ SDK and the Genes desktop
tool's **Regional summaries** tab. No Python process or runtime is needed.

## Desktop workflow

Open a project image containing a full indexed expression matrix with spatial
point associations. Open **Genes**, choose the indexed source when necessary,
and switch to **Regional summaries**. Select 1–64 area annotations on the current
plane, then choose **Use selected regions**. Edit the cohort identifiers before
running. Analysis includes every source feature, regardless of the genes shown
in the overlay; membership uses observation centres and the native ROI boundary
policy.

Regional summaries reject overlapping memberships by default. **Allow overlapping
regions** explicitly permits an observation in multiple summaries. **Use accepted
registration** explicitly selects the image's accepted registration; leaving it
unchecked uses source coordinates. Invalid or mismatched registrations fail
visibly. A retained normalization can be chosen explicitly for regional
summaries; the result shows its native value domain.

For **Pseudobulk**, enter an explicit sample, replicate and group for every
region. This mode always uses the complete raw-count source, rejects overlapping
memberships and does not apply normalization. These labels describe the supplied
cohorts; the tool does not establish biological independence or perform
differential-expression testing.

**Run aggregation** computes on a worker; **Stop** cancels it. Closing the Genes
window hides it while jobs continue to be polled. A failed or cancelled run
preserves the previous immutable preview. Results show each cohort's observation
count, exact integer sum (for counts) and mean for the selected feature index.
Empty regions show an undefined mean. Inputs changed after capture invalidate
**Keep aggregation**; run again to capture the new inputs.

**Keep aggregation** records the native recipe in the project with one undoable
change. Save the project normally. **Reopen aggregation** verifies and replays
the exact saved memberships and identity; later ROI edits do not alter that
historical cohort. **Remove aggregation** is also undoable. Kept entries are
numbered within the image; reopening one displays its cohorts and results.

Choose **Summary CSV** and **Membership CSV** paths, then use their export
buttons. Relative paths follow the shared project/last-folder rules. Both
exports use the native atomic, new-only writers: existing files and protected
project/source/recovery destinations are refused visibly. Exporting a historical
preview exports that captured result, rather than recapturing edited regions.
Both CSVs carry the same recipe/result association. Desktop requests use a
256 MiB native work allowance and the bounded contracts below.

The local frontend candidate and focused verification are recorded in the
[desktop receipt](benchmarks/desktop-expression-aggregation/README.md). This
delivery adds regional summaries/pseudobulk controls. PCA/clustering and
differential-expression controls are described in the subsequent
[complete molecular desktop guide](molecular-desktop.md).

## Create, reopen and export

Use a matrix association ID already retained on the selected project image. The
native API lists these with `expression_matrix_ids(project, image)`. A new output
project is required; the input is preserved.

```powershell
qupathxx_batch --aggregate-expression input.qpx output.qpx --image 1 --matrix MATRIX_SHA256 --spec regions.json
qupathxx_batch --verify-expression-aggregation output.qpx --image 1 --record RECORD_SHA256
qupathxx_batch --export-expression-aggregation output.qpx sums.csv --image 1 --record RECORD_SHA256
qupathxx_batch --export-expression-aggregation output.qpx members.csv --image 1 --record RECORD_SHA256 --members
```

Creation returns a JSON report containing `record` and `result_sha256`. Export
and verification replay the retained recipe through the same native reducer.
CSV and project publication are atomic and new-only. Existing destinations,
changed parents, invalid specifications and overflowing sums fail visibly.
The CLI requires export paths outside the saved project's linked inputs,
including offline stores, and rechecks those paths before publishing.
`--work-bytes` defaults to 256 MiB; `--project-bytes` bounds input/output project
files. Creation also accepts `--save-snapshot-bytes`; exports accept `--csv-bytes`.

## ROI membership

```json
{
  "schema": "qpx.expression-aggregation-spec/1",
  "kind": "regional-summary",
  "overlap": "independent",
  "frame_id": "image-level-zero-px",
  "coordinates": "source",
  "regions": [
    {"id": "tumour", "roi": 12},
    {"id": "margin", "roi": 19}
  ]
}
```

`roi` is an existing area annotation ID on the selected channel/Z/time plane.
`frame_id` must match the retained spatial frame. When a matrix has no
backed detection objects, the workflow uses its indexed coordinates if the
entire stored frame matches the current image and plane. `matrix-info` reports
the frame ID and plane under `spatial_frame`. In source mode, omit `frame_id`
to use the QMX's saved level-zero pixel frame and its channel/Z/time defaults.
On a plugin image this requires a reader-bound frame. An explicit plane must
agree with the stored plane when the ID is omitted. Legacy plugin frames and
registered-mode specifications require an explicit ID. Use
`expression_matrix_spatial_scopes(document)` to discover backed point scopes.
`channel` (default all channels), `z` and `time` (default zero) may select a plane.
Membership tests the observation centre with the existing `Roi::contains`
geometry/boundary policy, rather than spot or cell area intersection.

`independent` counts an observation in every matching region; these overlapping
regional sums must not be pooled as independent observations. `reject` fails
when a captured observation belongs to multiple requested regions. Empty regions
remain in the result. Unassigned observations are excluded explicitly.

Source mode requires identical source/ROI frames. To use a retained registration,
set `"coordinates": "registered"` and supply `"registration": "REGISTRATION_ID"`.
The native service verifies its exact captured source and target frames before
mapping centres. A source-mode request never applies a registration implicitly.
Positions outside the image are retained and tested without clamping.

Omit `features` to reduce every source feature. Regional summaries may instead
name an explicit nonempty `features` array of stable feature IDs; the result uses
source-axis order. An optional `normalization` field selects an existing A01
normalization record ID on that image. Its exact raw parent and full-source QC
are verified before reducing derived values. The CSV records the raw parent,
value-source identity and explicit raw/normalized/log domain.

## Explicit observation cohorts and pseudobulk

```json
{
  "schema": "qpx.expression-aggregation-spec/1",
  "kind": "pseudobulk",
  "overlap": "reject",
  "cohorts": [
    {
      "id": "sample-a-region-1",
      "sample": "sample-a",
      "replicate": "animal-a",
      "group": "control",
      "observations": ["BARCODE_A", "BARCODE_B"]
    },
    {
      "id": "sample-b-region-1",
      "sample": "sample-b",
      "replicate": "animal-b",
      "group": "treated",
      "observations": ["BARCODE_C"]
    }
  ]
}
```

These labels are illustrative; supply actual sample/biological-replicate
metadata. The native service joins observation IDs exactly, refuses missing or
duplicate IDs and retains source-axis memberships. Pseudobulk requires the full
raw integer feature universe, disjoint cohorts and nonempty sample, replicate
and group labels. A replicate ID cannot change sample/group between columns.
Multiple regions of one replicate retain that same replicate identity.
Normalized/continuous input, selected-feature pseudobulk and implicit replicate
inference are refused. A single-mouse spatial demo cannot establish independent
biological replicates or differential-expression acceptance.

Regional summaries can also use explicit observation cohorts. ROI cohorts may
carry `sample`, `replicate` and `group` metadata and use `kind: pseudobulk` when
the same raw/disjoint/full-universe requirements hold. Empty pseudobulk columns
remain explicit; downstream methods must handle their insufficient information.

## Saved SpatialData polygon cohorts

`polygon_cohorts` can select observations by their linked numeric project
object IDs. Use `project-matrix-polygon-links` to find those IDs. Select the
owned matrix association created by `spatialdata-table-attach`.

```json
{
  "schema": "qpx.expression-aggregation-spec/1",
  "kind": "regional-summary",
  "overlap": "reject",
  "polygon_cohorts": [{"id": "region-a", "polygons": [2, 7, 12]}]
}
```

Choose one selection mode per specification. Polygon selection follows verified
saved links in the current image frame and can run with the original SpatialData
store offline. The service refuses missing links, changed polygon provenance and
duplicate IDs within a cohort. The existing overlap and pseudobulk rules still
apply. Reopening an aggregation uses the captured source-axis membership.

## Native service and persistence

`expression_aggregation.hpp` exposes `expression_observation_cohort`,
`expression_region_cohorts` and `aggregate_expression`. The immutable result
contains feature metadata, feature-major cohort sums, exact memberships, labels,
value domain and identities. `mean(feature, cohort)` returns an optional value.
The pseudobulk count buffer is a feature-by-cohort matrix with explicit
replicate associations, ready for a later native molecular method.

`expression_aggregation_workflow.hpp` owns specification interpretation and the
project create/replay operations. The CLI only parses arguments and invokes
these services. Call expensive matrix IO/reduction/replay from a native worker
when integrating a GUI. APIs accept cancellation pointers and recheck source
currentness before returning or publishing exports.

`keep_expression_aggregation` stores one undoable, chunked
`qpx.expression-aggregation/1` recipe against the existing matrix association.
It records exact captured source indices, selection provenance, labels,
preprocessing and result identity; it does not copy a normalized matrix or embed
gene sums in document metadata. Capture
`expression_aggregation_open_request(project, image, id)` on the owner, then
call `open()` on a worker. Replay recomputes and verifies exact saved identity,
including after an owned sidecar Save As. Work/batch choices do not enter that
identity. Later ROI/registration edits do not change a historical captured cohort;
create a new aggregation to select against edited geometry.

The initial bounded contract is at most 64 cohorts, 65,536 total memberships
(including overlaps), 768 KiB canonical recipes and 16–1024 MiB accounted work.
Some workflows need more than the minimum to retain results and read buffers.
Only the feature-by-cohort result is dense; observations-by-features remain
sparse and disk-backed. Accounted work is a conservative reservation, not an
allocator/RSS or throughput claim. Existing metadata/project quotas still apply.

The results CSV contains feature IDs/indices, cohort/sample/replicate/group IDs,
observation counts, explicit value domains, exact sums, means and recipe/result
identities. The membership CSV links every cohort to exact observation IDs and
source-axis indices using the same record ID. Keep both when exporting a cohort
analysis. All scientific interpretation remains native C++.
