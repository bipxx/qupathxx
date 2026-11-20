# Native OME-Zarr crop directory writer

Use the optional Windows x64 writer to publish a complete level-zero crop as
a new OME-Zarr 0.5 directory. It writes one Zarr 3 CYX array for one Z/T
position and up to 64 consecutive channels. Zarr local stores and the native
NGFF 0.5 reader can open the result directly.

```powershell
$writer = (Resolve-Path ./bin/ome-zarr-directory-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.zarr --x 20 --y 30 --width 128 --height 128 --z 0 --time 0 --channels 2 --writer org.qupathxx.ome-zarr-directory-writer
```

Use `--raw input.ome.tif crop.ome.zarr` for direct TIFF input. Configure any
required optional source reader with `--reader-plugins`. For the retained
NGFF 0.5 reader, place its module and manifest alongside the matching host
runtime in `bin`. The destination's
parent directory must already exist. The host stages and flushes members in a
sibling directory before publishing the completed store with a new-only
rename. Publication is limited to 512 MiB and 65,534 file members.

The writer preserves exact samples for all ten native scalar types. It
uses the same uncompressed chunk grid, local crop origin, XY calibration,
channel names and provenance as the OME-Zarr crop archive profile.
`output_bytes` is the sum of the member file sizes.

## Corresponding source

The writer, native ABI and shared encoder are AGPL-3.0-only. The writer
links no codec. The standalone build creates a digest-bound module manifest.

```powershell
cmake -S source/writer/plugins/ome_zarr_writer -B ome-zarr-directory-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 -DQUPATHXX_ZARR_WRITE_DIRECTORY=ON
cmake --build ome-zarr-directory-writer --config Release --target qpx_ome_zarr_directory_writer
```

`HOST-SOURCE-BASE.json` identifies the retained host source and dependency
archives. Apply `source/host-delta` to the unpacked first-party host source
and verify `source/HOST-SOURCE-INPUTS.sha256`. Configure the retained Windows
profile with Python disabled. Build `qupathxx_region` and
`qupathxx_format_import`.
