# Native truecolor PNG crop writer

Export a complete level-zero crop from three consecutive UInt8 or UInt16
channels named `Red`, `Green` and `Blue` in that order. This profile
preserves the raw RGB codes at their original depth and emits untagged
truecolor PNG. A source name confirms a channel role. The name alone
does not establish an ICC profile, transfer curve or color calibration.
The writer does not transform, rescale or add alpha to the samples.
[PNG truecolor specification](https://www.w3.org/TR/png-3/#6Colour-values)

```powershell
$writer = (Resolve-Path ./bin/png-rgb-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.png --x 20 --y 30 --width 128 --height 128 --z 0 --time 0 --channel 0 --channels 3 --writer org.qupathxx.png-rgb-writer
```

Keep the native executables, writer DLL and manifest together under `bin`.
Add the existing `--reader-plugins` prefix when the source uses an optional
reader. Use a new destination. PNG reader sources with explicit RGB names
and OME sources with three separately named channels fit this contract.
Generic or reordered channel names are refused. The writer buffers at most
128 MiB for the first two planes and uses stored DEFLATE blocks.

When both axes fit integer pixels per metre, `pHYs` carries the rounded
values. The UTF-8 `QuPathxx pitch X um` and `QuPathxx pitch Y um` fields
preserve exact known values independently. `QuPathxx raw crop` stores crop,
source selection and project provenance.
[PNG physical pixel metadata](https://www.w3.org/TR/png-3/#11pHYs)

## Corresponding source

The encoder and typed ABI are AGPL-3.0-only. The writer links no codec.
Pillow and the separately licensed native libpng reader are readback oracles.

```powershell
cmake -S source/writer/plugins/png_writer -B png-rgb-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_PNG_WRITE_RGB=ON
cmake --build png-rgb-writer --config Release --target qpx_png_rgb_writer
```

The rebuilt writer emits a manifest for its own DLL. The retained native
source and dependency archives are identified in `HOST-SOURCE-BASE.json`.
Extract the first-party source and overlay `source/host-delta` at its root.
Verify `source/HOST-SOURCE-INPUTS.sha256`, then configure the retained
Windows profile with project storage, interchange and format plugins
enabled and Python disabled. Build `qupathxx_region` and `qupathxx_format_import`.

`PACKAGE.json` identifies package-owned files. Preserve existing readers,
shared DLLs, projects and exports when removing the package.
