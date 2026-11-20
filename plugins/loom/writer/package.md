# Native Loom 3 writer for Windows x64

Extract the writer archive on Windows x64 with the Microsoft Visual C++
runtime. Keep the executable, writer DLL and manifest together under `bin`.
Use the saved project's image and matrix association IDs.

```powershell
$manifest = (Resolve-Path ./bin/loom-writer-plugins.json).Path
./bin/qupathxx_format_import.exe project-matrices study.qpx 1
./bin/qupathxx_format_import.exe --format-plugins $manifest project-matrix-export study.qpx 1 ASSOCIATION_ID export.loom org.qupathxx.loom-writer
```

The command creates a new file with the exact dense matrix and the
`qpx_stored` presence layer. See the [writer profile](source/writer/plugins/loom/writer/README.md)
for size limits, coordinates and what existing Loom readers import. The
optional native Loom reader is available separately.

## Offline writer build

Use Visual Studio 2022, Windows x64 and toolset 14.44.35207.

```powershell
$source = (Resolve-Path ./source).Path
cmake -S "$source/writer/plugins/loom/writer" -B loom-build -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 `
  "-DQUPATHXX_WRITER_INPUTS=$source/static-inputs" `
  "-DHDF5_INCLUDE=$source/third_party/loom/hdf5/src" `
  "-DHDF5_GENERATED_INCLUDE=$source/third_party/loom/hdf5/generated" `
  "-DZLIB_INCLUDE=$source/third_party/loom/zlib/include"
cmake --build loom-build --config Release --target qpx_loom_writer
```

The build generates a manifest bound to the rebuilt DLL. The packaged ABI
template regenerates the exact FP04 header. The bundled static inputs retain
their HDF5 BSD-3-Clause and zlib licenses. The hash-pinned dependency source
archive in `HOST-SOURCE-BASE.json` identifies their matching upstream sources.

The same file identifies the retained first-party source archive for the
native CLI. Extract that archive and overlay `source/host-delta` at its root.
Compare `source/HOST-SOURCE-INPUTS.sha256` against the reconstructed inputs.
Follow the retained Windows build recipe with local dependency inputs,
project storage, interchange and format plugins enabled and Python disabled.

Close the CLI before removal. Use `PACKAGE.json` to verify the package-owned
files. Preserve pre-existing shared libraries, project files and research
outputs.
