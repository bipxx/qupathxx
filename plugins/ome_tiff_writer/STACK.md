# Native OME-TIFF crop stack writer

Export contiguous Z and time selections to a new single-file OME-TIFF from a
supported raw reader or saved project. The writer emits one grayscale TIFF
directory per channel and plane, with `XYCZT` order and an OME-XML mapping in
the first directory. [OME-TIFF plane order](https://docs.openmicroscopy.org/ome-model/6.2.3/ome-tiff/specification.html#dimensionorder)

```powershell
$writer = (Resolve-Path ./bin/ome-tiff-stack-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 stack.ome.tif --z 1 --z-count 3 --time 1 --time-count 2 --channels 2 --x 20 --y 30 --width 128 --height 128 --writer org.qupathxx.ome-tiff-stack-writer
```

Counts start at the selected zero-based source indices and default to one.
Use `--raw input.ome.tif stack.ome.tif` to bypass the project. The host reads
one complete XY plane at a time. The output preserves integer samples up
to 32 bits and Float32/Float64 bits in uncompressed classic TIFF. The file
limit is 512 MiB and the writer supports up to 65,534 image directories and
64 consecutive channels.

The output uses crop-local coordinates. Available XY and Z spacing and
regular time intervals are stored in OME-XML. Crop provenance preserves
source axis indices and known physical starts. Version 1.1.0 of both stack
writers preserves complete saved timestamp selections and complete acquisition
tables as `Plane` `DeltaT` values in seconds. The selected timestamps retain
their original offset and order. OME-XML defines `DeltaT` as an XML Schema
float. The writer emits the binary64 decimal spelling so native readback
retains exact values. Readers that convert the XML value to float32 may round.
Explicit timing must fit the finite float32 magnitude range and the generated
OME-XML must fit the native reader's 1 MiB description limit. Each timepoint
must agree across all channels and Z planes for native acquisition readback.
When TIFF acquisition times vary across channels or Z planes, writers 1.3.0
preserve a complete table of selected `DeltaT` values through the optional ABI8
plane-timestamp extension. The format catalogue reports `export_plane_times`
when the callback is available. A selection with missing timestamps fails.
Earlier writers can export a subset with a common timestamp per time index.
[OME-XML plane example](https://docs.openmicroscopy.org/ome-model/6.1.0/specifications/index.html)

## Export a stack from one stored TIFF level

Use `--level N` with `--z-count` and `--time-count` on a native TIFF source
to copy a single stored level into a new OME-TIFF, BigTIFF or OME-Zarr stack.
For example, at 3×, `--level 1 --x 7 --y 4 --width 7 --height 5` copies a
7 by 5 window beginning at stored cell `(2, 1)` on every selected plane.
XY pitch includes the level's downsample. Z spacing and time coordinates
follow the usual stack contracts. The default output stores one spatial level.
Explicit crop-nearest generation can use the same crop as its base.

NGFF 0.4 and 0.5 sources also support one stored level per stack. Use
level-zero XY or, with the built-in NGFF 0.4 reader, `--level-coordinates`.
[Stored OME-Zarr stack contract](../ome_zarr_writer/STACK.md#copy-a-stack-from-one-stored-level)

The stack writers emit scalar channel planes. They refuse selections that
would discard a detected ICC profile, reinterpret associated TIFF alpha, or
store a selected straight alpha sample as a scalar channel. The check covers
every selected TIFF plane and stored SubIFD. Use the color-preserving raster
writer for its supported profiles or the raw NumPy route for component values.

## Export as OME-BigTIFF

Choose the separate OME-BigTIFF provider for 64-bit directory and strip offsets.
The provider uses the same crop, sample and calibration contract. The native
CLI uses a 512 MiB budget by default. Set `--writer-max-bytes` for an explicit
file budget up to 8 GiB. The limit covers the full file, including metadata and
alignment padding. The host still reads one complete XY plane at a time.
[BigTIFF specification](https://libtiff.gitlab.io/libtiff/specification/bigtiff.html)

```powershell
$writer = (Resolve-Path ./bin/ome-bigtiff-stack-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 stack.ome.tif --z-count 1025 --writer org.qupathxx.ome-bigtiff-stack-writer --writer-max-bytes 5368709120
```

Native callers set `RawRegionExportOptions::writer_max_bytes` for the same
budget. For classic TIFF, select the classic provider and its 512 MiB format
limit.

## Copy stored pyramid levels

Classic and BigTIFF stack writers 1.2.0 use ABI8 to copy consecutive stored
source levels. The same aligned crop contract applies to native TIFF and
OME-Zarr sources. For NGFF 0.4 the host verifies the stored pixel-center
levels. The OME-XML crop annotation records the source array grid and any
calibrated Z origin. The writer stores translated calibrated timestamps in
each selected plane's `DeltaT`. Select `--pyramid-levels`, including
the selected base. By default that starts at source level zero. Set
`--level` to start at a reduced level and interpret crop width and height in
its pixels. Later levels use scales relative to that selection, and the crop
must align on their stored grids. The writer preserves each level's raw samples.
The output base planes use the primary TIFF chain and OME `TiffData`. Reduced planes
are referenced by their parent plane's `SubIFDs` tag.
[OME-TIFF sub-resolution layout](https://docs.openmicroscopy.org/ome-model/6.2.3/ome-tiff/specification.html#sub-resolutions)

```powershell
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.tif --pyramid-levels 3 --x 64 --y 128 --width 512 --height 512 --writer org.qupathxx.ome-tiff-stack-writer
```

Use the manifest for the selected writer. The levels must fit the per-plane
raw memory bound and the aggregate output byte and directory limits. The
output dimensions must recover the original integer scale under the native
TIFF lattice rules. For that reason, some NGFF edge shapes can be copied
with the OME-Zarr writer only.

## Generate a crop-relative pyramid

Use `--pyramid-grid crop-nearest` to generate reduced SubIFDs from the exact
selected crop. This works with both ABI8 stack writers and accepts a flat
source or one selected TIFF or OME-Zarr level. The output base pitch is the
effective pitch of that selection. Levels use repeated 2× steps by default. Select a different integer
step with `--pyramid-factor`, such as 3 for scales 1×, 3× and 9×. Each dimension
rounds up. The CLI receipt and crop provenance record an explicit step.
Each reduced sample copies the nearest raw sample to its cell center, with
ties choosing the higher index and partial edges clamped to the crop.

```powershell
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.tif --pyramid-grid crop-nearest --pyramid-levels 3 --pyramid-factor 3 --x 3 --y 5 --width 27 --height 18 --writer org.qupathxx.ome-tiff-stack-writer
```

The host requires TIFF to infer the intended scale from each SubIFD's
dimensions. If it would infer another scale, the export fails before writing
the file. The OME-XML comment records the crop and `pyramid_grid: crop-nearest`.
Output limits and the generated pyramid's 256 MiB plane work bound apply.

## Corresponding source

The encoder and ABI are AGPL-3.0-only. The writer links no TIFF codec.
The independent verifier uses the OME 2016-06 schema and tifffile.

```powershell
cmake -S source/writer/plugins/ome_tiff_writer -B ome-tiff-stack-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_OME_TIFF_WRITE_STACK=ON
cmake --build ome-tiff-stack-writer --config Release --target qpx_ome_tiff_stack_writer
```

For BigTIFF, configure a separate build directory with
`-DQUPATHXX_OME_TIFF_WRITE_BIGTIFF=ON` and build `qpx_ome_bigtiff_stack_writer`.

The rebuild outputs a digest-bound manifest. Recover matching host source
with `HOST-SOURCE-BASE.json` and `source/host-delta`. Verify
`source/HOST-SOURCE-INPUTS.sha256`, configure the retained native Windows
profile with Python disabled, and build `qupathxx_region` and
`qupathxx_format_import`.
