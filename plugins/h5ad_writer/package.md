# Native AnnData H5AD writer for Windows x64

Extract the archive to a Windows x64 machine with the Microsoft Visual C++
runtime. Keep the executable, writer DLL, and manifest together under `bin`.
Set the image and association IDs from the saved project.

```powershell
$manifest = (Resolve-Path ./bin/h5ad-writer-plugins.json).Path
./bin/qupathxx_format_import.exe project-matrices study.qpx 1
./bin/qupathxx_format_import.exe --format-plugins $manifest project-matrix-export study.qpx 1 ASSOCIATION_ID new-export.h5ad org.qupathxx.h5ad-writer
```

The destination must be new. The writer preserves stored counts or continuous
values, ordered axes, explicit stored zeros, and any XY and coordinate frame
embedded in the selected QMX. The source README documents the size limits
and the selected AnnData profile.

## Corresponding source

With Visual Studio 2022 and toolset 14.44.35207, rebuild the writer from this
package with no network access or installed QuPathxx SDK.

```powershell
$source = (Resolve-Path ./source).Path
cmake -S "$source/writer/plugins/h5ad_writer" -B writer-build -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207 `
  "-DQUPATHXX_H5AD_WRITER_INPUTS=$source/static-inputs" `
  "-DHDF5_INCLUDE=$source/third_party/loom/hdf5/src" `
  "-DHDF5_GENERATED_INCLUDE=$source/third_party/loom/hdf5/generated" `
  "-DZLIB_INCLUDE=$source/third_party/loom/zlib/include"
cmake --build writer-build --config Release --target qpx_h5ad_writer
```

The build generates a manifest for the rebuilt DLL. The static inputs retain
their HDF5 BSD-3-Clause and zlib licenses. See the separate, hash-pinned
dependency source archive listed in `HOST-SOURCE-BASE.json` for the full
matching upstream sources, and the corresponding-source archive and build
recipes for the native host. The build recreates the exact FP04 ABI header
from the included template and checks its digest.

To reconstruct the native host source, extract the matching first-party archive,
then overlay `source/host-delta` at its root. Compare
`source/HOST-SOURCE-INPUTS.sha256` against the reconstructed inputs. Configure
the Windows native profile with the local dependencies described in the
source archive, and enable project storage, interchange, and format plugins
with Python disabled. Build the `qupathxx_format_import` target.

Close the CLI before removal. `PACKAGE.json` describes the installed
files and their hashes. Preserve shared DLLs already present before install,
research files, and generated exports.
