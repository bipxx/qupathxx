# Native reader for OME-Zarr crop archives

Open an OME-Zarr crop archive directly as one project image. The optional
Windows x64 reader uses the native NGFF decoder and reads metadata and
requested chunks from the archive in place. Version 1.2.0 opens the
QuPathxx writer's archives and the selected Zarr-Python ZipStore profiles,
including default Zstandard compression and omitted fill-only chunks.

```powershell
$reader = (Resolve-Path ./bin/ngff05-zip-reader-plugins.json).Path
./bin/qupathxx_format_import.exe --reader-plugins $reader project-create crop.ome.zarr.zip study.qpx --reader org.qupathxx.ngff05-zip
./bin/qupathxx_region.exe --reader-plugins $reader --raw-project study.qpx 1 crop.npy --channels 2
```

Use `--reader org.qupathxx.ngff05-zip --raw ARCHIVE OUTPUT.npy` after the
manifest prefix to read directly. Keep the DLLs, executables and manifest
together under `bin`. A saved link binds the original archive and exact
reader implementation. Preserve both when moving a project. Opening with a
new reader version requires explicit adoption of the new implementation.

The reader accepts stored ZIP32 framing with ordered local and central records
and one OME-Zarr 0.5/Zarr 3 CYX crop with little-endian samples. Channel names
come from the QuPathxx crop attribute, OMERO metadata or numbered defaults.
The reader checks chunk keys against the declared grid and validates CRC32
before decoding each requested member. QuPathxx writer archives require all
chunks. For independent archives, an omitted chunk uses the exact declared
fill value with valid in-bounds pixels. This includes metadata-only arrays
with no written chunks. The limits are 512 MiB and 65,534 members, subject to
the host work allowance. ZIP64, ZIP comments and extra fields, compression
of ZIP members themselves and other NGFF hierarchies use separate profiles.
[OME-Zarr 0.5](https://ngff.openmicroscopy.org/0.5/) ·
[Zarr ZipStore](https://zarr.readthedocs.io/en/stable/user-guide/storage/#zip-store)

## Corresponding source

Configure `source/reader/plugins/ngff05` with Visual Studio 2022,
`-A x64 -T version=14.44.35207 -DQUPATHXX_NGFF05_ZIP=ON`.
Build target `qpx_ngff05_zip_plugin` in Release. Use the same admitted
NGFF build inputs, under `source/reader`, and the retained FP04 SDK.

| Setting | Path |
| --- | --- |
| `qupathxx_DIR` | Matching FP04 SDK `lib/cmake/qupathxx` |
| `QUPATHXX_READER_PLUGIN_KIT_PREFIX` | `source/reader/reader-plugin-kit` |
| `QUPATHXX_NGFF05_JSON_INCLUDE` | `source/reader/third_party/native-overlay/json/include` |
| `QUPATHXX_NGFF05_ZLIB_INCLUDE` | `source/reader/third_party/zlib/include` |
| `QUPATHXX_NGFF05_ZSTD_ARCHIVE` | `source/reader/third_party/zstd-1.5.7.tar.gz` |
| `QUPATHXX_NGFF05_BLOSC_ARCHIVE` | `source/reader/third_party/c-blosc-v1.21.6.tar.gz` |
| `QUPATHXX_NGFF05_SNAPPY_ARCHIVE` | `source/reader/third_party/snappy-1.2.2.tar.gz` |

The first-party reader and reused NGFF logic are AGPL-3.0-only.
The frozen core and its source archives are identified in
`FROZEN-SOURCE-AVAILABILITY.json`. `HOST-SOURCE-BASE.json` identifies
the separate archives for the matching CLI hosts. Overlay
`source/host-delta` on the retained host source and verify
`source/HOST-SOURCE-INPUTS.sha256`. Configure the recorded Windows profile
with Python disabled and build `qupathxx_region` and `qupathxx_format_import`.

`PACKAGE.json` lists the owned paths. Preserve existing shared DLLs,
research files and separately installed plugins when removing the package.
