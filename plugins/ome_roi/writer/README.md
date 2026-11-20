# OME 2016-06 ROI writer

This optional native module encodes typed image-pixel rows as a standalone
OME 2016-06 document. Each row produces one ROI and one shape. The supported
shapes are Point, Line, Rectangle, Ellipse, Polygon with a single unclosed
shell, and Polyline. A row can carry a name, an opaque stroke RGB, a lock,
and zero-based C/Z/T. An unspecified axis is omitted. Decimal output
retains binary64 precision for readers using the OME model's double APIs.

The separate writer entry takes host-owned rows and a synchronous byte
sink. The writer bounds shape counts, coordinate counts, text and output
bytes and checks cancellation. Bytes are borrowed for the duration of
the sink call. The host must stage output, discard it on failure and
publish it with protected new-file semantics after success.

The native host admits `ome-roi-writer-plugins.json` in the
`annotation-write` domain. Use its project CLI with the actual image and
object IDs. Repeating `--object` selects individual objects in the given
order. Omitting it selects all objects.

```powershell
$manifest = (Resolve-Path ./ome-roi-writer-plugins.json).Path
./qupathxx_format_import.exe --format-plugins $manifest annotations-export org.qupathxx.ome-roi-writer input.qpx 1 selected.ome.xml --object 4
```

The default rejects native facts that this profile cannot represent. Pass
`--allow-losses` to receive a report and omit class, hierarchy, object-kind
and extra metadata or measurement facts. Multipart polygons, holes,
multipoint objects and unrepresentable ellipses still refuse. The native
host checks image bounds and planes and atomically creates a new file.
The command is also available through the shared native
`save_project_annotations_with_plugin` function.

Configure this directory with CMake and build `qpx_ome_roi_writer`.
Set `QUPATHXX_TEST_OME_ROI_WRITER=ON` to build the native probe and pass
it the writer DLL path and a fresh output XML location.
[OME schema and terms](../reference-lock.json) ·
[Local verification](../../../docs/current-task.md#verified-locally---export-saved-pixel-annotations-as-ome-roi-xml)

The [local Windows ZIP](../../../build/gui-aggregation/catalogue-closure/ome-roi/writer-handoff/qupathxx-ome-roi-writer-1.0.0-windows-x64.zip)
includes the matching native host. The package records the retained source
archives required to reconstruct that host, and ships the full writer
source. [Install and rebuild guide](package.md)
