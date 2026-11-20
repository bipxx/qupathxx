# Native AnnData H5AD writer

The optional native encoder creates an AnnData file with a CSR `X`.
The caller supplies observation and feature rows in order, unique stored
cells ordered by observation and feature, and optional spatial XY pairs
in observation order. The file preserves exact UInt64 counts or finite
binary64 values and stored zero entries. It writes UTF-8 axis IDs and
names, feature types, and the supplied continuous domain at
`uns/qpx_matrix_domain`. The optional positions are stored at
`obsm/spatial`. AnnData does not define the application's registration
or unit contract for those coordinates.

The encoder reads bounded pages and creates only a new staging file. The
current source probe uses an absolute ASCII staging path. Admission,
protected project publication, and projection of saved frame and other
project metadata are still in progress.

Configure this target using the retained FP04 SDK, its exact HDF5 source
and generated headers in `HDF5_INCLUDE` and `HDF5_GENERATED_INCLUDE`, and
its paired prefixed zlib headers in `ZLIB_INCLUDE`. Build Release on
Windows x64 with MSVC 1944. `QUPATHXX_TEST_H5AD_WRITER=ON` adds the writer
and native reader probes. Run the independent verifier with the pinned
development AnnData environment. The module and probes use C++.
[AnnData on-disk specification](https://anndata.readthedocs.io/en/stable/fileformat-prose.html) ·
[Local checks](../../docs/current-task.md#in-progress---export-saved-sparse-matrices-as-anndata-h5ad)
