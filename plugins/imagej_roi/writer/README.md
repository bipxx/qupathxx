# Native ImageJ ROI ZIP writer

Export selected objects from a saved QuPathxx project as a stored ZIP of
ImageJ version 229 ROI files. The optional Windows x64 writer uses the
existing native annotation writer ABI and creates a new archive through the
host's protected publication.

```powershell
$writer = (Resolve-Path ./imagej-roi-writer-plugins.json).Path
qupathxx_format_import --format-plugins $writer annotations-export org.qupathxx.imagej-roi-writer study.qpx 1 selected.zip --object 4 --object 9
```

Repeat `--object` to select objects in order. Omitting it selects the full
image's saved objects. The profile covers single points, straight lines,
rectangles, axis-aligned ellipses, simple polygons and polylines. The
coordinate range is 0 through 32767 image pixels. Subpixel coordinates
must be exact binary32 values. Polygon holes, multipart shapes, locked
objects and values requiring rounding are refused. Each ROI supports up
to 65,535 vertices, with a total limit of one million points, 65,534 members
and 64 MiB per archive.

Member names use `roi-<native-id>.roi`. Embedded UTF-16BE names, C/Z/T and
opaque stroke RGB are retained. An unnamed object has no embedded name.
An importing viewer may show the member filename. Native hierarchy,
classes and extra object facts require `--allow-losses` and appear in the
host report. The separately installed ImageJ ROI importer can read the ZIP.

Build `qpx_imagej_roi_writer` with Visual Studio 2022, Windows x64,
toolset 14.44.35207 and Release /MD. The emitted manifest records the
exact DLL digest. Encoder code and shared native ZIP code are
AGPL-3.0-only. The pinned ImageJ encoder and decoder are schema references
under ImageJ's retained NIH terms. The module uses no linked ZIP codec or
language runtime. Roifile is used only for independent development checks.
[ImageJ encoder reference](https://raw.githubusercontent.com/imagej/ImageJ/a376e43fad41a7337f7f01433c9673ed376b40e6/ij/io/RoiEncoder.java) ·
[ImageJ reference license](../licenses/ImageJ-LICENSE.txt)
