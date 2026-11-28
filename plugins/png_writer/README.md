# Native grayscale PNG crop writer

See the [truecolor profile](RGB.md) for explicit Red, Green and Blue channels.

The optional Windows x64 writer exports one unsigned 8- or 16-bit channel
from a complete level-zero crop at one Z/T position. Select the channel
and a new output file. Keep the native executable, writer DLL and manifest
together under `bin`.

```powershell
$writer = (Resolve-Path ./bin/png-gray-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.png --x 20 --y 30 --width 128 --height 128 --z 0 --time 0 --channel 1 --channels 1 --writer org.qupathxx.png-gray-writer
```

Use `--raw image.ome.tif crop.png` for direct TIFF input, or configure the
existing native reader manifest before the command for an optional reader.
The PNG uses grayscale samples at their original depth, without rescaling,
a palette or a color transform. It is limited to 512 MiB. The writer uses
stored DEFLATE blocks and links no codec.

`pHYs` records both axes when representable, rounded to the nearest
integer pixels per metre. The `QuPathxx pitch X um` and
`QuPathxx pitch Y um` UTF-8 text fields retain the exact known pitch
values. Readers that use only `pHYs` will see the rounded calibration.
`QuPathxx channel` retains the source channel name when available, and
`QuPathxx raw crop` retains the crop, source selection and project
provenance. [PNG specification](https://www.w3.org/TR/png-3/#11pHYs)

## Corresponding source

First-party encoder code and the native ABI are AGPL-3.0-only. Pillow and
the separately licensed native libpng reader are readback oracles.

```powershell
cmake -S source/writer/plugins/png_writer -B png-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build png-writer --config Release --target qpx_png_writer
```

The rebuilt writer emits a manifest for its own DLL. The retained native
source and dependency archives are identified in `HOST-SOURCE-BASE.json`.
Extract the first-party source and overlay `source/host-delta` at its root.
Verify `source/HOST-SOURCE-INPUTS.sha256`, then configure the retained
Windows profile with project storage, interchange and format plugins
enabled and Python disabled. Build `qupathxx_region` and `qupathxx_format_import`.

`PACKAGE.json` identifies package-owned files. Preserve existing readers,
shared DLLs, projects and exports when removing the package.

## Embedded ICC PNG exchange

Use `org.qupathxx.png-icc-writer` with the [ICC reader 1.1 or later](../png/README.md#embedded-icc-reader)
and a native host that supports image writer ABI9. Select all three RGB or
all four straight RGBA channels. The crop preserves exact UInt8 or UInt16
codes, including RGB under zero alpha, and carries the original embedded ICC
profile in a standard `iCCP` chunk. The profile bytes and calibration can be
read independently of the QuPathxx provenance. The profile must fit 1 MiB.
The writer requires a complete valid crop, a new destination and a file no
larger than 512 MiB. [PNG embedded ICC specification](https://www.w3.org/TR/png-3/#11iCCP)

Build the first-party AGPL-3.0-only module with the same Windows x64 toolset
as the other PNG writers. It links no codec.

```powershell
cmake -S plugins/png_writer -B build/png-icc-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_PNG_WRITE_ICC=ON
cmake --build build/png-icc-writer --config Release --target qpx_png_icc_writer
$reader = (Resolve-Path ./png-icc-reader/reader-plugins.json).Path
$writer = (Resolve-Path ./build/png-icc-writer/Release/png-icc-writer-plugins.json).Path
qupathxx_region.exe --reader-plugins $reader --format-plugins $writer --reader org.qupathxx.png-icc --raw source.png crop.png --x 20 --y 30 --width 128 --height 128 --channels 4 --writer org.qupathxx.png-icc-writer
```

For an image saved with the matching ICC reader, replace `--reader` and the
`--raw` arguments with `--raw-project study.qpx 1 crop.png`.

The native TIFF reader can also supply the selected stored IFD's ICC
profile for direct or saved-project crops. Select all RGB channels or all four
channels when the TIFF explicitly declares unassociated alpha. PNG uses
straight alpha, so TIFF associated alpha and unspecified fourth samples are
outside this profile. Plain PNG writers refuse tagged TIFF sources to protect
their ICC context. [PNG alpha representation](https://www.w3.org/TR/png-3/#6AlphaRepresentation)

With `--level N` on a native TIFF source, the PNG stores the selected level's
effective XY pitch. Its QuPathxx provenance records the source level, its
downsample, and the actual origin on that level's grid.
[Stored TIFF crop coordinates](../ome_tiff_writer/README.md#export-one-stored-tiff-level)

Single-raster PNG export also accepts one stored level of native OME-Zarr
0.4. The PNG provenance adds the selected array's axes, units, scale and
translation alongside the crop origin. Acquisition or project XY pitch is
scaled to the selected level.
[Stored OME-Zarr crop coordinates](../ome_tiff_writer/README.md#export-one-stored-ome-zarr-level)

For an optional NGFF 0.5 reader source, PNG provenance preserves the selected
level index, downsample, array origin and reader snapshot digest. Its XY pitch
uses the effective calibrated spacing of the exported level. Use the source
store metadata for the full array transform.

## Straight grayscale-alpha PNG exchange

The optional `org.qupathxx.png-ga-writer` (ABI1, `png-grayscale-alpha-raw/1`)
exports a complete level-zero crop containing both ordered Gray and Alpha
channels from the [native PNG reader](../png/README.md). It writes PNG color
type 4 at the original UInt8 or UInt16 depth. Grayscale samples under zero
alpha, partial alpha, calibrated pitch and raw crop provenance survive export.
The writer requires a new output path and the same 512 MiB limit as the
grayscale writer. The first-party module and native ABI are AGPL-3.0-only.
The writer links no codec. The optional reader retains its own licenses.
[PNG specification](https://www.w3.org/TR/png/)

```powershell
cmake -S plugins/png_writer -B build/png-ga-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_PNG_WRITE_GA=ON
cmake --build build/png-ga-writer --config Release --target qpx_png_ga_writer
$reader = (Resolve-Path ./png-reader/reader-plugins.json).Path
$writer = (Resolve-Path ./build/png-ga-writer/Release/png-ga-writer-plugins.json).Path
qupathxx_region.exe --reader-plugins $reader --format-plugins $writer --reader org.qupathxx.png --raw source.png crop.png --x 20 --y 30 --width 128 --height 128 --channels 2 --writer org.qupathxx.png-ga-writer
```

For a saved PNG project, replace the direct input with
`--raw-project study.qpx 1 crop.png` and keep the same writer and channel
options. The generated manifest binds the module's digest.
## Indexed PNG crop exchange

`org.qupathxx.png-indexed-writer` preserves the native PNG indices,
source bit depth, palette order and exact transparency bytes. It accepts
indexed PNG at 1, 2, 4 or 8 bits through reader 1.1.0 and the matching host.
Direct and saved crop export use the standard PNG calibration contract.
The output can be decoded independently as indexed color.

Build the optional AGPL-3.0-only ABI1 module with
`QUPATHXX_PNG_WRITE_INDEXED=ON` and target `qpx_png_indexed_writer`.
Its manifest is `png-indexed-writer-plugins.json`. The writer bundles no
codec or color dependency.
