# Native JPEG reader plugin

`org.qupathxx.jpeg` version1.1.0, contract `jpeg8-oriented-decoded-samples/1`,
uses the existing image C ABI with a private static libjpeg-turbo3.1.3 codec.
It does not link the application core. C/C++ owns all runtime interpretation;
Python is optional development fixture/build/package control only.

## Supported interpretation

Single-image, 8-bit Huffman DCT JPEG, grayscale, RGB or YCbCr, baseline or
progressive. One level, `Z=0`, `T=0`. Decoding uses the pinned codec's integer
`JDCT_ISLOW`, fancy upsampling, no block smoothing, scaling or quantization.
Grayscale returns one Gray channel; RGB and YCbCr return Red/Green/Blue.

Raw reads return canonical **decoded** UInt8 samples in packed HWC order.
Lossy JPEG cannot recover precompression samples. Display is the same oriented
Gray/RGB expanded to straight RGBA8 with alpha255. In-image raw validity is1;
out-of-image raw/display samples are zero with validity0/alpha0. Channel subsets
and padded/cropped reads preserve those values. This capability does not admit
JPEG into existing TIFF/Zarr-specific scientific recipes.

EXIF orientation1–8 transforms both raw and display pixels. Orientations5–8 swap
dimensions and physical calibration axes. Bounded TIFF IFD0 parsing supports
both byte orders, orientation, X/YResolution and ResolutionUnit. A bounded one-hop
Exif IFD supports ColorSpace1 (sRGB); unsupported color overrides refuse.
Explicit inch/cm JFIF densities or EXIF rational resolutions yield µm/pixel:
`25400 / pixels_per_inch` or `10000 / pixels_per_cm`. Unknown units do not
establish calibration. Conflicting physical metadata, malformed/duplicate tags,
invalid offsets or denominators refuse. No physical scale is inferred.

Reader 1.1.0 also accepts `{"orientation":"stored"}` to retain the encoded
pixel axes and calibration order. Automatic QuPath Bio-Formats JPEG migration
uses this option to preserve the saved annotation frame. The linked project
records the option in its reader identity.

The strict profile refuses CMYK/YCCK, ICC, unsupported Adobe/XMP metadata,
arithmetic, lossless and non8-bit encodings, MPO/MPF, concatenated/trailing data,
truncation and codec warning recovery. It does not synthesize a missing EOI or
silently color-manage samples. Untagged supported samples retain the declared
decoder interpretation. This is a research image input, with no clinical claim.
Other APP interpretations (including Photoshop APP13), competing EXIF gamma/
chromaticities/transfer functions and APP metadata after the first scan refuse.
One bounded thumbnail IFD may be structurally inspected; its image payload and
orientation/calibration do not participate in primary-image decoding.

Open requires an absolute UTF-8 path, empty options and at most256MiB of work.
Checked raster sizes and actual tracked codec/image/temporary allocations must
fit the work allowance. No disk-backed allocation is available. Open/decode and
raw reads support cancellation. Regions validate dimensions, coordinate overflow,
channels and host buffer layout before use.

## Offline build and use

Windows x64, MSVC1944/compiler19.44.35225.0, Release `/MD` are the selected kit
profile. CMake verifies both compilers and every locked upstream member.
Other platforms/configurations are not qualified by this local delivery.

The source kit supplies `source/deps/libjpeg-turbo` and `source/reader-plugin-kit`.
From a repository checkout an optional development helper copies only exact
locked members from an existing admitted cache:

```powershell
python tools/ci/prepare_jpeg_reader_sources.py --source JPEG_SOURCE --output DEPS
```

Build in the matching Visual Studio developer shell, using absolute paths:

```powershell
cmake -S plugins/jpeg -B BUILD -G Ninja -DCMAKE_BUILD_TYPE=Release `
  "-DQUPATHXX_READER_PLUGIN_KIT_PREFIX=KIT" "-DQUPATHXX_JPEG_SOURCE_DIR=DEPS"
cmake --build BUILD --config Release
cmake --install BUILD --config Release --prefix INSTALL
```

For the source kit use `source/plugins/jpeg` as source. Upstream builds as a
standalone static external project with SIMD, arithmetic, TurboJPEG, Java,
tools, tests and fuzzing disabled. No downloads or upstream test images enter
the build. Default tests are OFF; enabling `QUPATHXX_JPEG_BUILD_TESTS` requires
the matched native SDK only for the test consumer. No Python or host/core build
is needed for the default module.

Keep the DLL, generated hash-bound manifest and licenses together. Configure
before catalog/source use and select the provider explicitly:

```text
qupathxx_region --reader-plugins ABS_MANIFEST --readers
qupathxx_region --reader-plugins ABS_MANIFEST --reader org.qupathxx.jpeg INPUT.jpg 0 0 0 512 512 OUTPUT.pam
```

Automatic suffix routing is unchanged. The host's existing saved-source,
currentness, missing-provider and implementation-identity authorities apply.
Relocating unchanged module bytes preserves implementation identity; replacing
them requires a matching manifest and native review rules. Restart the host
to change configured modules. Close users of the module before removal, remove
only package-owned members and preserve images, projects and outputs.

## Component licenses

Adapter code remains AGPL-3.0-only under the repository [LICENSE](../../LICENSE).
libjpeg-turbo retains its applicable IJG, BSD-3-Clause and Zlib terms and per-file
notices; the exact unmodified selection is in
[libjpeg-source-lock.json](libjpeg-source-lock.json). Full `LICENSE.md` and
`README.ijg` texts are installed under `licenses/libjpeg-turbo`. No optional
upstream asset is admitted by the codec's license.

This software is based in part on the work of the Independent JPEG Group.

The [delivery receipt](../../docs/benchmarks/jpeg-reader-plugin/README.md)
records exact tested artifacts and limits. No UI, Java/Groovy compatibility,
wheel, publication, broader parity or biological/speed acceptance is implied.

## JPEG review crop writer

Use the optional `org.qupathxx.jpeg-preview-writer` module with an ABI10 native
host to make a JPEG from the display pixels of a saved project region. It
encodes baseline 8-bit JPEG at quality 95 with 4:4:4 sampling. Select a fully
opaque rectangle. Transparency and out-of-bounds padding cause refusal before
publication. JPEG is a lossy review artifact. Use the project's raw export for
scientific samples.

The JSON receipt reports the artifact SHA-256 and byte count, tool and source
identities, display view, crop geometry and effective output-level pixel pitch.
JFIF records paired pixels-per-centimetre densities when both fit as unsigned
16-bit integers within 0.01% relative pitch error. Otherwise it records the
known pixel aspect when representable. The receipt carries available physical
calibration even when the JFIF fields cannot express it.
[JFIF specification](https://www.ijg.org/files/T-REC-T.871-201105-I%21%21PDF-E.pdf)

Add `-DQUPATHXX_JPEG_WRITE_PREVIEW=ON` to the offline configuration above
and build target `qpx_jpeg_preview_writer`. It reuses the locked static JPEG
source and bounded allocator. A complete build and install includes the separate
writer DLL, hash-bound manifest, codec license texts and project license.

```powershell
$writer = (Resolve-Path ./INSTALL/jpeg-preview-writer-plugins.json).Path
qupathxx_region.exe --format-plugins $writer --project-region study.qpx 1 20 30 0 128 128 crop.jpg --writer org.qupathxx.jpeg-preview-writer
```

For a project that uses an optional image reader, also supply its absolute
`--reader-plugins` manifest before `--project-region`.
