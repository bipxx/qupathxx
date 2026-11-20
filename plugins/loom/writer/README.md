# Native Loom 3 matrix writer

The optional Windows x64 writer exports one saved QMX as Loom 3.0.0.
The native project CLI verifies the selected association and publishes a
new file atomically. The writer and the optional Loom reader can be loaded
together under their separate provider IDs.

```powershell
qupathxx_format_import --format-plugins C:/plugins/loom/loom-writer-plugins.json project-matrix-export INPUT_PROJECT IMAGE_ID ASSOCIATION_ID NEW_LOOM org.qupathxx.loom-writer
```

`/matrix` contains feature rows by observation columns. UInt64 counts and
finite binary64 values retain their exact bits. Absent QMX entries read as zero
in the dense matrix. The UInt8 layer `/layers/qpx_stored` distinguishes absent
entries (0) from stored entries (1), including both signed zeros. Generic Loom
readers see a normal dense matrix. The optional [stored-entry Loom
reader](../SPARSE.md) restores the presence layer exactly. The native
readers use an explicit position TSV to bind coordinates to the saved image.

The row and column `ID` and `Name` arrays are ordered UTF-8 strings. The host
supplies saved observation names when the source contains them. The row
attributes also include `Type`. The global `qpx_matrix_domain` records the exact
QMX domain label. If the QMX contains embedded positions, `qpx_x` and `qpx_y`
are column attributes and `qpx_coordinate_frame` stores the exact native frame
JSON under `/attrs`. Unframed matrices omit those fields. Graphs, external
layers and other project data are outside this export.

The writer accepts at most one million rows or columns and at most 50 million
dense cells. It streams Deflate chunks with decoded matrix chunks at most
512 KiB. Configure `qpx_loom_writer` with the admitted HDF5/zlib library and ABI
inputs from the local H5AD writer source kit. Set `QUPATHXX_WRITER_INPUTS` to
`source/static-inputs` and supply the HDF5 source, generated HDF5 and zlib
header roots with `HDF5_INCLUDE`, `HDF5_GENERATED_INCLUDE` and `ZLIB_INCLUDE`.
Use Visual Studio 2022, Windows x64, toolset 14.44.35207 and Release /MD.
The build generates a manifest bound to its own DLL hash.

The adapter is AGPL-3.0-only. The independently licensed static HDF5 2.2.0
and prefixed zlib 1.3.2 inputs retain BSD-3-Clause and Zlib terms respectively,
including the original notices and matching source. The existing Loom reader
source lock identifies the BSD-2-Clause Loom reference. Loompy and h5py
are development oracles. The export runs in C++ with no Python runtime.
[Loom specification](https://linnarssonlab.org/loompy/format/)
