# Native TIFF label writer for Windows x64

Extract this archive on a Windows x64 machine with the Microsoft Visual C++
runtime. Keep the native CLIs, writer and manifest together under `bin`.
Use the image ID and saved label record from the source project.

```powershell
$writer = (Resolve-Path ./bin/tiff-label-writer-plugins.json).Path
./bin/qupathxx_labels.exe --format-plugins $writer --export-labels study.qpx labels.tif --image 1 --record RECORD_SHA256 --format tiff
```

The destination must be new. The native batch CLI accepts the same label
command. A saved record that uses an optional reader requires that reader's
manifest through `--reader-plugins`. Keep any reader that shares a runtime
DLL with the host in the same directory as that DLL. Preserve its separately
documented module, dependency and manifest identities.

The [writer profile](source/writer/plugins/tiff_label_writer/README.md)
describes the integer types, saved frame and TIFF limits. QPLM1 remains
available for native archival replay.

## Corresponding source

Use Visual Studio 2022, x64, toolset 14.44.35207 and Release /MD. The writer
build uses only the included native source and ABI headers.

```powershell
cmake -S source/writer/plugins/tiff_label_writer -B tiff-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build tiff-writer --config Release --target qpx_tiff_label_writer
```

The rebuild generates its own digest-bound writer manifest. The native host
uses the first-party and dependency archives identified in
`HOST-SOURCE-BASE.json`. Extract the first-party archive and overlay
`source/host-delta` at its root. Verify `source/HOST-SOURCE-INPUTS.sha256`
and configure the retained Windows profile with local dependencies, project
storage, TIFF, interchange and format plugins enabled, and Python disabled.
Build `qupathxx_labels`, `qupathxx_batch` and `qupathxx_format_import`.

Close the CLIs before removal. `PACKAGE.json` lists each owned file and hash.
Preserve any pre-existing shared DLLs, projects, and generated exports.
