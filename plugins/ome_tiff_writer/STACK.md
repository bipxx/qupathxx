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

Classic and BigTIFF stack writers 1.2.0 use ABI8 to copy a prefix of stored
source levels. The same aligned crop contract applies to native TIFF and
OME-Zarr sources. For NGFF 0.4 the host verifies the stored pixel-center
levels. The OME-XML crop annotation records the source array grid and any
calibrated Z origin. The writer stores translated calibrated timestamps in
each selected plane's `DeltaT`. Select `--pyramid-levels`, including
level zero. The writer preserves each level's raw samples. Full-resolution
planes stay in the primary TIFF chain and in OME `TiffData`. Reduced planes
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
