# Native Loom stored-entry import

Use the optional Windows x64 reader to restore explicitly stored entries
from a Loom file written by QuPathxx. It reads `/matrix` together with the
`/layers/qpx_stored` UInt8 presence layer. A mask value of one preserves
the exact stored entry, including explicit zero and signed floating-point
zero. A mask value of zero requires positive zero in the dense matrix.

## Reattach using embedded coordinates

Reader 1.1.0 and a host with the spatial matrix extension can index a native
Loom export directly against its original saved image. The coordinate plane
comes from the saved-image selection. The stored frame must match exactly,
including the image source, dimensions, plane and calibration. Both XY arrays
must be finite binary64 and follow `/col_attrs/ID` in order.

```powershell
$manifest = (Resolve-Path ./bin/loom-sparse-format-plugins.json).Path
$options = '{"matrix":"/matrix","presence":"/layers/qpx_stored","feature_ids":"/row_attrs/ID","observation_ids":"/col_attrs/ID","feature_names":"/row_attrs/Name","domain":"counts","value_domain":"raw-counts"}'
./bin/qupathxx_format_import.exe --format-plugins $manifest matrix-project-index-embedded org.qupathxx.loom-sparse export.loom study.qpx 1 restored.qmx --plugin-options-json $options
```

The report identifies the position source as embedded and records the same
Loom file digest for matrix and position provenance. Use `matrix-attach` with
the reported `file_sha256` and a new output project.

Reader 1.2.0 supports an optional `"observation_names":"/col_attrs/Name"`
entry in the interpretation JSON. The dataset must align with the observation
axis and contain UTF-8 strings up to 256 bytes each. Names can be blank or
repeated. The CLI retains them in QMX schema 8 when at least one is nonempty,
and re-export writes them back to `/col_attrs/Name`. Position joins still use
stable observation IDs. The matrix identity includes the retained label axis.
Unnamed imports use schema 5.

## Reattach using a separate positions table

Use the TSV route for exports without an embedded frame or when the workflow
supplies its own coordinates for the selected image.

```powershell
$manifest = (Resolve-Path ./bin/loom-sparse-format-plugins.json).Path
$options = '{"matrix":"/matrix","presence":"/layers/qpx_stored","feature_ids":"/row_attrs/ID","observation_ids":"/col_attrs/ID","feature_names":"/row_attrs/Name","domain":"counts","value_domain":"raw-counts"}'
./bin/qupathxx_format_import.exe --format-plugins $manifest matrix-project-index org.qupathxx.loom-sparse export.loom positions.tsv study.qpx 1 restored.qmx --plugin-options-json $options
```

For continuous data use `"domain":"continuous"` and the exported value-domain
label. The reader requires the exact on-disk domain and UInt64 or finite
binary64 data. It supports up to 50 million dense cells and one million
entries per axis. Existing position TSV and frame checks establish the
attachment to the saved image. Use `matrix-attach` with the returned
`file_sha256` and a new output project. The optional observation name selection
works with this route as well. Feature types follow the existing import profile.
[Loom layers and attributes](https://linnarssonlab.org/loompy/format/)

The sparse provider uses matrix ABI5. The regular Loom reader retains its
existing provider ID and dense behavior.

## Corresponding source

Configure `source/reader/plugins/loom` with Visual Studio 2022, Windows x64,
toolset 14.44.35207 and `-DQUPATHXX_LOOM_SPARSE=ON`. Build
`qpx_loom_sparse_plugin` in Release.

| Setting | Input |
| --- | --- |
| `qupathxx_DIR` | Retained FP04 SDK `lib/cmake/qupathxx` |
| `QUPATHXX_FORMAT_PLUGIN_KIT_PREFIX` | `source/reader/format-plugin-kit` |
| `QUPATHXX_LOOM_HDF5_INCLUDE` | `source/third_party/loom/hdf5/src` |
| `QUPATHXX_LOOM_HDF5_GENERATED_INCLUDE` | `source/third_party/loom/hdf5/generated` |
| `QUPATHXX_LOOM_ZLIB_INCLUDE` | `source/third_party/loom/zlib/include` |

The native adapter is AGPL-3.0-only. The frozen HDF5 2.2.0 and prefixed zlib
1.3.2 retain their respective BSD-3-Clause and Zlib terms. The host source
and matching upstream dependency archives are identified in
`HOST-SOURCE-BASE.json`. Restore the first-party host archive and apply
`source/host-delta`, then verify `source/HOST-SOURCE-INPUTS.sha256`.
Configure the retained native Windows profile with Python disabled.
