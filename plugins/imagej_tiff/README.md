# Native ImageJ TIFF hyperstack reader

Select `org.qupathxx.imagej-tiff` through the optional Windows x64 reader
plugin ABI. Version 1.0.0 uses `imagej-classic-tiff-hyperstack/1`. Set an
explicit provider when creating a saved project or exporting raw samples.

```text
qupathxx_format_import --reader-plugins ABS_MANIFEST project-create input.tif study.qpxproj --reader org.qupathxx.imagej-tiff
qupathxx_region --reader-plugins ABS_MANIFEST --raw-project study.qpxproj 1 crop.npy --time 1 --z 2 --channels 2
```

The reader uses the ImageJ `ImageDescription` to bind channel, Z, and time
counts to the classic TIFF directory chain. Channel changes fastest, then Z,
then time. A directory supplies one scalar plane. The selected profile uses
uncompressed, top-left, BlackIsZero strips with UInt8, UInt16, or Float32
samples in either byte order. Raw reads preserve complete sample bits,
including Float32 negative zero and nonfinite encodings. Preview shows the
first C/Z/T plane using a grayscale range of 0–255, 0–65535, or 0–1 by type.
Custom LUTs and intensity conversions do not participate in raw reads.

TIFF XY resolution and declared ImageJ spatial units produce per-axis pitch.
`spacing` supplies Z pitch and `finterval` or `fps` supplies regular time.
Axis-specific unit overrides are interpreted when declared. The reader refuses
inconsistent page calibration, unknown physical units, nonzero origins,
inverted Y, incomplete directories, compressed or tiled planes, and mismatched
axis shapes. BigTIFF and single-directory contiguous stacks are outside this
profile. Encoded input and decoded samples share the host's bounded open budget.
[ImageJ hyperstack order](https://imagej.net/ij/docs/menus/image.html) ·
[ImageJ 1.54p writer](https://github.com/imagej/ImageJ/blob/v1.54p/ij/io/FileSaver.java)

The independently authored C++ module, shared ABI adapter, and build kit are
AGPL-3.0-only. The module has no third-party decoder dependency. The official
ImageJ public-domain writer is a development reference and producer of the
small, first-party synthetic fixture. Include matching source, build inputs,
and license when distributing the module. [ImageJ public domain declaration](https://imagej.net/ij/disclaimer.html) ·
[Synthetic fixture](../../tests/fixtures/imagej-tiff-hyperstack-v1/calibrated-hyperstack.tif)
