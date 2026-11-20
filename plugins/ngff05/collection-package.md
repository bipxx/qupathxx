# OME-Zarr 0.5 series collections for Windows x64

Use provider `org.qupathxx.ngff05-collection` to select an image from a local
layout 3 collection. Version 1.0.0 uses the declared `OME` series order
or consecutively numbered image groups and verifies the whole input store.
The image group supplies the axes, calibration and pixel pyramid.

Install the native host named in `SOURCE.json` and place the module and
manifest beside its executables and matching OpenSlide DLL. Keep one copy
of the shared DLL. From that directory, supply the actual collection root
and zero-based series ordinal. Use the image ID from project creation.

```powershell
$manifest = (Resolve-Path ./ngff05-collection-reader-plugins.json).Path
$collection = (Resolve-Path ./collection.ome.zarr).Path
./qupathxx_format_import.exe --reader-plugins $manifest project-create $collection selected.qpx --reader org.qupathxx.ngff05-collection --reader-options '{"series":1}'
./qupathxx_region.exe --reader-plugins $manifest --raw-project selected.qpx 1 replay.npy
```

Keep the collection at its saved location. Replay requires the exact
reader implementation and the captured collection identity.

## Corresponding source

Configure `source/plugins/ngff05` with Visual Studio 2022, x64,
toolset 14.44.35207, Release with the dynamic CRT and
`-DQUPATHXX_NGFF05_COLLECTION=ON`. Build
`qpx_ngff05_collection_plugin`. Set `qupathxx_DIR` to the exact SDK's
`lib/cmake/qupathxx` directory and supply these paths under `source`.

| Setting | Path |
| --- | --- |
| `QUPATHXX_READER_PLUGIN_KIT_PREFIX` | `reader-plugin-kit` |
| `QUPATHXX_NGFF05_JSON_INCLUDE` | `third_party/native-overlay/json/include` |
| `QUPATHXX_NGFF05_ZLIB_INCLUDE` | `third_party/zlib/include` |
| `QUPATHXX_NGFF05_ZSTD_ARCHIVE` | `third_party/zstd-1.5.7.tar.gz` |
| `QUPATHXX_NGFF05_BLOSC_ARCHIVE` | `third_party/c-blosc-v1.21.6.tar.gz` |
| `QUPATHXX_NGFF05_SNAPPY_ARCHIVE` | `third_party/snappy-1.2.2.tar.gz` |

Keep the dependencies and corresponding source products recorded in
`FROZEN-SOURCE-AVAILABILITY.json` with their notices. Use the manifest
generated for each rebuilt module. Close users of the reader before
removal. Verify and remove the package-owned files listed in
`PACKAGE.json` while preserving the host, preexisting shared DLLs,
projects and outputs.
