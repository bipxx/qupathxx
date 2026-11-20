# GeoParquet image-pixel annotations

The optional Windows x64 native module `org.qupathxx.geoparquet` version 1.3.1
imports one selected WKB geometry column from GeoParquet 1.0.0 or 1.1.0. It also
imports the six native separated XY encodings in GeoParquet 1.1.0. Choose the
source ID and coordinate interpretation explicitly. The native annotation
workflow imports into the saved target image and writes a new project.

```powershell
qupathxx_format_import --format-plugins C:/plugins/geoparquet/format-plugins.json annotations-import org.qupathxx.geoparquet study.qpxproj 1 regions.parquet with-regions.qpxproj --plugin-options-json '{"coordinate_space":"image-pixels","geometry":"geometry","id":"source_id","name":"title"}'
```

Pass `--reader-plugins` with the saved image reader's absolute manifest if it
uses a reader plugin. IDs must be unique and non-null. Select either nonempty
UTF-8 text or a signed or unsigned 8-, 16-, 32-, or 64-bit integer ID column.
Integer IDs are retained as exact decimal text, with their declared type in
`geoparquet.source_id_type`. Name and class columns use UTF-8 and are optional.
Pass `--class-map-json` to map nonempty source class
labels to existing native classes. Source facts retain the selected geometry
column, schema version, root feature ID and admitted source CRS.
[Parquet logical integer types](https://parquet.apache.org/docs/file-format/types/logicaltypes/)

The `image-pixels` option requires explicit `crs: null` and planar edges.
Use `projected-xy` for a declared two-axis Cartesian projected CRS when you
have an affine from the stored source XY to the image's level-zero pixels.
Supply its matching EPSG ID and coefficients in row-major order
`[a,b,tx,c,d,ty]`, where the equations are
`pixel_x = a*x + b*y + tx` and `pixel_y = c*x + d*y + ty`.

```json
{"coordinate_space":"projected-xy","source_crs":"EPSG:3857","source_to_pixels":[0.5,0,500,0,-0.25,500],"geometry":"geometry","id":"source_id","name":"title"}
```

The EPSG ID is compared to the selected column's declaration. Use coefficients
computed for that file and target image. The plugin validates the source
bounding box in stored coordinates before applying the affine and retains
the registration in the project receipt. The native host checks the mapped
geometry against the image. Omitted CRS means CRS84 under the GeoParquet
specification. Geographic coordinates, reprojection and Z/M require separate
profiles. The plugin admits
the seven basic XY WKB types with exact polygon holes and collections. Native
GeoArrow accepts Point, LineString, Polygon, MultiPoint, MultiLineString and
MultiPolygon with separated Float64 `x` and `y` fields.

The module shares the bounded native Parquet and WKB readers. It supports
uncompressed, Snappy and Zstandard pages and verifies checksums when present.
The module source and the pinned Apache Parquet decoder sources, codec
licenses and notices are included.

## Offline build

From the package root, use PowerShell 7, CMake and the Windows x64 MSVC1944
FormatPluginKit supplied with the source.

```powershell
pwsh -File source/tools/ci/build_parquet_decoder.ps1 -Archives source/third_party -BuildRoot decoder-build
cmake -S source/plugins/geoparquet -B plugin-build -A x64 -DQUPATHXX_FORMAT_PLUGIN_KIT_PREFIX=source/format-plugin-kit -DCMAKE_PREFIX_PATH=decoder-build/decoder-sdk
cmake --build plugin-build --config Release --target qpx_geoparquet_plugin
```

QuPathxx source is AGPL-3.0-only. The statically linked decoder uses the
component licenses in `source/plugins/parquet_matrix/decoder-sources.json`.
GeoPandas and Shapely are development fixture producers.
[GeoParquet 1.1.0 specification](https://geoparquet.org/releases/v1.1.0/)

## SpatialData Shapes 0.3

The separate `org.qupathxx.spatialdata-shapes` provider imports one selected
SpatialData Zarr 3 shapes element with WKB Polygon or MultiPolygon rows.
Supply the element's `shapes.parquet`, its geometry column and a named output
coordinate system. The CLI uses the sibling `zarr.json` unless
`--plugin-metadata-json` supplies it explicitly. When `id` is omitted, version
1.3 reads the single index declared in the pandas footer, including materialized
UTF-8 and integer columns. A declared RangeIndex retains the signed 64-bit
bounds, nonzero step and exact row count checks. Supply `id` to explicitly
select a materialized column. [Apache Arrow index metadata](https://arrow.apache.org/docs/python/pandas.html#handling-pandas-indexes)

The adapter uses a direct two-axis identity, scale, translation or affine and
interprets its values by the declared `x` and `y` axes. If the selected system
already represents level-zero image pixels, omit `image_to_coordinate_system`.
Otherwise provide the saved image's explicit pixel-to-system affine in
row-major order `[a,b,tx,c,d,ty]` in the plugin options. The reader applies
the inverse image affine to the mapped shapes and the native importer checks
their bounds on the saved image. [SpatialData Shapes 0.3 producer](https://github.com/scverse/spatialdata/blob/v0.8.0/src/spatialdata/_io/io_shapes.py)

```powershell
qupathxx_format_import --format-plugins ABS_MANIFEST annotations-import org.qupathxx.spatialdata-shapes study.qpx 1 study.zarr/shapes/regions/shapes.parquet new.qpx --plugin-options-json '{"geometry":"geometry","coordinate_system":"image"}'
```

The CLI guards both files through project publication. The receipt stores the
exact Parquet and metadata digests and the selected transform document. Imported
objects retain their exact source IDs and metadata digest. The receipt also
records the supplied image affine. Select Z and time explicitly for target
images with multiple planes.

Version 1.2 can read the selected raster's transform from the same SpatialData
store. Supply `--spatialdata-image-metadata study.zarr/images/sample/zarr.json`
with the shape import and omit the explicit image affine. The CLI guards the
raster group and its `s0/zarr.json` and checks that the level-zero XY dimensions
match the saved target. Version 1.4 also accepts the same option with
`study.zarr/labels/cells/zarr.json` for a two-dimensional YX label raster.
The adapter selects the same named output system in both elements and requires
the level-zero dataset to be in pixel coordinates. CYX image transforms must
preserve channels. The receipt records both raster metadata digests.
Select the saved image that corresponds to this raster. The import checks its
frame dimensions and the supplied metadata. Raster pixel equivalence requires
separate evidence. [SpatialData raster metadata producer](https://github.com/scverse/spatialdata/blob/v0.8.0/src/spatialdata/_io/_utils.py)

Enable `-DQUPATHXX_READ_SPATIALDATA_SHAPES=ON` with the shared offline Parquet
build inputs above, then build `qpx_spatialdata_shapes_plugin`. The standalone
adapter is AGPL-3.0-only and reuses the same static Parquet SDK and notices.
SpatialData is a BSD-3-Clause development fixture producer. [Producer license](https://github.com/scverse/spatialdata/blob/v0.8.0/LICENSE)
