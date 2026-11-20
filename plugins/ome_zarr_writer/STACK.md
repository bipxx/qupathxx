# Native OME-Zarr crop stack writer

The optional Windows x64 writer publishes a contiguous time and Z selection
as a new OME-Zarr 0.5 directory. It writes one level-zero TCZYX array with
uncompressed Zarr 3 chunks. The dimension names and axis units follow the
published image metadata contract. [OME-Zarr 0.5 axes](https://ngff.openmicroscopy.org/0.5/#axes-md)

```powershell
$writer = (Resolve-Path ./bin/ome-zarr-stack-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 stack.ome.zarr --z 1 --z-count 3 --time 1 --time-count 2 --channels 2 --x 20 --y 30 --width 128 --height 128 --writer org.qupathxx.ome-zarr-stack-writer
```

Counts start at the selected zero-based source indices and default to one.
Use `--raw input.ome.tif stack.ome.zarr` for direct TIFF input. The data uses
crop-local coordinates. The metadata retains known XY and Z spacing in
micrometres and regular time intervals in seconds. Source axis indices and
known physical starting positions are stored in crop provenance. Version 1.2.0
uses ABI6 to retain complete saved or acquisition timestamps in the order of
the exported time indices. For explicit timestamps, the NGFF time axis has no
unit and its scale is 1. The root Zarr attributes contain
`"qpx_time_coordinates":{"version":1,"seconds":[...]}` with one finite
binary64 value in seconds per time index. This QuPathxx attribute supplies the
physical coordinates. NGFF 0.5 scale and translation alone describe a regular
grid. [NGFF multiscale transformations](https://ngff.openmicroscopy.org/0.5/#multiscales-md)

QuPathxx NGFF 0.5 reader 1.19.0 validates the attribute against the time axis,
retains it through saved-project reopen and supplies it to re-export. A reader
that ignores the attribute still sees the time indices and unmodified pixels.
Incomplete saved timestamp selections are refused. Older stack writers accept
only regular timestamp selections.

Writer 1.4.0 also accepts complete distinct timestamps from TIFF or NGFF plane
tables. It records `qpx_time_coordinates` version 2 with `seconds` in T, Z, C
order, one value per plane. The published image axes and pixels still follow
NGFF 0.5. QuPathxx NGFF reader 1.20.0 with a matching host restores the table on
reopen. A selected subset with common times uses the version 1 representation.

## Copy a source pyramid

Stack writer 1.3.0 uses ABI7 to copy stored levels from native TIFF and
OME-Zarr images. The host accepts NGFF 0.5 and NGFF 0.4 pyramids whose stored
levels match the pixel-center lattice. The `source_grid` entry in crop provenance
records the OME-Zarr 0.4 source array indices, axis units, effective scale and
translation. Calibrated Z origin is recorded in the provenance, and a translated
calibrated time axis is written as explicit timestamps when the writer supports
them. Saved project axis overrides take precedence. `--pyramid-levels N`
selects a prefix starting at level zero.
The default is one level. Crop coordinates and dimensions refer to level zero.
Each crop origin and interior extent must align with every selected integer
scale. At an image edge the writer copies the partial final cell when the
source stores it. Each array retains its stored samples and the output
records the crop-local pixel-center scales and translations.
[NGFF multiscale datasets](https://ngff.openmicroscopy.org/0.5/#multiscales-md)

```powershell
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.zarr --pyramid-levels 3 --x 64 --y 128 --width 512 --height 512 --writer org.qupathxx.ome-zarr-stack-writer
```

The crop must fit the native per-plane memory bound. The byte and member
budgets apply across the entire store. The writer refuses scales that the
native NGFF reader's exact lattice check cannot represent.

The host reads one complete raw plane at a time and stages output under a
sibling directory. Use a new destination in an existing parent. At most 64
channels and 65,534 file members can be published in one store. The default
budget is 512 MiB. Stack writer 1.1.0 and a matching host accept an explicit
`--writer-max-bytes` value up to 8 GiB. Larger budgets use chunks up to 1 MiB
and include chunk padding and metadata in the byte limit. Native C++ callers
can set `RawRegionExportOptions::writer_max_bytes` for the same behavior.
Native readback uses the optional NGFF 0.5 reader. Place its manifest and
module alongside the matching host dependencies in `bin`.

```powershell
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 stack.ome.zarr --z-count 1025 --writer org.qupathxx.ome-zarr-stack-writer --writer-max-bytes 5368709120
```

## Corresponding source

The encoder and ABI are AGPL-3.0-only. The writer links no codec.

```powershell
cmake -S source/writer/plugins/ome_zarr_writer -B ome-zarr-stack-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_ZARR_WRITE_STACK=ON
cmake --build ome-zarr-stack-writer --config Release --target qpx_ome_zarr_stack_writer
```

The rebuild creates a digest-bound writer manifest. Recover the host source
from `HOST-SOURCE-BASE.json` and `source/host-delta`. Verify
`source/HOST-SOURCE-INPUTS.sha256` before configuring the native Windows
profile with Python disabled. Build `qupathxx_region` and
`qupathxx_format_import`.
