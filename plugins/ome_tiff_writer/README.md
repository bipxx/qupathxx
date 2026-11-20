# Native OME-TIFF raw crop writer

Use the optional Windows x64 writer to export a calibrated crop from a
saved image or a supported image file. Keep the matching native executables,
writer DLL and manifest together in the package's `bin` directory.

```powershell
$writer = (Resolve-Path ./bin/ome-tiff-writer-plugins.json).Path
./bin/qupathxx_region.exe --format-plugins $writer --raw-project study.qpx 1 crop.ome.tif --x 20 --y 30 --width 128 --height 128 --z 0 --time 0 --channel 0 --channels 2 --writer org.qupathxx.ome-tiff-writer
```

Use `--raw image.ome.tif crop.ome.tif` for a direct image. Select a contiguous block of
up to 64 channels at one Z/T position and level zero. The destination must
be new and the pixels valid throughout the crop. The writer uses uncompressed
classic TIFF with one grayscale IFD per channel and a 512 MiB file limit.
It preserves integer sample codes up to 32 bits, Float32 and Float64 bits,
channel order, names and available XY spacing. The OME structured annotation
records the crop, source selection and native provenance. The NPY and binary
ZIP routes remain available for sample types and validity information that
this OME-TIFF profile cannot encode.

The encoder and typed ABI are AGPL-3.0-only. The encoder has no linked TIFF
codec. The OME model specifies file structure. The pinned schema, lxml and
tifffile are independent development checks.
[OME-TIFF specification](https://docs.openmicroscopy.org/ome-model/6.2.3/ome-tiff/specification.html)

## Corresponding source

Build with Visual Studio 2022, x64, toolset 14.44.35207 and Release /MD.
The included writer source and headers are sufficient for the standalone
module. The rebuild emits its own digest-bound manifest.

```powershell
cmake -S source/writer/plugins/ome_tiff_writer -B ome-tiff-writer -G "Visual Studio 17 2022" -A x64 -T version=14.44.35207
cmake --build ome-tiff-writer --config Release --target qpx_ome_tiff_writer
```

The retained native source and dependency archives are identified in
`HOST-SOURCE-BASE.json`. Extract the first-party source archive, apply
`source/host-delta` and verify `source/HOST-SOURCE-INPUTS.sha256`. Configure the
retained Windows profile with project storage, interchange and format plugins
enabled and Python disabled. Build `qupathxx_region` and `qupathxx_format_import`.

`PACKAGE.json` identifies the package files. Close the executables before
removal and preserve pre-existing DLLs, manifests, projects and exports.
