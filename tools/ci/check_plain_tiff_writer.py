# SPDX-License-Identifier: AGPL-3.0-only
"""Replay native plain TIFF exchange and verify its standard tags and exact samples."""

import argparse
from contextlib import closing
from fractions import Fraction
from hashlib import file_digest
from importlib.metadata import version
from io import BytesIO
import json
from math import isclose
from pathlib import Path
import sqlite3
import subprocess
from zipfile import ZipFile

import numpy as np
import tifffile


WRITER = "org.qupathxx.tiff-writer"
RGB_WRITER = "org.qupathxx.tiff-rgb-writer"
ICC_WRITER = "org.qupathxx.tiff-icc-writer"
WHITE_WRITER = "org.qupathxx.tiff-white-is-zero-writer"
INDEXED_WRITER = "org.qupathxx.tiff-indexed-writer"


def assert_tiff(path, expected, pitch=None, profile=None, white_is_zero=False):
    with tifffile.TiffFile(path) as image:
        assert not image.is_bigtiff and not image.is_ome and len(image.pages) == 1
        page = image.pages[0]
        rgb = expected.ndim == 3
        assert page.axes == ("YXS" if rgb else "YX")
        assert page.photometric == (2 if rgb else 0 if white_is_zero else 1)
        assert page.compression == 1
        if rgb:
            channels = expected.shape[2]
            assert page.samplesperpixel == channels and page.planarconfig == 1
            if channels == 4:
                assert page.extrasamples == (2,)
                assert page.tags[338].count == 1 and page.tags[338].dtype == 3
            else:
                assert not page.extrasamples
            assert page.tags["BitsPerSample"].value == (expected.dtype.itemsize * 8,) * channels
            assert page.tags["SampleFormat"].value == (1,) * channels
            assert sum(page.databytecounts) == expected.nbytes
            if expected.nbytes > 65536:
                assert len(page.dataoffsets) > 1
        assert page.tags[274].value == 1 and "ImageDescription" not in page.tags
        if profile is None:
            assert 34675 not in page.tags
        else:
            tag = page.tags[34675]
            assert tag.dtype == 7 and tag.count == len(profile) and tag.value == profile
        actual = page.asarray()
        assert actual.dtype == expected.dtype and actual.shape == expected.shape
        assert actual.tobytes() == expected.tobytes()
        resolutions = [Fraction(*page.tags[name].value) for name in ("XResolution", "YResolution")]
        if pitch is None:
            assert page.tags["ResolutionUnit"].value == 1 and resolutions == [1, 1]
        else:
            assert page.tags["ResolutionUnit"].value == 3
            for resolution, wanted in zip(resolutions, pitch):
                assert isclose(10000 / resolution, wanted, rel_tol=1e-8)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    profile_mode = parser.add_mutually_exclusive_group()
    profile_mode.add_argument("--rgb", action="store_true")
    profile_mode.add_argument("--icc", action="store_true")
    parser.add_argument("--icc-reader-manifest", type=lambda path: Path(path).resolve())
    parser.add_argument("--png-icc-writer-manifest", type=lambda path: Path(path).resolve())
    parser.add_argument("--white-is-zero-manifest", type=lambda path: Path(path).resolve())
    parser.add_argument("--indexed-manifest", type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    if args.icc_reader_manifest and not args.icc:
        parser.error("--icc-reader-manifest requires --icc for the RGBA crop checks")
    if args.png_icc_writer_manifest and not args.icc:
        parser.error("--png-icc-writer-manifest requires --icc for the stored TIFF level checks")
    args.output.mkdir()
    root = args.output
    region = args.bin_dir / "qupathxx_region.exe"
    host = args.bin_dir / "qupathxx_format_import.exe"
    prefix = [region, "--format-plugins", args.manifest]
    statuses = {}

    def run(label, *command, refusal=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        statuses[label] = result.returncode
        assert result.returncode == (2 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalog = run("catalog", host, "--format-plugins", args.manifest, "catalog")
    admitted, = catalog["providers"]
    provider = ICC_WRITER if args.icc else RGB_WRITER if args.rgb else WRITER
    assert admitted["provider_id"] == provider and admitted["domain"] == "image-write" and not catalog["diagnostics"]
    module_name = {ICC_WRITER: "qpx_tiff_icc_writer.dll", RGB_WRITER: "qpx_tiff_rgb_writer.dll",
                   WRITER: "qpx_tiff_writer.dll"}[provider]
    with args.manifest.with_name(module_name).open("rb") as module:
        assert admitted["module_sha256"] == file_digest(module, "sha256").hexdigest()
    capability, = run("formats", *prefix, "--formats")["image_writers"]
    assert capability["provider_id"] == provider and capability["export_file"]
    assert capability.get("export_icc_profile", False) == args.icc
    check_stored_level(run, root, region, host, prefix, provider, args.png_icc_writer_manifest)
    if args.white_is_zero_manifest:
        check_white_is_zero(run, root, region, host, prefix, provider, args.white_is_zero_manifest)
    if args.rgb or args.icc:
        check_rgb(run, root, region, host, prefix, provider)
        if args.rgb:
            check_tiff_transparency_mask(run, root, region, host, prefix)
        if args.icc_reader_manifest:
            assert admitted["version"] == "1.1.0"
            check_rgba_icc(run, args, region, host, prefix)
        print(json.dumps({"checks": statuses, "module_sha256": admitted["module_sha256"],
                          "implementation_sha256": admitted["implementation_sha256"]}))
        return

    check_indexed_tiff(run, root, region, host, prefix, args.indexed_manifest)
    pitch = (.325, .634352701)
    source = root / "source.ome.tif"
    data = np.arange(2 * 103 * 121, dtype=np.uint16).reshape(2, 103, 121)
    tifffile.imwrite(source, data, ome=True, photometric="minisblack",
                     metadata={"axes": "CYX", "PhysicalSizeX": pitch[0], "PhysicalSizeY": pitch[1]})
    project = root / "source.qpx"
    run("project-create", host, "project-create", source, project, "--reader", "tiff")
    destination = root / "crop.tif"
    crop = ("--x", 3, "--y", 4, "--width", 107, "--height", 95, "--channel", 1)
    report = run("project-export", *prefix, "--raw-project", project, 1, destination, *crop, "--writer", WRITER)
    expected = data[1, 4:99, 3:110]
    assert report["writer_implementation_sha256"] == admitted["implementation_sha256"]
    assert report["output_bytes"] == destination.stat().st_size
    assert_tiff(destination, expected, pitch)
    reopened = root / "reopened.qpx"
    run("project-reopen", host, "project-create", destination, reopened, "--reader", "tiff")
    bundle = root / "native.zip"
    run("native-reexport", region, "--raw-project", reopened, 1, bundle, "--bundle")
    with ZipFile(bundle) as readback:
        samples = np.load(BytesIO(readback.read("raw.npy")))
        assert samples.tobytes() == expected.tobytes()
        calibration = json.loads(readback.read("receipt.json"))["calibration"]
        for axis, wanted in zip(("width", "height"), pitch):
            assert isclose(calibration[f"base_pixel_{axis}_um"], wanted, rel_tol=1e-7)

    for dtype in map(np.dtype, ("u1", "i1", "u2", "i2", "u4", "i4", "u8", "i8")):
        bounds = np.iinfo(dtype)
        samples = np.array([[bounds.min, bounds.max], [0, bounds.max - 1]], dtype=dtype)
        check_uncalibrated(run, root, prefix, dtype.str[-2:], samples)
    for label, dtype, bits in (
        ("f32", "<f4", np.array([[0x80000000, 0x7fc00071], [0x7f800000, 1]], dtype="<u4")),
        ("f64", "<f8", np.array([[0x8000000000000000, 0x7ff8000000000071],
                                [0x7ff0000000000000, 1]], dtype="<u8")),
    ):
        check_uncalibrated(run, root, prefix, label, bits.view(dtype))

    wide_pitch = (2.9e-6, 1.42301e13)
    wide = root / "wide-pitch.ome.tif"
    wide_output = root / "wide-pitch.tif"
    tifffile.imwrite(wide, data[0], ome=True, photometric="minisblack",
                     metadata={"PhysicalSizeX": wide_pitch[0], "PhysicalSizeY": wide_pitch[1]})
    run("wide-pitch", *prefix, "--raw", wide, wide_output, "--writer", WRITER)
    assert_tiff(wide_output, data[0], wide_pitch)

    refused = root / "refused.tif"
    run("channels-refusal", *prefix, "--raw", source, refused, "--channels", 2, "--writer", WRITER,
        refusal="requires exactly one scalar channel")
    run("budget-refusal", *prefix, "--raw", source, refused, "--writer", WRITER, "--writer-max-bytes", 64,
        refusal="exceeds the output limit")
    for label, metadata, message in (
        ("partial", {"PhysicalSizeX": 1}, "requires both pixel pitches"),
        ("out-of-range", {"PhysicalSizeX": 1e-8, "PhysicalSizeY": 1}, "exceeds the resolution field range"),
    ):
        candidate = root / f"{label}.ome.tif"
        tifffile.imwrite(candidate, data[0], ome=True, photometric="minisblack", metadata=metadata)
        run(f"{label}-refusal", *prefix, "--raw", candidate, refused, "--writer", WRITER, refusal=message)
    assert not refused.exists()
    original = destination.read_bytes()
    run("existing-refusal", *prefix, "--raw", source, destination, "--writer", WRITER,
        refusal="nothing was replaced")
    assert destination.read_bytes() == original
    print(json.dumps({"checks": statuses, "module_sha256": admitted["module_sha256"],
                      "implementation_sha256": admitted["implementation_sha256"],
                      "tifffile": version("tifffile")}, indent=2))


def check_uncalibrated(run, root, prefix, label, samples):
    source = root / f"input-{label}.tif"
    output = root / f"output-{label}.tif"
    tifffile.imwrite(source, samples, photometric="minisblack")
    run(label, *prefix, "--raw", source, output, "--writer", WRITER)
    assert_tiff(output, samples)


def check_white_is_zero(run, root, region, host, plain, provider, manifest):
    write = (region, "--format-plugins", manifest)
    catalog = run("white-catalog", host, "--format-plugins", manifest, "catalog")
    admitted, = catalog["providers"]
    assert admitted["provider_id"] == WHITE_WRITER and not catalog["diagnostics"]
    with manifest.with_name("qpx_tiff_white_is_zero_writer.dll").open("rb") as module:
        assert admitted["module_sha256"] == file_digest(module, "sha256").hexdigest()
    refused = root / "white-refused.tif"
    for dtype in (np.uint8, np.uint16):
        label = dtype.__name__
        pixels = np.arange(12 * 18, dtype=dtype).reshape(12, 18)
        if dtype == np.uint16:
            pixels *= 257
        source = root / f"white-{label}.tif"
        tifffile.imwrite(source, pixels, photometric="miniswhite", resolution=(40000, 20000),
                         resolutionunit="CENTIMETER")
        project = root / f"white-{label}.qpx"
        run(f"white-{label}-link", host, "project-create", source, project, "--reader", "tiff")
        with closing(sqlite3.connect(project)) as db, db:
            db.execute("UPDATE images SET cal_x=0.75, cal_y=1.25 WHERE id=1")
        crop = ("--x", 2, "--y", 3, "--width", 5, "--height", 4)
        expected = pixels[3:7, 2:7]
        direct = root / f"white-{label}-direct.tif"
        saved = root / f"white-{label}-saved.tif"
        run(f"white-{label}-direct", *write, "--raw", source, direct, *crop, "--writer", WHITE_WRITER)
        run(f"white-{label}-saved", *write, "--raw-project", project, 1, saved, *crop, "--writer", WHITE_WRITER)
        assert_tiff(direct, expected, (.25, .5), white_is_zero=True)
        assert_tiff(saved, expected, (.75, 1.25), white_is_zero=True)
        array = root / f"white-{label}.npy"
        run(f"white-{label}-reopen", region, "--raw", saved, array)
        np.testing.assert_array_equal(np.load(array)[..., 0], expected, strict=True)
        original_preview = root / f"white-{label}-source.pam"
        saved_preview = root / f"white-{label}-saved.pam"
        run(f"white-{label}-display-source", region, "--reader", "tiff", source, 2, 3, 0, 5, 4, original_preview)
        run(f"white-{label}-display-saved", region, "--reader", "tiff", saved, 0, 0, 0, 5, 4, saved_preview)
        assert saved_preview.read_bytes() == original_preview.read_bytes()
        run(f"white-{label}-legacy-refusal", *plain, "--raw", source, refused, *crop, "--writer", provider,
            refusal="cannot preserve white-is-zero TIFF polarity")
        assert not refused.exists()
    black = root / "black-source.tif"
    tifffile.imwrite(black, pixels, photometric="minisblack")
    packed = root / "white-packed.tif"
    tifffile.imwrite(packed, pixels > 0, photometric="miniswhite")
    masked = root / "white-masked.tif"
    with tifffile.TiffWriter(masked) as tiff:
        tiff.write(pixels, photometric="miniswhite", subifds=1, metadata=None)
        tiff.write(pixels > 0, photometric=4, subfiletype=4, metadata=None)
    for name, source in (("black", black), ("packed", packed)):
        run(f"white-{name}-refusal", *write, "--raw", source, refused, "--writer", WHITE_WRITER,
            refusal="requires a scalar UInt8 or UInt16 white-is-zero TIFF")
    run("white-masked-refusal", *write, "--raw", masked, refused, "--writer", WHITE_WRITER,
        refusal="cannot preserve the TIFF transparency mask")
    pyramid = root / "white-pyramid.tif"
    overview = pixels[::2, ::2].copy()
    with tifffile.TiffWriter(pyramid) as tiff:
        tiff.write(pixels, photometric="miniswhite", subifds=1, metadata=None,
                   resolution=(40000, 20000), resolutionunit="CENTIMETER")
        tiff.write(overview, photometric="miniswhite", subfiletype=1, metadata=None)
    overview_crop = root / "white-overview-crop.tif"
    run("white-overview", *write, "--raw", pyramid, overview_crop, "--level", 1,
        "--x", 4, "--y", 2, "--width", 3, "--height", 2, "--writer", WHITE_WRITER)
    assert_tiff(overview_crop, overview[1:3, 2:5], (.5, 1), white_is_zero=True)
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


def check_indexed_tiff(run, root, region, host, prefix, manifest):
    source = root / "indexed-source.tif"
    indices = (np.indices((8, 12)).sum(axis=0) % 4).astype(np.uint8)
    palette = np.zeros((256, 3), dtype=np.uint8)
    palette[:4] = [[250, 250, 250], [15, 80, 225], [40, 200, 30], [230, 18, 80]]
    tifffile.imwrite(source, indices, photometric="palette", colormap=palette.T.astype(np.uint16) * 257)
    refused = root / "indexed-refused.tif"
    run("indexed-tiff-refuse", *prefix, "--raw", source, refused, "--width", 6, "--height", 4,
        "--writer", WRITER, refusal="cannot preserve the indexed source palette")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    array = root / "indexed-raw.npy"
    run("indexed-tiff-raw", region, "--raw", source, array, "--width", 6, "--height", 4)
    np.testing.assert_array_equal(np.load(array)[..., 0], indices[:4, :6], strict=True)
    project = root / "indexed-source.qpx"
    run("indexed-tiff-link", host, "project-create", source, project, "--reader", "tiff")
    preview = root / "indexed-display.pam"
    run("indexed-tiff-display", region, "--project-region", project, 1, 0, 0, 0, 6, 4, preview)
    rgba = np.concatenate((palette[indices[:4, :6]], np.full((4, 6, 1), 255, dtype=np.uint8)), axis=2)
    assert preview.read_bytes().split(b"ENDHDR\n", 1)[1] == rgba.tobytes()
    if manifest is None:
        return

    catalog = run("indexed-writer-catalog", host, "--format-plugins", manifest, "catalog")
    admitted, = catalog["providers"]
    assert not catalog["diagnostics"] and admitted["provider_id"] == INDEXED_WRITER
    with manifest.with_name("qpx_tiff_indexed_writer.dll").open("rb") as module:
        assert admitted["module_sha256"] == file_digest(module, "sha256").hexdigest()
    overview = indices[::2, ::2].copy()
    base_table = palette.T.astype(np.uint16) * 257
    reduced_table = np.roll(base_table, 1, axis=0) + 1
    pyramid = root / "indexed-pyramid.tif"
    with tifffile.TiffWriter(pyramid) as tiff:
        tiff.write(indices, photometric="palette", colormap=base_table, subifds=1, metadata=None,
                   resolution=(40000, 20000), resolutionunit="CENTIMETER")
        tiff.write(overview, photometric="palette", colormap=reduced_table, subfiletype=1, metadata=None)
    link = root / "indexed-pyramid.qpx"
    run("indexed-pyramid-link", host, "project-create", pyramid, link, "--reader", "tiff")
    with closing(sqlite3.connect(link)) as db, db:
        db.execute("UPDATE images SET cal_x=0.75, cal_y=1.25 WHERE id=1")
    write = (region, "--format-plugins", manifest)
    for label, route, crop, expected, table, pitch in (
        ("direct", ("--raw", pyramid), (2, 2, 0, 4, 3), indices[2:5, 2:6], base_table, (.25, .5)),
        ("saved", ("--raw-project", link, 1), (2, 2, 1, 4, 3), overview[1:4, 1:5], reduced_table, (1.5, 2.5)),
    ):
        x, y, level, width, height = crop
        output = root / f"indexed-{label}.tif"
        run(f"indexed-{label}", *write, *route, output, "--level", level, "--x", x, "--y", y,
            "--width", width, "--height", height, "--writer", INDEXED_WRITER)
        with tifffile.TiffFile(output) as exported:
            page, = exported.pages
            assert page.photometric == 3 and page.bitspersample == 8 and page.compression == 1
            assert page.tags[320].dtype == 3 and page.tags[320].count == 768
            np.testing.assert_array_equal(page.colormap, table, strict=True)
            np.testing.assert_array_equal(page.asarray(), expected, strict=True)
            assert page.tags["ResolutionUnit"].value == 3
            for axis, wanted in zip(("X", "Y"), pitch):
                numerator, denominator = page.tags[f"{axis}Resolution"].value
                assert isclose(10000 * denominator / numerator, wanted, rel_tol=1e-8)
        native = root / f"indexed-{label}.npy"
        run(f"indexed-{label}-raw", region, "--raw", output, native)
        np.testing.assert_array_equal(np.load(native)[..., 0], expected, strict=True)
        original_preview = root / f"indexed-{label}-source.pam"
        exported_preview = root / f"indexed-{label}-export.pam"
        run(f"indexed-{label}-source-display", region, "--reader", "tiff", pyramid, *crop, original_preview)
        run(f"indexed-{label}-native-display", region, "--reader", "tiff", output, 0, 0, 0, width, height,
            exported_preview)
        assert exported_preview.read_bytes() == original_preview.read_bytes()
    gray = root / "indexed-gray-refusal.tif"
    tifffile.imwrite(gray, indices, photometric="minisblack")
    run("indexed-writer-requires-a-palette", *write, "--raw", gray, refused, "--writer", INDEXED_WRITER,
        refusal="requires a native UInt8 indexed TIFF")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


def check_tiff_transparency_mask(run, root, region, host, prefix):
    source = root / "transparency-mask-pyramid.tif"
    base = np.arange(12 * 18 * 3, dtype=np.uint16).astype(np.uint8).reshape(12, 18, 3)
    overview = base[::2, ::2].copy()
    base_mask = np.indices(base.shape[:2]).sum(axis=0) % 3 != 0
    overview_mask = np.indices(overview.shape[:2]).sum(axis=0) % 2 == 0
    with tifffile.TiffWriter(source) as tiff:
        tiff.write(base, photometric="rgb", subifds=3, metadata=None)
        tiff.write(overview, photometric="rgb", subfiletype=1, metadata=None)
        tiff.write(base_mask, photometric=4, subfiletype=4, metadata=None)
        tiff.write(overview_mask, photometric=4, subfiletype=5, metadata=None)
    project = root / "transparency-mask-pyramid.qpx"
    run("masked-tiff-link", host, "project-create", source, project, "--reader", "tiff")
    refused = root / "masked-tiff-refused.tif"
    for level, (pixels, mask) in enumerate(((base, base_mask), (overview, overview_mask))):
        label = f"masked-tiff-level-{level}"
        x, y, width, height = 2, 4, 4, 3
        left, top = x >> level, y >> level
        expected = pixels[top:top + height, left:left + width]
        alpha = mask[top:top + height, left:left + width]
        crop = ("--x", x, "--y", y, "--level", level, "--width", width, "--height", height, "--channels", 3)
        route = ("--raw", source) if level == 0 else ("--raw-project", project, 1)
        run(f"{label}-refuse", *prefix, *route, refused, *crop, "--writer", RGB_WRITER,
            refusal="cannot preserve the TIFF transparency mask")
        assert not refused.exists()
        array = root / f"{label}.npy"
        run(f"{label}-raw", region, *route, array, *crop)
        np.testing.assert_array_equal(np.load(array), expected, strict=True)
        display = root / f"{label}.pam"
        run(f"{label}-display", region, "--project-region", project, 1, x, y, level, width, height, display)
        rgba = np.concatenate((np.where(alpha[..., None], expected, 0),
                               (255 * alpha).astype(np.uint8)[..., None]), axis=2)
        assert display.read_bytes().split(b"ENDHDR\n", 1)[1] == rgba.tobytes()
    assert not list(root.glob("*.qpx-tmp-*"))


def check_stored_level(run, root, region, host, prefix, provider, png_manifest):
    source = root / "stored-pyramid.tif"
    channels = 1 if provider == WRITER else 3
    tag = "minisblack" if channels == 1 else "rgb"
    base_profile, profile = None, None
    if provider == ICC_WRITER:
        from PIL import ImageCms

        from check_png_icc_reader import linear_rgb_profile

        srgb = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB"))
        base_profile = srgb.tobytes()
        profile = linear_rgb_profile(srgb)
        assert profile != base_profile
    with tifffile.TiffWriter(source) as file:
        for level, (height, width) in enumerate(((96, 128), (48, 64), (24, 32))):
            shape = (height, width) if channels == 1 else (height, width, channels)
            samples = (np.arange(np.prod(shape), dtype=np.uint16).reshape(shape) + level * 20000).astype(np.uint16)
            file.write(samples, photometric=tag, metadata=None, subifds=2 if level == 0 else None,
                       subfiletype=1 if level else None, resolution=(40000, 20000), resolutionunit="CENTIMETER",
                       iccprofile=(base_profile if level == 0 else profile if level == 2 else None))
    expected = samples[2:13, 3:20]
    crop = ("--level", 2, "--x", 13, "--y", 9, "--width", 17, "--height", 11, "--channels", channels)
    writer = ("--writer", provider)
    direct = root / "stored-direct.tif"
    run("stored-level-direct", *prefix, "--raw", source, direct, *crop, *writer)
    assert_tiff(direct, expected, (1, 2), profile)
    linked = root / "stored-source.qpxproj"
    run("stored-level-link", host, "project-create", source, linked, "--reader", "tiff")
    # The project override is a base-level pitch, so the exported pitch must scale it as well.
    with closing(sqlite3.connect(linked)) as db, db:
        db.execute("UPDATE images SET cal_x=0.375, cal_y=0.75 WHERE id=1")
    saved = root / "stored-saved.tif"
    run("stored-level-project", *prefix, "--raw-project", linked, 1, saved, *crop, *writer)
    assert_tiff(saved, expected, (1.5, 3), profile)
    reopened = root / "stored-reopened.qpxproj"
    run("stored-level-reopen", host, "project-create", saved, reopened, "--reader", "tiff")
    bundle = root / "stored-reopened.zip"
    run("stored-level-replay", region, "--raw-project", reopened, 1, bundle, "--channels", channels, "--bundle")
    with ZipFile(bundle) as data:
        actual = np.load(BytesIO(data.read("raw.npy")))
        assert actual.dtype == expected.dtype and actual.tobytes() == expected.tobytes()
        calibration = json.loads(data.read("receipt.json"))["calibration"]
        for field, pitch in (("base_pixel_width_um", 1.5), ("base_pixel_height_um", 3)):
            assert isclose(calibration[field], pitch, rel_tol=1e-7)
    refused = root / "stored-refused.tif"
    run("stored-level-missing", *prefix, "--raw", source, refused, "--level", 9, *writer,
        refusal="Invalid raw pyramid level")
    run("stored-level-partial", *prefix, "--raw", source, refused, "--level", 2, "--x", 124,
        "--width", 2, "--height", 2, "--channels", channels, *writer, refusal="complete valid crop")
    run("stored-level-stack-refusal", *prefix, "--raw", source, refused, *crop, *writer, "--pyramid-levels", 2,
        refusal="does not support pyramid export")
    if profile is not None:
        run("stored-level-icc-missing", *prefix, "--raw", source, refused, "--level", 1, "--channels", channels,
            *writer, refusal="requires an admitted source ICC profile")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    if png_manifest:
        import struct
        import zlib

        from PIL import Image

        from check_png_writer import chunks

        png = root / "stored-direct.png"
        run("stored-level-png", region, "--format-plugins", png_manifest, "--raw", source, png, *crop,
            "--writer", "org.qupathxx.png-icc-writer")
        with Image.open(png) as image:
            assert image.info["icc_profile"] == profile
            provenance = json.loads(image.text["QuPathxx raw crop"])
            assert provenance["source_level"] == {"index": 2, "downsample": 4, "x": 3, "y": 2}
            assert provenance["crop"] == {"x": 13, "y": 9, "width": 17, "height": 11}
        records = list(chunks(png))
        assert (b"pHYs", struct.pack(">IIB", 1000000, 500000, 1)) in records
        expected_rows = b"".join(b"\0" + row.tobytes() for row in expected.astype(">u2"))
        assert zlib.decompress(b"".join(content for tag, content in records if tag == b"IDAT")) == expected_rows


def check_rgb(run, root, region, host, prefix, provider):
    pitch = (.325, .75)
    crop = ("--x", 3, "--y", 4, "--width", 117, "--height", 104)
    writer = ("--writer", provider, "--channels", 3)
    profile = None
    if provider == ICC_WRITER:
        from PIL import ImageCms

        profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    row, col = np.indices((115, 127))
    pattern = np.stack((row * 199 + col, col * 349 + row, row * 157 + col * 187), axis=-1)
    for dtype in (np.uint8, np.uint16):
        label = np.dtype(dtype).name
        source = root / f"source-{label}.ome.tif"
        samples = pattern.astype(dtype)
        tifffile.imwrite(source, samples, ome=True, photometric="rgb", iccprofile=profile,
                         metadata={"axes": "YXS", "PhysicalSizeX": pitch[0], "PhysicalSizeY": pitch[1]})
        expected = samples[4:108, 3:120]
        project = root / f"source-{label}.qpxproj"
        run(f"link-{label}", host, "project-create", source, project, "--reader", "tiff")
        direct, saved = root / f"direct-{label}.tif", root / f"saved-{label}.tif"
        run(f"export-direct-{label}", *prefix, "--raw", source, direct, *crop, *writer)
        run(f"export-saved-{label}", *prefix, "--raw-project", project, 1, saved, *crop, *writer)
        assert_tiff(direct, expected, pitch, profile)
        assert_tiff(saved, expected, pitch, profile)
        assert direct.read_bytes() == saved.read_bytes()
        migrated = root / f"reopened-{label}.qpxproj"
        run(f"reopen-{label}", host, "project-create", saved, migrated, "--reader", "tiff")
        bundle = root / f"replay-{label}.zip"
        run(f"replay-{label}", region, "--raw-project", migrated, 1, bundle, "--channels", 3, "--bundle")
        with ZipFile(bundle) as data:
            actual = np.load(BytesIO(data.read("raw.npy")))
            assert actual.dtype == expected.dtype and actual.tobytes() == expected.tobytes()
            calibration = json.loads(data.read("receipt.json"))["calibration"]
            native_pitch = tuple(calibration[f"base_pixel_{axis}_um"] for axis in ("width", "height"))
            for actual_pitch, wanted in zip(native_pitch, pitch):
                assert isclose(actual_pitch, wanted, rel_tol=1e-7)
        if profile is not None:
            copied = root / f"reexport-{label}.tif"
            run(f"reexport-{label}", *prefix, "--raw-project", migrated, 1, copied, *writer)
            assert_tiff(copied, expected, native_pitch, profile)
    refused = root / "refused.tif"
    if profile is not None:
        check_icc_refusals(run, root, prefix, writer, source, saved, samples, crop, profile)
        check_selected_ifd_icc(run, root, prefix, writer, samples, profile)
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
        return
    run("channels-refusal", *prefix, "--raw", source, refused, "--writer", RGB_WRITER,
        "--channels", 2, refusal="exactly three channels")
    run("budget-refusal", *prefix, "--raw", source, refused, *writer, "--writer-max-bytes", 64,
        refusal="exceeds the output limit")
    tagged = root / "tagged.tif"
    tifffile.imwrite(tagged, samples, photometric="rgb", iccprofile=b"opaque-profile-tag")
    run("icc-refusal", *prefix, "--raw", tagged, refused, *writer, refusal="cannot preserve the source ICC profile")
    associated = root / "associated.tif"
    rgba = np.concatenate((samples, np.full((*samples.shape[:2], 1), 65535, dtype=samples.dtype)), axis=-1)
    tifffile.imwrite(associated, rgba, photometric="rgb", extrasamples=("ASSOCALPHA",))
    run("associated-alpha-refusal", *prefix, "--raw", associated, refused, *writer, refusal="associated alpha")
    check_selected_ifd_icc(run, root, prefix, writer, samples, None)
    signed = root / "signed.tif"
    tifffile.imwrite(signed, samples.view(np.int16), photometric="rgb")
    run("signed-refusal", *prefix, "--raw", signed, refused, *writer, refusal="requires UInt8 or UInt16")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


def check_icc_refusals(run, root, prefix, writer, source, saved, samples, crop, profile):
    refused = root / "refused.tif"
    run("subset-refusal", *prefix, "--raw", source, refused, "--writer", ICC_WRITER, "--channels", 2,
        refusal="requires an admitted source ICC profile")
    run("budget-refusal", *prefix, "--raw", source, refused, *crop, *writer,
        "--writer-max-bytes", saved.stat().st_size - 1, refusal="exceeds its output byte limit")
    for label, candidate_profile, message in (
        ("missing-profile", None, "requires an admitted source ICC profile"),
        ("truncated-profile", profile[:64], "ICC profile size is outside the admitted bounds"),
        ("wrong-color-space", profile[:16] + b"CMYK" + profile[20:], "requires an RGB ICC profile header"),
    ):
        candidate = root / f"{label}.tif"
        tifffile.imwrite(candidate, samples, photometric="rgb", iccprofile=candidate_profile)
        run(label, *prefix, "--raw", candidate, refused, *writer, refusal=message)
    rgba = np.concatenate((samples, np.full((*samples.shape[:2], 1), 32768, dtype=samples.dtype)), axis=-1)
    associated = root / "associated-icc.tif"
    tifffile.imwrite(associated, rgba, photometric="rgb", extrasamples=("ASSOCALPHA",), iccprofile=profile)
    run("associated-alpha-refusal", *prefix, "--raw", associated, refused, "--writer", ICC_WRITER, "--channels", 4,
        refusal="requires an admitted source ICC profile")


def check_selected_ifd_icc(run, root, prefix, writer, samples, profile):
    source = root / "pages-icc.tif"
    second_page = samples[::2, ::2].copy()
    with tifffile.TiffWriter(source) as tiff:
        tiff.write(samples, photometric="rgb", metadata=None)
        tiff.write(second_page, photometric="rgb", metadata=None,
                   resolution=(20000, 10000), resolutionunit="CENTIMETER",
                   iccprofile=profile or b"opaque-profile-tag")
    if profile is None:
        run("second-page-profile-refusal", *prefix, "--raw", source, root / "refused.tif", *writer, "--series", 1,
            refusal="cannot preserve the source ICC profile")
    else:
        output = root / "selected-second-page.tif"
        run("selected-second-page", *prefix, "--raw", source, output, *writer, "--series", 1)
        assert_tiff(output, second_page, (.5, 1), profile)
        run("untagged-first-page-refusal", *prefix, "--raw", source, root / "refused.tif", *writer,
            refusal="requires an admitted source ICC profile")


def check_rgba_icc(run, args, region, host, prefix):
    from PIL import ImageCms

    from check_png_icc_reader import PHYSICAL, chunk, icc_chunk, linear_rgb_profile, write_png

    root = args.output
    png_reader = "org.qupathxx.png-icc"
    reader_plugins = ("--reader-plugins", args.icc_reader_manifest)
    crop = ("--x", 3, "--y", 4, "--width", 117, "--height", 104)
    writer = ("--writer", ICC_WRITER, "--channels", 4)
    profile = linear_rgb_profile(ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")))
    row, col = np.indices((115, 127))
    rgb = (row * 199 + col, col * 349 + row, row * 157 + col * 187)
    for dtype in (np.uint8, np.uint16):
        label = f"rgba-{np.dtype(dtype).name}"
        alpha = np.where((row + col) % 3 == 0, 0, (327 + col) * (109 + row))
        samples = np.stack((*rgb, alpha), axis=-1).astype(dtype)
        source = root / f"{label}.png"
        write_png(source, samples, icc_chunk(profile) + chunk(b"pHYs", PHYSICAL))
        expected = samples[4:108, 3:120]
        transparent = expected[..., 3] == 0
        assert transparent.any() and np.any(expected[transparent, :3])
        project = root / f"{label}-png.qpxproj"
        run(f"{label}-link-png", host, *reader_plugins, "project-create", source, project, "--reader", png_reader)
        direct, saved = root / f"{label}-direct.tif", root / f"{label}-saved.tif"
        run(f"{label}-direct", *prefix, *reader_plugins, "--reader", png_reader, "--raw", source, direct, *crop, *writer)
        run(f"{label}-saved", *prefix, *reader_plugins, "--raw-project", project, 1, saved, *crop, *writer)
        assert_tiff(direct, expected, (.25, .5), profile)
        assert direct.read_bytes() == saved.read_bytes()
        reopened = root / f"{label}-tiff.qpxproj"
        run(f"{label}-link-tiff", host, "project-create", saved, reopened, "--reader", "tiff")
        bundle = root / f"{label}.zip"
        run(f"{label}-reopen", region, "--raw-project", reopened, 1, bundle, "--channels", 4, "--bundle")
        with ZipFile(bundle) as data:
            actual = np.load(BytesIO(data.read("raw.npy")))
            assert actual.dtype == expected.dtype and actual.shape == expected.shape
            assert actual.tobytes() == expected.tobytes()
            calibration = json.loads(data.read("receipt.json"))["calibration"]
            assert (calibration["base_pixel_width_um"], calibration["base_pixel_height_um"]) == (.25, .5)
        copied = root / f"{label}-copy.tif"
        run(f"{label}-reexport", *prefix, "--raw-project", reopened, 1, copied, *writer)
        assert copied.read_bytes() == direct.read_bytes()

    refused = root / "rgba-refused.tif"
    run("rgba-subset-refusal", *prefix, *reader_plugins, "--reader", png_reader, "--raw", source, refused,
        "--writer", ICC_WRITER, "--channels", 3, refusal="requires every RGB or straight RGBA source channel")
    run("rgba-budget-refusal", *prefix, *reader_plugins, "--reader", png_reader, "--raw", source, refused,
        *crop, *writer, "--writer-max-bytes", direct.stat().st_size - 1, refusal="exceeds its output byte limit")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


if __name__ == "__main__":
    main()
