# OME-Zarr 0.5 label masks for Windows x64

This local package contains the native label CLI and two optional providers.
The 1.0.0 label module handles exact integral samples and original label
metadata. The unchanged 1.18.0 image module opens the project's reference
image. A supported target is an existing project with a calibrated image
and an annotation defining the crop on that image. The selected mask and
reference groups use the same level-zero lattice.

Extract the archive to a new directory and keep the DLLs and JSON manifests
beside the executable. In PowerShell, make the combined manifest path
absolute and display the CLI commands.

```powershell
$manifest = (Resolve-Path ./bin/ngff05-label-workflow-plugins.json).Path
./bin/qupathxx_labels.exe --reader-plugins $manifest --help
```

Use `--label-input` to capture the target SHA-256 before
`--import-ngff-label-mask`. Supply the store directory, exact label and
reference group, source provenance, and target image and annotation IDs.
`--verify-labels` replays a saved result. `--export-labels` writes CSV
or lossless QPLM1 as selected. Keep original project inputs and the exact
reader binaries and manifests to replay saved results. See
`source/verification/docs/label-analysis.md` for the native workflow.

## Corresponding source

Use Visual Studio 2022, x64, toolset 14.44.35207, compiler 19.44.35225.0,
and Release with the dynamic CRT. Keep the exact base SDK and component
source products named in `FROZEN-SOURCE-AVAILABILITY.json` available.
The SDK path for CMake's `qupathxx_DIR` is its `lib/cmake/qupathxx` directory.

- Configure `source/label/plugins/ngff05` with
  `-DQUPATHXX_NGFF05_LABELS=ON` and build `qpx_ngff05_labels_plugin`.
  Use the paths below under `source/label`.
- The corresponding source of the bundled image module is under
  `source/image`. Configure `source/image/plugins/ngff05` with the same
  paths under `source/image`, leave `QUPATHXX_NGFF05_LABELS` off, and
  build `qpx_ngff05_plugin`.
- Configure `source/host/examples/ngff_labels_host` with the same SDK.
  Set `QUPATHXX_LABELS_OBJECT_DIR` to the package's
  `native/label-objects` to use the recorded scientific objects. To
  rebuild them from the included source, leave that setting empty and
  point `QUPATHXX_LABELS_GEOS_INCLUDE` to
  `source/host/third_party/native-overlay/geos`. Build `qupathxx_labels`.

| CMake setting | Path relative to the selected module source directory |
| --- | --- |
| `QUPATHXX_READER_PLUGIN_KIT_PREFIX` | `reader-plugin-kit` |
| `QUPATHXX_NGFF05_JSON_INCLUDE` | `third_party/native-overlay/json/include` |
| `QUPATHXX_NGFF05_ZLIB_INCLUDE` | `third_party/zlib/include` |
| `QUPATHXX_NGFF05_ZSTD_ARCHIVE` | `third_party/zstd-1.5.7.tar.gz` |
| `QUPATHXX_NGFF05_BLOSC_ARCHIVE` | `third_party/c-blosc-v1.21.6.tar.gz` |
| `QUPATHXX_NGFF05_SNAPPY_ARCHIVE` | `third_party/snappy-1.2.2.tar.gz` |

A rebuilt module emits its own manifest and has its own reader identity.
The combined manifest includes both current entries. See `SOURCE.json`
for exact shipped build inputs and `NOTICE.txt` for component terms.

Close programs using the package before removal. Use `PACKAGE.json` to
verify and remove the installed files. Keep user projects, outputs and any
pre-existing shared runtime DLLs.
