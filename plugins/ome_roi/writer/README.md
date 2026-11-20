# OME 2016-06 ROI writer

This optional native module encodes typed image-pixel rows as a standalone
OME 2016-06 document. Each row produces one ROI and one shape. The supported
shapes are Point, Line, Rectangle, Ellipse, Polygon with a single unclosed
shell, and Polyline. A row can carry a name, an opaque stroke RGB, a lock,
and zero-based C/Z/T. An unspecified axis is omitted. Decimal output
retains binary64 precision for readers using the OME model's double APIs.

The separate writer entry takes host-owned rows and a synchronous byte
sink. The writer bounds shape counts, coordinate counts, text and output
bytes and checks cancellation. Bytes are borrowed for the duration of
the sink call. The host must stage output, discard it on failure and
publish it with protected new-file semantics after success.

This source-level milestone validates the writer ABI, pinned schema and
existing native import. Manifest admission, projection from saved project
annotations and file publication are still in progress. Host projection
will own target frame and plane validation and rejection or explicit
reporting of unsupported geometry, hierarchy and metadata.

Configure this directory with CMake and build `qpx_ome_roi_writer`.
Set `QUPATHXX_TEST_OME_ROI_WRITER=ON` to build the native probe and pass
it the writer DLL path and a fresh output XML location.
[OME schema and terms](../reference-lock.json) ·
[Local verification](../../../docs/current-task.md#in-progress---export-saved-pixel-annotations-as-ome-roi-xml)
