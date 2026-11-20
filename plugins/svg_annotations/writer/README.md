# Native SVG annotation overlay writer

Export selected saved annotations as a standalone SVG overlay with the
image's level-zero pixel dimensions. Use the overlay in a vector tool or
reimport it into the corresponding saved image with the SVG reader.
The SVG contains vector geometry and outlines. The source image stays
in the project.

```powershell
$writer = (Resolve-Path ./bin/svg-annotation-writer-plugins.json).Path
./bin/qupathxx_format_import.exe --format-plugins $writer annotations-export org.qupathxx.svg-annotation-writer study.qpx 1 overlay.svg --object 4 --object 9 --allow-losses
```

Repeat `--object` for ordered selection. Omit it to select all saved
objects. The destination must be new. The host reports omitted hierarchy,
classes, object kinds and extra facts. Use `--allow-losses` after reviewing
those omissions.

The profile covers axis-aligned rectangles and ellipses, lines, polylines
and single-shell polygons on the default Z/T plane without channel binding.
It writes round-trippable binary64 coordinates, source IDs, UTF-8 titles
up to 256 bytes and opaque stroke RGB. Shapes with no explicit color use
a black outline. Locked shapes, standalone points, polygon holes,
multipart geometry, nondefault planes and extents that would drift on
reimport are refused. The output is limited to 16 MiB.
For a multidimensional image, pass `--unpositioned-z 0 --unpositioned-time 0`
when reimporting the SVG.
[SVG shapes](https://www.w3.org/TR/SVG2/shapes.html) ·
[SVG coordinate systems](https://www.w3.org/TR/SVG2/coords.html)

## Corresponding source

The standalone encoder and canvas-aware annotation writer ABI are
AGPL-3.0-only. The encoder links no XML parser. Build with Visual Studio
2022, x64, toolset 14.44.35207 and Release /MD.

```powershell
cmake -S source/writer/plugins/svg_annotations/writer -B svg-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build svg-writer --config Release --target qpx_svg_annotation_writer
```

The rebuilt writer emits its own manifest. The retained native source
and dependency archives are identified in `HOST-SOURCE-BASE.json`.
Extract the first-party source archive and apply `source/host-delta`.
Verify `source/HOST-SOURCE-INPUTS.sha256` before configuring the retained
Windows profile with project storage, interchange and format plugins
enabled and Python disabled. Build `qupathxx_format_import`.

`PACKAGE.json` identifies the package files. Preserve existing shared DLLs,
reader manifests, projects and overlays when removing the writer.
