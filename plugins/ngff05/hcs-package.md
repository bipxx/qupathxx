# OME-Zarr 0.5 screening fields for Windows x64

Use this optional reader to open a named well and field from a local plate
root. Version 1.0.0 exposes provider `org.qupathxx.ngff05-hcs` and contract
`ngff05-zarr3-hcs-field/1`. It checks declared well and field membership
and acquisition references. Each open exposes the selected image and its
calibration and pyramid. Projects bind the full plate store and the exact
reader options to the saved field.

## Install and use

This package includes the module, manifest, matching OpenSlide DLL, source
and notices. `SOURCE.json` identifies the separate native host archive and
its validated executables. With the matching native host installed, put
the module and manifest alongside the host executables and their matching
OpenSlide DLL. Keep one copy of that DLL at the shared path.

Run from the native host directory. Substitute the actual plate root and
well and field values. Leading zeroes and case are significant.

```powershell
$manifest = (Resolve-Path ./ngff05-hcs-reader-plugins.json).Path
$plate = (Resolve-Path ./plate.ome.zarr).Path
$selection = '{"well":"A/01","field":"1"}'
./qupathxx_format_import.exe --reader-plugins $manifest project-create $plate selected.qpx --reader org.qupathxx.ngff05-hcs --reader-options $selection
./qupathxx_region.exe --reader-plugins $manifest --raw-project selected.qpx 1 replay.npy
```

The second command uses the image ID reported by project creation. Keep the
plate root available at its saved location. A change to its metadata or
membership requires explicit review before using the saved source again.

## Corresponding source

Configure `source/plugins/ngff05` in a fresh build directory with the
Visual Studio 2022 generator, `-A x64 -T version=14.44.35207`, Release
with the dynamic CRT, and `-DQUPATHXX_NGFF05_HCS=ON`.
Set `qupathxx_DIR` to the exact retained SDK's `lib/cmake/qupathxx`
directory. Supply the following paths under the package's `source`
directory.

| Setting | Path |
| --- | --- |
| `QUPATHXX_READER_PLUGIN_KIT_PREFIX` | `reader-plugin-kit` |
| `QUPATHXX_NGFF05_JSON_INCLUDE` | `third_party/native-overlay/json/include` |
| `QUPATHXX_NGFF05_ZLIB_INCLUDE` | `third_party/zlib/include` |
| `QUPATHXX_NGFF05_ZSTD_ARCHIVE` | `third_party/zstd-1.5.7.tar.gz` |
| `QUPATHXX_NGFF05_BLOSC_ARCHIVE` | `third_party/c-blosc-v1.21.6.tar.gz` |
| `QUPATHXX_NGFF05_SNAPPY_ARCHIVE` | `third_party/snappy-1.2.2.tar.gz` |

Build `qpx_ngff05_hcs_plugin` in Release. A rebuilt module uses its own
manifest and reader digest. Keep the original module and manifest for
projects that require their exact reader identity. Keep the retained SDK
and dependency source products recorded in
`FROZEN-SOURCE-AVAILABILITY.json` available with their actual notices.

Close programs using the package before removal. Use `PACKAGE.json` to
verify and remove only installed package files. Preserve the native host,
preexisting shared DLLs and all project and study files.
