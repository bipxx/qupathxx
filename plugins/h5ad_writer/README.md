# Native AnnData H5AD writer

The optional native encoder creates an AnnData file with a CSR `X`.
The caller supplies observation and feature rows in order, unique stored
cells ordered by observation and feature, and optional spatial XY pairs
in observation order. The file preserves exact UInt64 counts or finite
binary64 values and stored zero entries. It writes UTF-8 axis IDs and
names, feature types, and the supplied continuous domain at
`uns/qpx_matrix_domain`. The optional positions are stored at
`obsm/spatial` with the saved native frame JSON at
`uns/qpx_coordinate_frame`. Both fields are omitted for a QMX without
embedded positions. The profile exports the selected QMX only, so project
objects, backed point detections, and original AnnData layers or embeddings
outside that QMX are outside the export. Downstream consumers can parse
the supplied frame JSON to interpret the coordinates.

Build output includes `h5ad-writer-plugins.json`. Use the matching
Windows native CLI to export an attached matrix.

```powershell
qupathxx_format_import --format-plugins C:/plugins/h5ad/h5ad-writer-plugins.json project-matrix-export INPUT_PROJECT IMAGE_ID ASSOCIATION_ID NEW_H5AD org.qupathxx.h5ad-writer
```

To reattach a framed native export, use a host with `matrix-project-index-h5ad`
and the original saved image. The command verifies the embedded frame and the
requested value domain, then indexes the existing XY array and sparse `X`.
Use `raw-counts` for counts and the original domain label for continuous data.

```powershell
qupathxx_format_import matrix-project-index-h5ad export.h5ad INPUT_PROJECT IMAGE_ID restored.qmx raw-counts
qupathxx_format_import matrix-attach INPUT_PROJECT IMAGE_ID restored.qmx FILE_SHA256 NEW_PROJECT
```

The `file_sha256` comes from the index report. This route uses the existing
native H5AD reader and its QMX catalogue mapping. It keeps axis IDs while
feature names and types are reconstructed by that mapping, and observation
display names remain outside the QMX profile. Use the general H5AD import for
external files that require a caller-supplied frame or different dataset keys.

The encoder creates a new staging file, and the host publishes only to a
new, unprotected destination. The profile caps each axis at two million
rows, stored entries at fifty million, and published output at 4 GiB.
The host uses a disk-backed transpose capped at 2 GiB. Allow additional
space for the staged output and the atomic publication copy. Unicode
staging uses the pinned HDF5 build's default UTF-8 path handling.

Configure this target using the retained FP04 SDK, its exact HDF5 source
and generated headers in `HDF5_INCLUDE` and `HDF5_GENERATED_INCLUDE`, and
its paired prefixed zlib headers in `ZLIB_INCLUDE`. Build Release on
Windows x64 with MSVC 1944. `QUPATHXX_TEST_H5AD_WRITER=ON` adds the writer
and native reader probes. Run the independent verifier with the pinned
development AnnData environment. The module and probes use C++.
The adapter is AGPL-3.0-only. It links the pinned static HDF5 2.2.0 and
prefixed zlib 1.3.2 inputs under their retained BSD-3-Clause and Zlib
terms. AnnData and h5py are development oracles. A distribution must
include matching source and the original applicable notices.
[AnnData on-disk specification](https://anndata.readthedocs.io/en/stable/fileformat-prose.html) ·
[Local checks](../../docs/current-task.md#in-progress---export-saved-sparse-matrices-as-anndata-h5ad)
