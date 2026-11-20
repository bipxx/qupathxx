# Native AnnData Zarr matrix provider

Optional `org.qupathxx.anndata-zarr` uses the
separately negotiated matrix ABI4 directory-store boundary. No Python/Java
runtime, conversion process, application object or result publisher crosses
the module interface. The native host owns full-store identity/currentness,
coordinate joining, QMX staging and project persistence.

Select `X` or one `layers/NAME`, explicit observation/feature index paths matching
the encoded dataframe `_index` keys, optional feature-name column, and an
explicit counts or continuous domain. Counts require `raw-counts`; continuous
requires another nonempty label. No values, missingness, coordinate frame,
registration or modality association are inferred.

```json
{"matrix":"X","observation_ids":"obs/_index","feature_ids":"var/_index","domain":"counts","value_domain":"raw-counts"}
```

The selected local profile is AnnData0.1.0 in Zarr2, dataframe0.2.0 catalogs,
dense array0.2.0 or CSR/CSC0.1.0 matrices, and string-array0.2.0 IDs/names using
the object `vlen-utf8` byte encoding. All eight integral scalar dtypes and
Float32/64 retain C/F chunk order and byte order. Counts preserve all UInt64
bits; continuous values must be finite and integer conversion exactly
representable. Native IDs retain original UTF8 and order, separately from
display names. Duplicate sparse coordinates refuse; they are never summed.

Integral array fills require in-range JSON integer/null tokens. Floating
integral tokens such as `0.0` refuse in this new declared profile. Finite
Float32/64 fills use their declared scalar interpretation. A null fill permits
present chunks but missing numeric chunks refuse undefined data; missing string
chunks cannot invent IDs. Sparse absent coordinates are measured positive zero;
explicit stored continuous negative zero survives. Unselected attributes,
columns, layers, graphs, embeddings and metadata are omitted from interpretation
but remain part of the host's observed/content-bound store identity.

Work is16..256MiB, with at most1,000,000 elements on each axis and at most
100,000,000 logical cells for dense input. Sparse input uses the host's stored
entry limit and the provider's workspace limit. Metadata files are at most1MiB, with a4MiB fixed strict-JSON arena,
8192 nodes,4096 object members and depth16. Encoded chunks are at most1MiB+64KiB;
decoded chunks at most1MiB. If `.zmetadata` exists, its consolidatedformat1
selected member must agree with the physical JSON before interpretation. It has
the same1MiB/4MiB arena bounds; its enclosing tree permits depth18. Object key
order/JSON escapes do not cause disagreement, while exact numeric token kinds
and spelling are retained. Unselected consolidated entries are not interpreted.
The provider accepts raw, zlib, gzip and Blosc 1 with LZ4 or BloscLZ. This
includes the default LZ4 output of the pinned AnnData/Zarr 2 writer. Blosc
decodes one bounded, validated frame in memory on one thread. The zlib
allocator caps its own allocations at 512 KiB. The Zarr 2 contract is
`anndata-zarr2-typed/1`. Fixed-Unicode arrays, categorical ID columns and
arbitrary object decoders remain outside this profile.

## Optional Zarr 3 build

Supply `QUPATHXX_ANNDATA_ZARR_ZSTD_ARCHIVE` with the source-locked Zstandard
1.5.7 archive to build provider 1.9.0 with contract `anndata-zarr-typed/2`.
Pass `zarr.json` as the primary key and select the physical table directory.
The same matrix and axis options apply. The old `.zattrs` route remains
available. Building without the archive keeps the Zarr 2-only product.

Provider 1.5.0 accepts nullable string arrays (version 0.1.0) for selected
Zarr 2 and Zarr 3 IDs and feature labels. IDs must be present and nonempty.
Missing optional labels fall back to the feature ID. The mask must be a
shape-matched boolean array, with only 0 and 1 allowed in stored chunks.
[AnnData on-disk format](https://anndata.readthedocs.io/en/stable/fileformat-prose.html#nullable-string-specifications-v0-1-0)

Provider 1.7.0 also accepts the categorical encoding of a selected
`feature_names` column in Zarr 2 and Zarr 3. A signed code of `-1` uses
the feature ID as its display label. Other codes must index a present
string category. The matrix preserves the original feature IDs and their order.
[AnnData categorical arrays](https://anndata.readthedocs.io/en/latest/fileformat-prose.html#categorical-arrays)

### Offline source handoff

To build and install a provider with its corresponding sources, also set
`QUPATHXX_ANNDATA_ZARR_ZLIB_ARCHIVE` and `QUPATHXX_ANNDATA_ZARR_BLOSC_ARCHIVE`
to the pinned zlib 1.3.2 and C-Blosc 1.21.6 archives, and supply the matching
`QUPATHXX_READER_PLUGIN_KIT_PREFIX` alongside the FormatPluginKit. This
mode builds the codecs from local archives. The install includes the provider,
manifest, license notices, codec archives, build recipes and required headers.

The installed source tree supplies the codec and kit paths for a fresh build
with the same Windows x64 MSVC profile. The host is a separate product.

```text
cmake -S "<install>/source/plugins/anndata_zarr" -B ann-build -G "Visual Studio 17 2022" -A x64 -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build ann-build --config Release --target qpx_anndata_zarr_plugin
```

The Zarr 3 profile reads regular chunks with default chunk keys, a numeric
bytes or VLenUTF8 serializer, and optional Zstandard. Indexed shards use a
bytes index, with optional CRC32C, at either end. The reader holds one lease
for the index and selected range, checks ranges and overlap, and reads at
most 1 MiB of decoded data per inner chunk. Variable-length compressed
strings need a frame content size. For Zarr 3 inline consolidation, each
selected physical metadata file must agree with all applicable ancestor
catalogues. The reader recognizes the empty group markers produced by
Zarr-Python when it flattens a hierarchy, including empty markers in Zarr 2
`.zmetadata`. Storage transformers and other
codec chains remain outside this profile. The existing
positions-based matrix import uses the AnnData indices.
[Zarr sharding specification](https://zarr-specs.readthedocs.io/en/latest/v3/codecs/sharding-indexed/index.html)
[Zarr-Python consolidated metadata](https://zarr.readthedocs.io/en/latest/user-guide/consolidated_metadata/)

With `"spatialdata_links": true`, the optional ABI4 link callback reads
SpatialData table 0.2 categorical region names and instance IDs in observation
order. Integer instances can use a plain array or a categorical dictionary.
The version 2 extension also carries plain, nullable or categorical UTF-8
instances. It checks both metadata representations,
encoded column membership, shape and category codes. The native host keeps
region and instance separate from the original AnnData observation ID.

## Attach a SpatialData table to saved polygons

Import the named Shapes 0.3 elements into the target image first. Use the
same shape files and registration descriptors when attaching the table. The
native workflow selects the table inside `study.zarr/tables` and resolves each
pair against the matching shape element under `study.zarr/shapes`. Polygon
provenance must agree with the saved image and the exact Parquet and descriptor
digests. The join distinguishes exact strings from integer values, including
numeric-looking strings and leading zeros. Named provenance distinguishes
regions even when those files are byte-identical. Older saved imports use
their stored digests and require one
matching shape element across the supplied store, including siblings absent
from the table. Duplicate or missing matches refuse before indexing.
[SpatialData Shapes importer](../geoparquet/README.md#spatialdata-shapes-03)

```text
qupathxx_format_import --format-plugins ABS_MANIFEST spatialdata-table-attach study.zarr/tables/expr INPUT.qpx 1 NEW.qmx NEW.qpx --plugin-options-json '{"matrix":"X","observation_ids":"obs/_index","feature_ids":"var/_index","domain":"counts","value_domain":"raw-counts"}'
qupathxx_format_import project-matrix-polygon-links NEW.qpx 1 ASSOCIATION_ID 0 64
```

The new project owns an exact copy of the indexed QMX. Schema 9 records the
polygon object ID, region, instance and source identities in observation order.
It leaves the saved polygons intact and carries no derived XY coordinates.
The link query checks the owned QMX, saved image frame and current polygon
provenance. It can run offline with the project, its image and its owned QMX.
The explicit standalone QMX remains a complete output if a later project save
fails. Ordinary QMX count exports still use the original observation IDs.

Dense values are read in bounded pages and never retained as a whole matrix.
CSR/CSC import builds a sparse coordinate index of exactly16 bytes per stored
entry plus a12MiB fixed provider workspace. It serves sorted row-major pages of
only those stored entries. Missing coordinates occupy no QMX rows. The reservation
must fit the selected allowance before allocation. Sorting and scanning are
cancellable. Valid unsorted source indices are supported, and duplicate
coordinates are refused.
Axis pages are at most256 entries and numeric pages at most4096 values.

Each member opens with a Windows read lease; final opened paths must stay below
the leased local root, with no reparse traversal. Whole-store membership,
byte-content identity, cancellation and publication checks remain native host
authorities. This is not a process sandbox or total-process RSS bound.

The [source lock](source-lock.json) and [notices](THIRD_PARTY_NOTICES.txt) keep
first-party AGPL, linked Zlib and nonexecuted BSD3/CC-BY4/MIT reference terms
distinct. The reused C-Blosc 1.21.6 static decoder retains its separate
[source lock](../blosc-bytes/source-lock.json) and
[notices](../blosc-bytes/THIRD_PARTY_NOTICES.txt). No upstream
scientific asset, restricted material or model is used.
The packet's native/material/deployment receipts determine actual qualified
products and support; this source README does not assert a completed delivery.
