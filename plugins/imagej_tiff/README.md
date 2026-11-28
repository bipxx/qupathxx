<!-- SPDX-License-Identifier: AGPL-3.0-only -->
# Native ImageJ TIFF hyperstack reader

Select `org.qupathxx.imagej-tiff` through the optional Windows x64 reader
plugin ABI. Version 1.1.0 uses `imagej-classic-tiff-hyperstack/1`. Set an
explicit provider when creating a saved project or exporting raw samples.

```text
qupathxx_format_import --reader-plugins ABS_MANIFEST project-create input.tif study.qpxproj --reader org.qupathxx.imagej-tiff
qupathxx_region --reader-plugins ABS_MANIFEST --raw-project study.qpxproj 1 crop.npy --time 1 --z 2 --channels 2
```

Each classic TIFF directory supplies one scalar XY plane. The ImageJ
`ImageDescription` `order` lists the C/Z/T axes from fastest to slowest.
It defaults to `czt` and accepts `czt`, `ctz`, `zct`, `ztc`, `tcz`, and `tzc`,
with ASCII case folding and an optional `xy` prefix.

The reader accepts uncompressed, top-left, BlackIsZero strips with UInt8,
UInt16, or Float32 samples in either byte order. Raw reads preserve complete
sample bits, including Float32 negative zero and nonfinite encodings. Preview
shows the first C/Z/T plane in grayscale over 0–255, 0–65535, or 0–1 by type.

The first directory can supply an `IJMetadataByteCounts`/`IJMetadata` tag pair
with UTF-16 `labl` records in either byte order. A channel uses its label when
every plane for that channel has the same nonempty label. Missing, empty, or
varying labels leave the default `Channel N` name. Other metadata blocks are
skipped after validating their byte and item counts.

TIFF XY resolution and ImageJ `spacing` supply pitch in micrometers, with
axis-specific unit overrides. Supported spatial units include nanometers,
micrometers, millimeters, centimeters, meters, and inches. Pixel units leave
the corresponding axis uncalibrated. `finterval` accepts microseconds through
hours, including milliseconds, seconds, and minutes. `fps` supplies a rate
in frames per second. Positive values for both must agree within 0.01% of the
larger interval after conversion to seconds.

The reader refuses unknown orders or units, conflicting calibration, nonzero
origins, inverted Y, overlapping strips, mismatched axis counts, and incomplete
directory chains. The metadata tags must appear together, fit the work budget,
have exact byte and item counts, and contain at most one `labl` block. A
nonempty label block must cover every plane with well-formed labels of at most
1,024 UTF-16 input bytes and 256 UTF-8 output bytes. C0 controls, DEL, and
U+FFFE/U+FFFF are refused.
Compressed or tiled planes, BigTIFF, and single-directory contiguous stacks
are outside the profile. Encoded input, metadata, and decoded samples share
the host's bounded open budget.
[ImageJ hyperstack order](https://imagej.net/ij/docs/menus/image.html) ·
[ImageJ 1.54p writer](https://github.com/imagej/ImageJ/blob/v1.54p/ij/io/FileSaver.java)

Set `QUPATHXX_IMAGEJ_TIFF_BUILD_TESTS=ON` to build the standalone
`qpx_imagej_tiff_plugin_tests` target. Pass the built plugin DLL path as its
sole argument. The tests generate their own classic TIFF fixtures.

The independently authored C++ module, shared ABI adapter, and build kit are
AGPL-3.0-only. The module has no third-party decoder dependency. The official
ImageJ public-domain writer is a development reference and producer of the
small, first-party synthetic fixture. Include matching source, build inputs,
and license when distributing the module. [ImageJ public domain declaration](https://imagej.net/ij/disclaimer.html) ·
[Synthetic fixture](../../tests/fixtures/imagej-tiff-hyperstack-v1/calibrated-hyperstack.tif)
