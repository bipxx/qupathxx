# Native straight-alpha PNG crop writer

Export a complete UInt8 or UInt16 RGBA crop from a PNG opened by the native
`org.qupathxx.png` reader. The writer preserves the four sample codes in order,
including RGB at zero alpha and intermediate alpha values. It emits untagged
truecolor PNG with straight alpha and records the crop, source and writer
identities in `QuPathxx raw crop`. Standard `pHYs` and exact per-axis pitch
text carry available calibration.

```powershell
$reader = (Resolve-Path ./png-reader/reader-plugins.json).Path
$writer = (Resolve-Path ./bin/png-rgba-writer-plugins.json).Path
./bin/qupathxx_region.exe --reader-plugins $reader --format-plugins $writer --raw source.png crop.png --x 20 --y 30 --width 128 --height 128 --channels 4 --writer org.qupathxx.png-rgba-writer
```

Use `--raw-project study.qpx 1` in place of `--raw source.png` for a saved
image bound to that reader. Use a new destination. Ordered channels must be
`Red`, `Green`, `Blue`, and `Alpha`. Alpha association comes from the admitted
PNG reader source profile. The first three planes share a 128 MiB buffer,
and the writer streams the fourth plane through the existing image writer ABI.

## Corresponding source

The encoder and ABI are AGPL-3.0-only. The encoder links no codec. The separate
PNG reader package carries its own build inputs and notices. The companion
archive, manifest digest and module identity are recorded in `SOURCE.json`.

```powershell
cmake -S source/writer/plugins/png_writer -B png-rgba-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_PNG_WRITE_RGBA=ON
cmake --build png-rgba-writer --config Release --target qpx_png_rgba_writer
```

The rebuild supplies its own digest-bound manifest. The matching native host
source and dependency archives appear in `HOST-SOURCE-BASE.json`. Apply
`source/host-delta` to the unpacked first-party host source and verify
`source/HOST-SOURCE-INPUTS.sha256`. Configure the retained Windows profile
with Python disabled.
