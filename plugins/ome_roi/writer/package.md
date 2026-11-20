# Native OME ROI XML writer for Windows x64

The local archive contains the optional 1.0.0 OME writer, its matching
native format CLI, shared runtime DLLs, source and notices. Extract it
to a fresh directory with a Windows x64 MSVC runtime. Keep the DLLs and
writer manifest alongside the executable.

```powershell
$manifest = (Resolve-Path ./bin/ome-roi-writer-plugins.json).Path
./bin/qupathxx_format_import.exe --format-plugins $manifest annotations-export org.qupathxx.ome-roi-writer input.qpx 1 selected.ome.xml --object 4
```

Use the saved project's image and object IDs. Repeat `--object` to export
selected objects in order or omit it to export all objects. The command
creates a new file. Supported geometry retains its image-pixel coordinates,
name, C/Z/T, opaque stroke color and lock. Class, hierarchy, object kind and
additional facts require `--allow-losses` and are reported when omitted.
Multipart polygons, holes, multipoint objects and inexact ellipses refuse.
The standalone OME ROI import provider is available in its own archive.

## Corresponding source

Build the writer from `source/writer/plugins/ome_roi/writer` using Visual
Studio 2022, x64, toolset 14.44.35207 and Release /MD. To build the native
ABI probe as well, configure with `-DQUPATHXX_TEST_OME_ROI_WRITER=ON`.

The native host uses the retained first-party source and dependency source
archives identified by hash in `HOST-SOURCE-BASE.json`. Extract the
first-party source archive, then copy the files under `source/host-delta`
onto the same relative paths. This yields the compiled source list in
`source/HOST-SOURCE-INPUTS.sha256`. Build the `qupathxx_format_import`
target from that tree using the Windows native profile and local dependency
inputs with format plugins, interchange and project storage enabled and
Python disabled. See the native handoff README for dependency setup.
The retained source archives and their component notices apply to this
delivery. The exact validation and source digests appear in `SOURCE.json`.

Close any running CLI before removing the plugin. Use `PACKAGE.json`
to identify verified package-owned files. Preserve existing shared DLLs,
project files and research outputs.
