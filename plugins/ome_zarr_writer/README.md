# Native OME-Zarr crop archive writer

The optional Windows x64 writer exports a complete level-zero crop at one
Z/T position and up to 64 consecutive channels. Keep the native executable,
writer DLL and manifest together under `bin`.

```powershell
$writer = (Resolve-Path ./bin/ome-zarr-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.zarr.zip --x 20 --y 30 --width 128 --height 128 --z 0 --time 0 --channel 0 --channels 2 --writer org.qupathxx.ome-zarr-writer
```

Use `--raw input.ome.tif crop.ome.zarr.zip` for direct TIFF input. For a
saved project, configure any separately required reader with its existing
`--reader-plugins` prefix. The destination must be a new file.

The archive contains an OME-Zarr 0.5 group with one Zarr 3 CYX array at
`0`. It uses stored ZIP32 members and uncompressed little-endian chunks.
All ten native scalar types retain their exact bits. Each known spatial
pitch is stored in micrometres. XY axes start at the crop's local origin.
The group attributes `qpx_channel_names` and `qpx_raw_region` retain ordered
names and the host's raw-region provenance, including the original crop
origin, series and channel/Z/T selection. The archive is limited to 512 MiB
and 65,534 members. Open it directly with the optional [native crop archive
reader](../ngff05/ZIP.md) or a Zarr ZipStore reader. The optional directory
reader also supports extraction into a new `.ome.zarr` directory.
[OME-Zarr 0.5](https://ngff.openmicroscopy.org/0.5/)
 [Zarr 3 core](https://zarr-specs.readthedocs.io/en/latest/v3/core/index.html)
 [Zarr ZipStore](https://zarr.readthedocs.io/en/stable/api/zarr/storage/#zarr.storage.ZipStore)

## Corresponding source

First-party encoder code, native ABI and shared ZIP code are AGPL-3.0-only.
The writer links no codec. Zarr and tifffile are development oracles.

```powershell
cmake -S source/writer/plugins/ome_zarr_writer -B ome-zarr-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build ome-zarr-writer --config Release --target qpx_ome_zarr_writer
```

The rebuild generates a manifest for its own DLL. `HOST-SOURCE-BASE.json`
identifies the retained first-party and dependency source archives. Extract
the first-party source archive and overlay `source/host-delta` at its root.
Verify `source/HOST-SOURCE-INPUTS.sha256` before configuring the retained
Windows profile with project storage, interchange and format plugins
enabled and Python disabled. Build `qupathxx_region` and `qupathxx_format_import`.

`PACKAGE.json` lists the owned package files. Preserve pre-existing DLLs,
reader manifests, projects and exports when removing the package.
