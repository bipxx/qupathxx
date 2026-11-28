<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Native OME-TIFF raw crop writer

Use the optional Windows x64 writer to export a calibrated crop from a
saved image or a supported image file. Keep the matching native executables,
writer DLL and manifest together in the package's `bin` directory.

```powershell
$writer = (Resolve-Path ./bin/ome-tiff-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.tif --x 20 --y 30 --width 128 --height 128 --z 0 --time 0 --channel 0 --channels 2 --writer org.qupathxx.ome-tiff-writer
```

Use `--raw image.ome.tif crop.ome.tif` for a direct image. Select a contiguous block of
up to 64 channels at one Z/T position and level zero. The destination must
be new and the pixels valid throughout the crop. The writer uses uncompressed
classic TIFF with one grayscale IFD per channel and a 512 MiB file limit.
It preserves integer sample codes up to 32 bits, Float32 and Float64 bits,
channel order, names and available XY spacing. The OME structured annotation
records the crop, source selection and native provenance. The NPY and binary
ZIP routes remain available for sample types and validity information that
this OME-TIFF profile cannot encode.

The encoder and typed ABI are AGPL-3.0-only. The encoder has no linked TIFF
codec. The OME model specifies file structure. The pinned schema, lxml and
tifffile are independent development checks.
[OME-TIFF specification](https://docs.openmicroscopy.org/ome-model/6.2.3/ome-tiff/specification.html)

## Corresponding source

Build with Visual Studio 2022, x64, toolset 14.44.35207 and Release /MD.
The included writer source and headers are sufficient for the standalone
module. The rebuild emits its own digest-bound manifest.

```powershell
cmake -S source/writer/plugins/ome_tiff_writer -B ome-tiff-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build ome-tiff-writer --config Release --target qpx_ome_tiff_writer
```

The retained native source and dependency archives are identified in
`HOST-SOURCE-BASE.json`. Extract the first-party source archive, apply
`source/host-delta` and verify `source/HOST-SOURCE-INPUTS.sha256`. Configure the
retained Windows profile with project storage, interchange and format plugins
enabled and Python disabled. Build `qupathxx_region` and `qupathxx_format_import`.

`PACKAGE.json` identifies the package files. Close the executables before
removal and preserve pre-existing DLLs, manifests, projects and exports.

## Plain TIFF scalar exchange

Use `org.qupathxx.tiff-writer` for one selected scalar channel at one Z/T
position. The output is an uncompressed, top-left, min-is-black classic TIFF
with one directory and a 512 MiB limit. It preserves signed and unsigned
8-, 16-, 32- and 64-bit integer samples and the exact Float32 and Float64 bits.
The file carries scalar data and XY resolution. Use the OME profiles for
channel names, Z/T metadata or provenance.

For calibrated input, the writer stores pixels per centimetre as unsigned
rationals in `XResolution` and `YResolution`. The stored pitch is within
1e-8 relative error of the effective input pitch. Readers that convert the
rationals to floats may round again. When both pitches are unknown, the writer
uses unitless resolution with a 1:1 aspect ratio. A single known axis or a pitch
outside the representable resolution range causes the export to fail before
publication. The crop must be fully valid and the destination must be new.
[TIFF 6.0 specification](https://www.itu.int/itudoc/itu-t/com16/tiff-fx/docs/tiff6.pdf)

The raw TIFF writer profiles refuse sources with an attached transparency
SubIFD. Saved-project PAM export carries that mask as display alpha. Raw
NumPy export retains the stored component samples.

Build the separate AGPL-3.0-only module and its manifest without a TIFF codec.

```powershell
cmake -S plugins/ome_tiff_writer -B build/plain-tiff-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_TIFF_WRITE_PLAIN=ON
cmake --build build/plain-tiff-writer --config Release --target qpx_tiff_writer
$manifest = 'build/plain-tiff-writer/Release/tiff-writer-plugins.json'
qupathxx_region.exe --format-plugins $manifest --raw-project study.qpx 1 crop.tif --x 20 --y 30 --width 128 --height 128 --channel 0 --writer org.qupathxx.tiff-writer
```

## White-is-zero scalar TIFF exchange

`org.qupathxx.tiff-white-is-zero-writer` preserves the original UInt8 or
UInt16 sample codes and writes TIFF PhotometricInterpretation 0. It accepts
one scalar plane from a native white-is-zero TIFF without ICC or transparency,
including a stored level. The writer uses the same XY resolution contract
as plain scalar TIFF. Other raw image writers refuse white-is-zero TIFF
selections because they cannot carry that polarity. Raw NumPy export remains
available for stored sample codes.

Build the optional AGPL-3.0-only module with
`QUPATHXX_TIFF_WRITE_WHITE_IS_ZERO=ON` and target
`qpx_tiff_white_is_zero_writer`. It uses image-writer ABI1 and links no TIFF
codec or color engine. Use the emitted `tiff-white-is-zero-writer-plugins.json`
with the matching host.

## Indexed TIFF exchange

Use `org.qupathxx.tiff-indexed-writer` for an indexed UInt8 TIFF crop.
It writes the original indices and the selected IFD's 768 UInt16 ColorMap
entries in component order. Calibration follows the plain scalar TIFF
contract. The matching host supports a single native TIFF plane or SubIFD.
The profile requires an 8-bit TIFF palette without ICC or an attached mask.

Build with `QUPATHXX_TIFF_WRITE_INDEXED=ON` and target
`qpx_tiff_indexed_writer`. The AGPL-3.0-only ABI1 module uses the matching
host's guarded palette data and has no bundled TIFF codec or color engine.
Use the emitted `tiff-indexed-writer-plugins.json`.

## Plain TIFF RGB exchange

`org.qupathxx.tiff-rgb-writer` stores three explicit UInt8 or UInt16 channels
in RGB order as a packed, uncompressed Classic TIFF. It uses the same XY
calibration contract as scalar TIFF. The writer accepts one stored level and
one Z/T plane from native TIFF. Known embedded ICC profiles and associated alpha cause this
profile to refuse the request. Build it with `QUPATHXX_TIFF_WRITE_RGB=ON`.

## Plain TIFF straight-RGBA exchange

`org.qupathxx.tiff-rgba-writer` stores untagged UInt8 or UInt16 RGBA as
interleaved, uncompressed Classic TIFF. `ExtraSamples=2` identifies straight
alpha, and all samples retain their original codes, including RGB beneath zero
alpha. XY resolution follows the plain TIFF scalar contract.

Select all four channels in order from one Z/T position in native TIFF or PNG.
Use `--channel 0 --channels 4` and, for a stored TIFF level, `--level N`. The
host checks TIFF alpha metadata on the base and selected IFDs. PNG channels
must be named `Red`, `Green`, `Blue`, and `Alpha`. Embedded ICC and associated
alpha are refused.

Build with `QUPATHXX_TIFF_WRITE_RGBA=ON` and use the emitted
`tiff-rgba-writer-plugins.json` with the matching host. Set
`QUPATHXX_TIFF_WRITER_BUILD_TESTS=ON` to build `qpx_tiff_rgba_writer_tests`.
Pass the built `qpx_tiff_rgba_writer.dll` path as its only argument.

## ICC-preserving TIFF RGB exchange

`org.qupathxx.tiff-icc-writer` adds the original bounded RGB profile bytes
in TIFF tag 34675. Version 1.1.0 accepts complete RGB or straight RGBA at
both unsigned depths. It carries the raw sample codes without color conversion
and writes `ExtraSamples=2` for straight alpha. TIFF inputs must carry their
own RGB profile on the selected IFD and explicitly declare unassociated alpha
for four samples. Admitted reader plugins can supply either complete layout
through the ICC capability. Associated alpha, unspecified extra samples and
grayscale profiles are outside this profile. Display color management has a
separate contract. [ICC profile embedding specification](https://archive.color.org/files/technotes/ICC-Technote-ProfileEmbedding.pdf) · [TIFF tag reference](https://libtiff.gitlab.io/libtiff/specification/coverage.html)

The plain RGB, straight-RGBA and ICC-preserving TIFF modules use AGPL-3.0-only
source and require no TIFF codec or color engine. They retain at most 128 MiB
for the channel planes preceding the last one and use the Classic TIFF 512 MiB
file ceiling. Request a new output path.

```powershell
cmake -S plugins/ome_tiff_writer -B build/tiff-icc-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_TIFF_WRITE_ICC=ON
cmake --build build/tiff-icc-writer --config Release --target qpx_tiff_icc_writer
$manifest = 'build/tiff-icc-writer/Release/tiff-icc-writer-plugins.json'
qupathxx_region.exe --format-plugins $manifest --raw-project study.qpx 1 crop.tif --x 20 --y 30 --width 128 --height 128 --channels 3 --writer org.qupathxx.tiff-icc-writer
```

For straight RGBA, use `--channels 4`. For a PNG-linked project, also pass
the ICC-capable PNG plugin manifest with `--reader-plugins`.

## Export one stored TIFF level

On the native TIFF reader, pass `--level N` with a single-raster file writer.
`--x` and `--y` refer to level-zero pixels and round down to the containing
stored sample. Width and height count samples at level `N`. For example,
`--level 2 --x 13 --y 9 --width 17 --height 11` on a 4× level starts at
stored cell `(3, 2)` and copies a 17 by 11 crop. Acquisition or project XY
pitch is multiplied by the level's downsample. The ICC writer uses the
profile on the selected IFD. The stack writers also accept one stored TIFF
level for a C/Z/T crop. Multi-level pyramid exports use a level-zero base.
[Stored-level stack export](STACK.md#export-a-stack-from-one-stored-tiff-level)

## Export one stored OME-Zarr level

The built-in NGFF 0.4 reader can supply a single stored level to a
single-raster file writer. Use `--reader ome-zarr --raw` for a direct source
or `--raw-project` for a saved link. Select `--level N` and specify the crop
width and height in stored samples. By default XY uses level-zero coordinates
and the reader maps the origin onto the selected array. Use
`--level-coordinates` to give the selected array's XY indices directly.
Fractional levels preserve their native samples and the output uses the
selected level's effective calibrated pitch. The CLI report retains the
source array's axes, units and transform. Classic TIFF records XY pitch in
resolution tags. Keep the report to recover the source grid from a TIFF crop.

The optional `org.qupathxx.ngff05` reader also supplies stored crops through
`--reader-plugins` and `--reader org.qupathxx.ngff05`, or through a saved link
with the same reader manifest. Its reader ABI uses level-zero XY, and the
report records the selected level index, effective XY pitch, and exact array
origin. For example, at 2.5×, `--x 6 --y 7` maps to stored cell `(2, 2)`.
The plugin link identifies the source store and the reader. The full source
array transform is available from the original store metadata.
