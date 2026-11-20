# Native TIFF label writer

Export the label raster from a saved and replayable label analysis record.
The native host verifies the source and record, restores exact source codes,
and atomically publishes a new TIFF.

```powershell
$writer = (Resolve-Path ./tiff-label-writer-plugins.json).Path
qupathxx_labels --format-plugins $writer --export-labels study.qpx selected-labels.tif --image 1 --record RECORD_SHA256 --format tiff
```

`qupathxx_batch` accepts the same label command. Supply the appropriate
`--reader-plugins ABS_MANIFEST` if replay uses a plugin reader. Keep a
reader DLL and any host-shared dependencies at their admitted paths.

The output is a single top-left, little-endian, uncompressed classic TIFF
plane covering the saved crop. Zero is background. The writer selects
UInt32, UInt64, Int32 or Int64 losslessly from the native label code range.
The limit is 512 MiB including the TIFF metadata. Standard X and Y
resolution tags carry calibrated pixels per centimetre when both axes
are available. The exact micrometre pitches, crop, plane, result and input
identities, and original NGFF description when present are in the ASCII JSON
`ImageDescription`. Use the existing QPLM1 route for native lossless
archival replay. Reading this TIFF as a raw image retrieves the exact values.
The existing unsigned TIFF mask import accepts its existing UInt8/16/32
profile and still requires explicit import frame information.

Build `qpx_tiff_label_writer` with Visual Studio 2022, Windows x64, toolset
14.44.35207 and Release /MD. The optional module and format ABI sources are
AGPL-3.0-only. The encoder uses no TIFF codec library or language runtime.
The separately licensed libtiff and tifffile were used as readback oracles.
[TIFF specification](https://libtiff.gitlab.io/libtiff/specification/index.html)
