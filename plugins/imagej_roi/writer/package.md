# Native ImageJ ROI ZIP writer for Windows x64

Extract the archive on Windows x64 with the Microsoft Visual C++ runtime.
Keep the native CLI, writer module and manifest together under `bin`.
Use the selected image and saved object IDs from your project.

```powershell
$writer = (Resolve-Path ./bin/imagej-roi-writer-plugins.json).Path
./bin/qupathxx_format_import.exe --format-plugins $writer annotations-export org.qupathxx.imagej-roi-writer study.qpx 1 selected.zip --object 4 --object 9
```

The destination must be new. The [writer profile](source/writer/plugins/imagej_roi/writer/README.md)
covers supported shapes, coordinate precision, loss admission, locks and
size limits. The native ImageJ ROI reader is a separate optional module
for importing archives.

## Corresponding source

Build the writer using Visual Studio 2022, x64, toolset 14.44.35207 and
Release /MD. The build uses only the included source and ABI headers.

```powershell
cmake -S source/writer/plugins/imagej_roi/writer -B imagej-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build imagej-writer --config Release --target qpx_imagej_roi_writer
```

The rebuild generates its own digest-bound manifest. The retained native
source and dependency archives are identified in `HOST-SOURCE-BASE.json`.
Extract the first-party source archive, overlay `source/host-delta` at its
root, and verify `source/HOST-SOURCE-INPUTS.sha256`. Configure the retained
Windows profile against the local dependency inputs with project storage,
interchange and format plugins enabled and Python disabled. Build the
`qupathxx_format_import` target.

Close the CLI before removal. `PACKAGE.json` identifies the package's
files and their hashes. Preserve pre-existing DLLs, projects and exports.
