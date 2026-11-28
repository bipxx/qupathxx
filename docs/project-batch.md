# Project batch processing

The native batch API runs archived ROI OD/stain means, tissue detection or cell
detection over a frozen project snapshot. Each completed image publishes a
separate `.qpxproj` checkpoint with its source objects, existing archives, new
results and an embedded measurement CSV. Open that checkpoint in the existing
viewer to inspect results. The source project is never modified by a batch.

When a project image has saved source verification, a batch checks it before
processing that image's objects or reusing its checkpoint. A changed image
requires reviewed adoption. With `--continue-on-error`, other selected images
can still finish or reuse their own checkpoints.

## Native executable

`qupathxx_batch` builds even with Python and the GUI disabled. Windows wheels
install it beside `_native` and the reader/geometry runtime libraries.
Repeat `--reader-plugins ABS_MANIFEST` before the command to configure
independently installed reader packs for a project with mixed source formats.

```powershell
qupathxx_batch study.qpxproj results --kind tissue --continue-on-error
qupathxx_batch study.qpxproj results --kind cells --image 4 --object 9
qupathxx_batch --export-csv results/image-.../....qpxproj measurements.csv
```

`--help` lists selection, stain/white, threshold, existing pyramid level, tile,
publication and byte-limit flags. Default selections are all annotation area
ROIs, ordered by image and object ID; explicitly selected object IDs can have
other object kinds. A selection with no object IDs selects all matching areas
in that image. It cannot express an intentionally empty object set. `--object`
requires exactly one `--image`. Default OD measurement does not depend on the
stain basis; stains/tissue/cells use the supplied model. The CLI default is an
explicit approximate H&E basis, printed by `--help`; supply appropriate vectors
for the acquisition. `--normalized` requires all nine already normalized basis
components and preserves their exact values.

Stdout is JSONL: one `qpx.batch-image/1` event per attempted image, followed by
`qpx.project-batch/1`. Setup/argument exceptions use `qpx.batch-error/1` on stderr.
Exit codes: 0 success, 1 failed or partially successful batch, 2 setup/argument
error, 130 cancellation. Ctrl+C cancels at native checkpoints; a decoder call
already in progress must return before cancellation can finish. Initial CLI
project opening and snapshot capture precede the batch cancellation loop.

## Python and C++

For original-source nominal RGB cell detection, set `cell_nominal` and reuse
the typed detector parameters in `grid_cells`:

```python
import qupathxx as q

project = q.Project.open("study.qpxproj")
transform = q.StainTransform([[.65, .70, .29], [.07, .99, .11]])
sampling = q.NominalCellRoiSampling()
sampling.downsample = 1.5
sampling.context_x = sampling.context_y = 0
options = q.ProjectBatchOptions()
options.kind = q.ProjectBatchKind.CELLS
options.cell_nominal = sampling
parameters = q.GridCellParameters()
parameters.threshold = .4
parameters.min_nucleus_area = 16
parameters.max_nucleus_area = 512
options.grid_cells = parameters
request = q.ProjectBatchRequest(project, transform, options=options)
report = q.run_project_batch(request, "nominal-results")
```

Supply a stain basis appropriate to the acquisition; this example uses the CLI
default H&E basis. Request capture copies the options. Each selected ROI
resolves its own enclosing source rectangle and image calibration through
`CellRequest.for_nominal_roi`; its fractional ROI geometry remains unchanged.
`NominalCellRoiSampling` is mutable configuration, while `NominalCellSampling`
is the readonly fixed-source descriptor returned by the resulting requests and
records. The two types have different purposes.

The same workflow runs through the existing executable:

```text
qupathxx_batch study.qpxproj nominal-results --kind cells --cell-algorithm nominal --cell-nominal-downsample 1.5 --cell-nominal-context 0,0 --threshold .4 --grid-min-area 16 --grid-max-area 512
```

Use `--image ID --object ID` for a single target. Nominal mode shares `--grid-*`
detector controls, including `--grid-units px|um`; typed flags work before or
after nominal flags. It rejects area-grid sampling and legacy algorithm, level,
tile or physical-area flags. Downsample must be a finite positive decimal;
each context axis is 0..4096 output samples. Defaults are downsample1.5 and
32 samples of context per axis. The context0 example matches the pinned fixture;
choose detector context appropriate to the intended workflow.

Sampling and typed detector parameters enter the batch recipe. Existing QCL6
checkpoints, sampled-input hashing, interruption/resume and typed CSV are reused.
Changing source pixels or sampling prevents reuse. Inactive legacy thresholds
are canonicalized only for this new mode, so equivalent Python/CLI requests do
not miss resume solely because the shared CLI threshold flag also sets unused
legacy values. Existing recipe identities remain unchanged. See the
[local batch/CLI receipt](benchmarks/nominal-cell-batch-293/receipt.json).

In ImGui, choose **Cells** in **Project batch**. With **Use image analysis
settings** enabled, the batch inherits the inspector's nominal sampling and typed
detector settings. To configure the batch separately, disable that checkbox,
enable **Nominal RGB cell grid**, and enter its downsample/context and detector
parameters. Enabling nominal sampling clears the explicit count-grid choice.
Changing workflows clears the inactive nominal option before capture. The open
project remains unchanged; use its independent checkpoints to inspect results.
The [desktop receipt](benchmarks/nominal-cell-frontends-294/receipt.json) covers
two-image execution and resume. For OD-sum detection, the existing GUI captures
an identity stain basis; stain-channel detection uses the configured vectors.
Recipe identity and saved metadata preserve the basis actually used.

```python
from pathlib import Path

import qupathxx as q

project = q.Project.open("study.qpxproj")
transform = q.StainTransform([[.65, .70, .29], [.07, .99, .11]])
options = q.ProjectBatchOptions()
options.kind = q.ProjectBatchKind.TISSUE
options.failure = q.ProjectBatchFailure.CONTINUE
request = q.ProjectBatchRequest(project, transform, options=options)

job = q.ProjectBatchJob()
job.request(request, "results")
# Call poll() on the model owner thread while other work continues.
status = job.wait()
report = job.result
for image in report.images:
    if image.state in ("saved", "reused"):
        destination = Path(image.path + ".csv")
        if not destination.exists():
            q.save_batch_checkpoint_csv(image.path, str(destination))
```

`run_project_batch(request, directory)` is synchronous and releases the Python
GIL. `ProjectBatchJob` uses a native worker; request capture, polling, result
access and controller destruction belong on the owner thread. Its request is
retained there until the worker ends. `wait()` holds the GIL while waiting so
owner-side release of captured model data remains safe; use polling to allow
other Python threads to continue. No Python callback executes on the worker.
The C++ synchronous API additionally accepts an atomic cancellation flag and
native per-image callback. An async controller's `cancel()` is nonblocking;
its destructor cancels and joins. Reports retain strings/counts, not documents.
If cancellation reaches the worker before output-directory creation, its
in-memory terminal report has an empty `report_path` and creates no output.
Once a plain output directory has been established, the worker writes its
terminal audit after cancellation without publishing another image result.

`ProjectBatchSelection` provides `image_id` and `object_ids`. Default capture
limits are 10,000 images, 100,000 source objects and 256 MiB logical snapshot
payload. Duplicate image selections reject; duplicate explicit object IDs
collapse. Requests preserve geometry/classes/calibration/archives even if the
live source is later edited or removed. Linked image pixels are read when the
worker runs; the request does not freeze external files.

## Transactions and restart

Only one writer uses an output directory at a time, enforced by a native
exclusive `.qupathxx-batch.lock`. Image work occurs in exclusively created,
marked private work directories. A saved image is a SQLite transaction containing
canonical data, CSV and checkpoint metadata. It publishes to a new versioned
filename without replacing prior artifacts. Cancellation or per-image failure
publishes no partial image. Previously completed images remain available.
Stop-on-error is the default; continue-on-error produces a `partial` report.
A separate uniquely named terminal JSON report records completed/failed images.
An audit write failure makes the overall report failed even if images saved.

Restart is enabled by default. The request key includes the frozen input
project serialization, model, all algorithm parameters and native build/runtime
environment. For candidate checkpoints, a digest-only tile pass recomputes the
exact requested RGBA input streams before reuse. Changed linked pixels create
a new checkpoint. Reuse also checks metadata/CSV and canonical project data
SHA-256 checksums and configured result limits. Missing/corrupt/edited matching
checkpoints fail explicitly rather than being silently replaced. `--no-resume`
recomputes and publishes a separate artifact. Ordinary project saves remove the
completion marker transactionally; edited results are no longer reusable.

These checksums detect accidental changes, not malicious tampering. Input
digests describe the algorithm's decoded tile streams, including bounding-box
pixels outside the ROI; they do not hash an entire slide or establish that all
decoder dependencies remained unchanged during a read. Reuse is conservative:
changing capture revision, build or input archive timing can require recompute.

Each checkpoint project retains the image's captured source verification, when
present. Reviewed relinking uses that baseline, and resume includes it in the
captured input identity.
The checkpoint also retains the captured project metadata, class definitions
and ordered class defaults. Those fields are included in the checkpoint seal
and count toward the materialization budget.

For a saved project, the captured project directory resolves relative links
during batch isolation. The final checkpoint retains its own copies of owned
expression assets and can reopen them after the input project moves.
For an unsaved project, pending owned assets are staged in the temporary batch
project and reclaimed once their readers close. A restart can reclaim marked
scratch containing only recognized managed asset files.
Resume verifies checkpoint-owned expression files against their recorded
identity. A missing or altered file fails reuse. Restore the exact file or run
into a new output directory to create a fresh checkpoint.

Each checkpoint CSV contains only records generated by that batch image, with
the existing native ROI/tissue/cell table columns plus five `batch_*` context
columns for source project identity/generation/revision and image ID/name.
Empty selections produce a header with no invented measurements. CSV is inside
the committed checkpoint. Extraction verifies checksums and publishes to a new
file. It preserves every existing destination, including image dependencies
and aliases, and refuses destinations inside a captured source directory.

## Resource and failure boundaries

The worker materializes one image at a time from a bounded save snapshot. Defaults
are 512 MiB conservative materialization charge, 256 MiB generated archive
payload, 64 MiB CSV and a 1 GiB checkpoint file. Tissue/cell work buffers retain
their own validated limits. Optional cell object publication additionally checks
available materialization space. `checkpoint_limit` limits SQLite page count;
journals, private input files and terminal audits consume additional disk.
Up to 64 MiB is allowed for the terminal report.

These are payload/work limits, not a process RSS cap. The already-open source
model, immutable snapshot blocks, one writable image, table snapshots, encoded
archives, SQLite page cache and buffers can coexist. The CLI initially loads
the complete input project model; it does not stream a catalog from storage.
Snapshot capture scans selected objects and must run on the owner thread.
Restart still reads the selected tile streams and verifies checkpoint content;
it skips expensive analysis, not all I/O. A corrupted matching checkpoint is a
failure requiring explicit recovery/recompute policy from the caller.

Normal completion cleans only known files in its own marked work directory.
Abrupt termination can leave private work directories; restart ignores them.
Automatic abandoned-work cleanup, portable/distributed workers and complete
M6 workflow parity remain unfinished. The desktop launcher and managed live
scripting are implemented within their documented scope.
Windows publication uses write-through move; no cross-platform power-loss
durability claim is made. The GUI, Python and original project remain the
authorities for their own live mutable state.


## Validation and measured scope

The installed Windows GUI wheel passes 22 focused batch cases: all three
workflows, direct-kernel/independent CSV comparisons, preserved old archives,
empty headers, selected IDs, frozen model lifetime, owner collection, changed
linked pixels, checkpoint/CSV/data corruption, ordinary-save invalidation,
stop/continue, budget failures, concurrent-output rejection, native Unicode CLI
and repeated publication, coarse-grid independent hashes, optional cell object
publication and viewer reopening. Native tests additionally cancel from an
image-completion callback and verify restart reuses that image while processing
the remainder. Existing algorithm tests establish the numerical kernels; these
batch tests establish composition and storage behavior.

The synthetic benchmark uses 16 embedded 512x512 images, one tissue ROI each,
and 100000 background detections in the first image. The frozen capture charges
51343612 logical bytes; p95 capture is 3.129 ms over 20 captures. Native submit
is 0.0458 ms and maximum sampled poll 0.0182 ms. Processing saves 16 checkpoints
(total 24281088 bytes) in 1377.46 ms; verified restart takes 938.20 ms. During a
separate recomputation with all 100001 objects selected/visible, viewer p95 CPU
frame work is 16.85 ms, maximum 17.25 ms, and the concurrent batch takes 2289.69
ms. Overlay payload is 3675040 bytes and tile GPU payload 1048576 bytes.

These measurements cover one warm synthetic workload on Windows 11 with an
RTX 4090. CPU frame work excludes presentation wait and does not establish a
refresh rate. Capture includes the object scan; the metric is not an O(1)
capture claim. Logical charges are not process RSS. Restart retains substantial
serialization, materialization and verification work. Real-slide throughput,
long-running RSS stability and broader failure/power-loss campaigns remain
unverified. [Raw benchmark](benchmarks/project-batch-view-windows.json) records
exact native and source hashes and the complete workload.


The final installed GUI wheel regression passes 1081 Python cases with two
existing Windows file-symlink permission skips in 247.04 s. Native full/core/
minimal suites pass 32/31/31; a separate storage-disabled build compiles the CLI
and passes the focused batch/digest/storage-rejection check. Source fingerprint
verification is included in the full installed-wheel run. The benchmark above
uses that same native artifact. The full M0-M7 goal remains active.


## Desktop launcher

Open **Batch...** in the toolbar. Choose ROI means, tissue or cells; enter an
output directory and choose all matching area objects across the project or
only selected objects in the active image. Empty selected scope is an error,
so it never silently expands to every object. Choose Stop or Continue for an
image error and whether matching checkpoints may be reused. Cell publication
creates objects in output checkpoints, keeping the current project unchanged.

By default, the launcher takes the current Region analysis, Tissue and Cells
settings, including white/stain vectors, when Run is pressed. The panel can
instead use a separate preset. Python can supply the full typed preset with
`GuiOptions.batch_options`, plus `batch_output_directory` and
`batch_selected_objects`. The optional parameter object is copied before a
managed viewer releases the GIL. Later parameter edits do not alter a run.

```python
options = q.GuiOptions()
options.batch_output_directory = "results"
preset = q.ProjectBatchOptions()
preset.kind = q.ProjectBatchKind.TISSUE
preset.failure = q.ProjectBatchFailure.CONTINUE
preset.tissue.threshold = 0.45
options.batch_options = preset
q.show(project, options=options)
```

Run with **Ctrl+Alt+B** and cancel with **Ctrl+Alt+Shift+B**, or use the panel
buttons. The panel shows phase, completed/total images and objects, saved/reused/
failed counts, the report path and the first 20 per-image results. The complete
structured report retains every image. Closing the panel leaves the job running;
use Batch running... to reopen it. Closing/returning from the viewer cancels
unfinished work, waits for the current native operation to settle and returns
its terminal report. Completed checkpoints remain usable. Scripts can inspect
`GuiReport.batch_state`, `batch_error` and `batch_result` after the viewer returns.

The GUI captures one native frozen request on its owner thread; source pixels,
analysis, hashing, checkpoint/CSV writing and restart verification run in the
existing batch worker. Selection and active image changes after submission do
not change the captured scope. No result is published back into the displayed
project, including after a workspace replacement. Both classic `show(project)`
and managed `show(session)` use this launcher and the same worker API as Python
and the standalone CLI. Capture cost and bounded snapshot bytes remain explicit;
this does not claim zero cost on the owner thread or a whole-process memory cap.

Readiness-gated GUI replay adds `RUN_BATCH_KEY`, `CANCEL_BATCH_KEY` and
`GuiInputWait.BATCH_FINISHED`. The wait means that an accepted run has reached
any terminal state, including failed/partial/cancelled; it does not imply success.
Preflight errors that prevent a run are exposed through `batch_error` and do not
satisfy that readiness condition. A finite run that ends before completion
cancels the job, so tests/scripts requiring completion should use the readiness
gate rather than guessing a number of frames.


The desktop launcher is checked on a synthetic embedded 512x512 image containing
100000 background detections, one source area annotation and 100001 selected
objects. A run captures 39524152 logical snapshot bytes in 3.837 ms and writes
one independent checkpoint in 777.31 ms. The 55-frame trace measures 17.049 ms
p95 CPU frame work and a 220.86 ms maximum, including cold frames. Overlay payload
is 3675040 bytes and tile payload 1048576 bytes. The existing GuiReport timer,
which excludes the first ten direct-document frames, records 16.722 ms p95;
it must not be substituted for the complete-frame measurements.

The readiness gate ends this benchmark after completion and three additional
logical frames, rather than appending a long idle capture. Setup/object creation
and screenshot readback are outside the timed frame phases. This is one synthetic
Windows/RTX 4090 workload, not a vendor-slide throughput claim, process memory
cap or proof of the 16.7 ms target. The [workload record](benchmarks/gui-batch-windows.json)
identifies the native binary/source and measurement scope; the [complete phase
trace](benchmarks/gui-batch-frames-windows.json) includes every rendered frame.
The cold maximum and broader M2/M7 workloads remain open.

Thirteen focused installed-wheel desktop cases pass, and the full/core/minimal
native suites pass 33/32/32. A framebuffer regression verifies that clicking the
slide cannot raise the full-screen workspace over the batch window. The
launcher/result summary is also visually inspected. Native batch checkpoints,
CSV validation, failure policies and restart tests remain shared with the existing
engine tests. Source object/archive isolation does not disable ordinary GUI
camera/display preference publication.


Final packet 57 validation: 1158 installed-wheel Python cases pass with two
existing Windows symlink permission skips (268.18 s); native full/core/minimal
suites pass 33/32/32. Public stubs match and strict mypy accepts the typed fixture
and both workflow examples. The final launcher is visually inspected and its
focus regression passes. The matching source/native-identified benchmark records
3.837 ms capture and 17.049 ms all-frame p95 with a 220.86 ms cold maximum.
The full project goal and all unfinished M0-M7 requirements remain active.

## Multi-stage pipeline DAG (O04)

Use `qupathxx/pipeline_dag.hpp` to declare native C++17 stages with explicit
dependencies and typed file, batch report, JSON or digest inputs and outputs.
`run_pipeline_dag` validates the graph and runs ready stages in stage ID order.
`PipelineStage::from_project_batch` and `from_pixel_batch_recipe` call the
existing native batch runners and expose the `batch_report` artifact for wiring
to downstream stages. Partial batch reports fail the stage by default.
Declare additional source files, files referenced by a recipe, or a digest of
captured project data and selection in `extra_inputs` to bind them to replay.

Stages default to one attempt. `PipelineRetryPolicy` allows up to 16 attempts
with capped exponential backoff and an opt-in for system I/O errors. The audit
records each attempt and its scheduled delay. `ContinueIndependent` proceeds
with independent stages after a failure and skips stages with failed dependencies.

The engine locks the output directory and atomically saves a sealed
`stages/<stage_id>/checkpoint.json` after verifying outputs and rechecking file
inputs. Write stage-owned outputs into the fresh attempt directory supplied in
the executor context. `Resume` reuses verified matching checkpoints and
recomputes stale branches. `StrictReplay` requires verified matching checkpoints,
and `refuse_stale_checkpoint` makes `Resume` reject stale keys. `Recompute`
starts fresh attempts. Corrupt checkpoints, changed pinned inputs and missing
or tampered artifacts during reuse produce explicit errors.

`PipelineDagJob` submits, polls, waits for and cancels native runs. Cancelling
before startup creates no output directory. Once locked, the engine retains
committed stage checkpoints and writes a terminal `pipeline-run-<token>.json`
audit on cancellation. Executors can check their cancellation flag, and retry
waits poll it at intervals of at most 10 ms.
