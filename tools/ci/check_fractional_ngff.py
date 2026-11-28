# SPDX-License-Identifier: AGPL-3.0-only
"""Check exact native reads of a stored fractional NGFF 0.4 pyramid."""

import argparse
from contextlib import closing
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess

import numpy as np
import zarr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bin", type=lambda path: Path(path).resolve())
    parser.add_argument("output", type=lambda path: Path(path).resolve())
    parser.add_argument("--writer", type=Path)
    parser.add_argument("--reader", type=Path)
    parser.add_argument("--legacy-writer", type=Path)
    parser.add_argument("--scalar-tiff-writer", type=Path)
    parser.add_argument("--gray-png-writer", type=Path)
    args = parser.parse_args()
    args.output.mkdir()
    source = args.output / "source.ome.zarr"
    group = zarr.open_group(source, mode="w-", zarr_format=2)
    base = (np.arange(20 * 650, dtype="<u2").reshape(20, 650) * 13).astype("<u2")
    reduced = (np.arange(8 * 260, dtype="<u2").reshape(8, 260) * 13 + 10_000).astype("<u2")
    datasets = []
    for index, (array, scale, origin) in enumerate((
        (base, [0.5, 0.25], [64, 128]), (reduced, [1.25, 0.625], [64.375, 128.1875])
    )):
        path = str(index)
        group.create_array(path, data=array, chunks=(4, 64), compressors=None)
        datasets.append({"path": path, "coordinateTransformations": [
            {"type": "scale", "scale": scale}, {"type": "translation", "translation": origin},
        ]})
    axes = [{"name": name, "type": "space", "unit": "micrometer"} for name in ("y", "x")]
    multiscales = [{"version": "0.4", "axes": axes, "datasets": datasets}]
    group.attrs["multiscales"] = multiscales

    region = args.bin / "qupathxx_region.exe"
    projects = args.bin / "qupathxx_format_import.exe"
    checks = []

    def run(label, *command, error=None):
        result = subprocess.run(list(map(str, command)), encoding="utf8", capture_output=True, timeout=60)
        (args.output / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if error else 0), (label, result.returncode, result.stderr)
        if error:
            assert error in result.stderr, (label, result.stderr)
        checks.append(label)
        return json.loads(result.stdout) if result.stdout.startswith("{") else None

    raw = (region, "--reader", "ome-zarr", "--raw", source)
    crop = ("--level", 1, "--x", 5, "--y", 5, "--width", 258, "--height", 4)
    expected = reduced[2:6, 2:260]
    path = args.output / "direct.npy"
    run("direct", *raw, path, *crop)
    np.testing.assert_array_equal(np.load(path)[..., 0], expected)
    path = args.output / "unaligned.npy"
    run("unaligned-origin", *raw, path, "--level", 1,
        "--x", 4, "--y", 2, "--width", 2, "--height", 1)
    np.testing.assert_array_equal(np.load(path)[..., 0], reduced[:1, 1:3])
    project = args.output / "saved.qpx"
    run("project", projects, "project-create", source, project, "--reader", "ome-zarr")
    path = args.output / "saved.npy"
    run("reopen", region, "--raw-project", project, 1, path, *crop)
    np.testing.assert_array_equal(np.load(path)[..., 0], expected)
    path = args.output / "array-indices.npy"
    receipt = run("array-indices", *raw, path, "--level-coordinates", "--level", 1,
                  "--x", 2, "--y", 2, "--width", 258, "--height", 4)
    np.testing.assert_array_equal(np.load(path)[..., 0], expected)
    assert receipt["level_downsample"] == 2.5
    assert receipt["pixel_width_um"] == 0.625 and receipt["pixel_height_um"] == 1.25
    grid = receipt["source_grid"]
    assert (grid["level_x"], grid["level_y"]) == (2, 2)
    assert grid["scale"] == [1.25, 0.625] and grid["translation"] == [64.375, 128.1875]
    path = args.output / "padded.npy"
    receipt = run("negative-origin", *raw, path, "--with-validity", "--level", 1,
                  "--x", -1, "--y", -1, "--width", 4, "--height", 3)
    padded = np.zeros((3, 4), dtype="<u2")
    padded[1:, 1:] = reduced[:2, :3]
    samples = np.load(path)
    np.testing.assert_array_equal(samples["values"][..., 0], padded)
    valid = np.zeros((3, 4), dtype=bool)
    valid[1:, 1:] = True
    np.testing.assert_array_equal(samples["valid"], valid)
    assert receipt["valid_pixels"] == 6

    display = args.output / "display.pam"
    run("viewport", region, "--reader", "ome-zarr", source, 5, 5, 1, 258, 4, display)
    header, samples = display.read_bytes().split(b"ENDHDR\n", 1)
    assert b"WIDTH 258\nHEIGHT 4\nDEPTH 4\n" in header
    rgba = np.frombuffer(samples, np.uint8).reshape(4, 258, 4)
    gray = np.floor(expected.astype(np.float64) * 255 / 65535 + 0.5).astype(np.uint8)
    np.testing.assert_array_equal(rgba[..., :3], np.repeat(gray[..., None], 3, axis=2))
    assert (rgba[..., 3] == 255).all()

    # Same raw arrays, but an off-center metadata transform must be refused.
    shifted = args.output / "off-center.ome.zarr"
    shutil.copytree(source, shifted)
    datasets[1]["coordinateTransformations"][1]["translation"][1] += 0.25
    zarr.open_group(shifted, mode="r+").attrs["multiscales"] = multiscales
    refused = args.output / "refused.npy"
    run("off-center", *raw[:-1], shifted, refused, *crop, error="translation does not match the pixel-center lattice")
    assert not refused.exists()
    if args.scalar_tiff_writer or args.gray_png_writer:
        check_flat_exports(args, run, raw, project, expected)
    if args.writer:
        writer = ("--format-plugins", args.writer.resolve())
        row, = run("writer-capability", region, *writer, "--formats")["image_writers"]
        assert row["export_fractional_pyramid_scales"] is True
        output = args.output / "copied.ome.zarr"
        write = ("--pyramid-levels", 2, "--writer", "org.qupathxx.ome-zarr-stack-writer")
        report = run("copy-direct", region, *writer, *raw[1:], output, *write)
        assert report["pyramid_levels"] == 2 and report["valid_pixels"] == 20 * 650 + 8 * 260
        copied = args.output / "saved-crop.ome.zarr"
        run("copy-saved", region, *writer, "--raw-project", project, 1, copied, *write,
            "--x", 5, "--y", 5, "--width", 645, "--height", 15)
        for dest, expected_base, expected_level in ((output, base, reduced),
                                                    (copied, base[5:, 5:], reduced[2:, 2:])):
            store = zarr.open_group(dest, mode="r")
            np.testing.assert_array_equal(store["0"][0, 0, 0], expected_base)
            np.testing.assert_array_equal(store["1"][0, 0, 0], expected_level)
            attrs = store.attrs.asdict()
            ds = attrs["ome"]["multiscales"][0]["datasets"]
            assert ds[1]["coordinateTransformations"] == [
                {"type": "scale", "scale": [1, 1, 1, 1.25, 0.625]},
                {"type": "translation", "translation": [0, 0, 0, 0.375, 0.1875]},
            ]
            provenance = json.loads(attrs["qpx_raw_region"])
            assert provenance["source_pyramid_scales"] == [1, 2.5]
            assert provenance["source_grid"]["translation"] == [64, 128]
        read = ("--reader-plugins", args.reader.resolve())
        reopened = args.output / "export-reopen.qpx"
        run("copy-link", projects, *read, "project-create", copied, reopened, "--reader", "org.qupathxx.ngff05")
        path = args.output / "copied-level.npy"
        run("copy-reopen", region, *read, "--raw-project", reopened, 1, path,
            "--level", 1, "--width", 258, "--height", 6)
        np.testing.assert_array_equal(np.load(path)[..., 0], reduced[2:, 2:])
        if args.scalar_tiff_writer or args.gray_png_writer:
            check_ngff05_flat_exports(args, run, read, output, reopened, expected)
        recopy = args.output / "recopy.ome.zarr"
        run("copy-from-ngff05", region, *read, *writer, "--raw-project", reopened, 1, recopy, *write)
        store = zarr.open_group(recopy, mode="r")
        np.testing.assert_array_equal(store["0"][0, 0, 0], base[5:, 5:])
        np.testing.assert_array_equal(store["1"][0, 0, 0], reduced[2:, 2:])
        assert store.attrs["ome"]["multiscales"] == zarr.open_group(copied, mode="r").attrs["ome"]["multiscales"]
        run("copy-unaligned", region, *writer, *raw[1:], refused, *write, "--x", 1, "--width", 649,
            error="Pyramid crop must align")
        run("legacy-copy", region, "--format-plugins", args.legacy_writer.resolve(), *raw[1:], refused, *write,
            error="does not support fractional source scales")
        assert not refused.exists() and not list(args.output.glob("*.qpx-tmp-*"))
    print(json.dumps({"passed": True, "checks": checks}))


def check_ngff05_flat_exports(args, run, read, source, project, expected):
    from check_plain_tiff_writer import assert_tiff

    root = args.output
    region = args.bin / "qupathxx_region.exe"
    direct = ("--reader", "org.qupathxx.ngff05", "--raw", source)
    crop = ("--level", 1, "--width", 258, "--height", 4)
    overridden = root / "ngff05-flat-override.qpx"
    shutil.copyfile(project, overridden)
    with closing(sqlite3.connect(overridden)) as db, db:
        db.execute("UPDATE images SET cal_x=0.5, cal_y=1.0 WHERE id=1")
    for suffix, manifest, provider in (
        ("tif", args.scalar_tiff_writer, "org.qupathxx.tiff-writer"),
        ("png", args.gray_png_writer, "org.qupathxx.png-gray-writer"),
    ):
        if manifest is None:
            continue
        write = (region, *read, "--format-plugins", manifest.resolve())
        switch = ("--writer", provider)
        plain, saved = (root / f"ngff05-flat-{route}.{suffix}" for route in ("direct", "saved"))
        first = run(f"ngff05-flat-{suffix}-direct", *write, *direct, plain, *crop, *switch, "--x", 6, "--y", 7)
        second = run(f"ngff05-flat-{suffix}-project", *write, "--raw-project", overridden, 1, saved, *crop, *switch)
        for report, xy, pitch in ((first, (2, 2), (.625, 1.25)), (second, (0, 0), (1.25, 2.5))):
            assert report["source_level"] == {"index": 1, "downsample": 2.5, "x": xy[0], "y": xy[1]}
            assert (report["pixel_width_um"], report["pixel_height_um"]) == pitch
            assert report["reader"] == "org.qupathxx.ngff05" and report["reader_snapshot"]
        if suffix == "tif":
            assert_tiff(plain, expected, (.625, 1.25))
            assert_tiff(saved, expected, (1.25, 2.5))
            output = root / "ngff05-flat-reopened.npy"
            run("ngff05-flat-native-reopen", region, "--raw", saved, output)
            np.testing.assert_array_equal(np.load(output)[..., 0], expected)
        else:
            import struct

            from PIL import Image
            from check_png_writer import chunks

            for output, report, ppm in ((plain, first, (1600000, 800000)), (saved, second, (800000, 400000))):
                assert (b"pHYs", struct.pack(">IIB", *ppm, 1)) in list(chunks(output))
                with Image.open(output) as image:
                    np.testing.assert_array_equal(np.asarray(image), expected)
                    provenance = json.loads(image.text["QuPathxx raw crop"])
                    assert provenance["source_level"] == report["source_level"]
                    assert len(provenance["reader_snapshot_sha256"]) == 64
        refused = root / f"ngff05-flat-refused.{suffix}"
        run(f"ngff05-flat-{suffix}-array-refusal", *write, *direct, refused, *crop, *switch, "--level-coordinates",
            error="Level coordinates require the built-in OME-Zarr reader")
        run(f"ngff05-flat-{suffix}-partial", *write, *direct, refused, *crop, *switch, "--x", 8,
            error="complete valid crop")
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


def check_flat_exports(args, run, raw, project, expected):
    from check_plain_tiff_writer import assert_tiff

    root = args.output
    region = raw[0]
    override = root / "flat-override.qpx"
    shutil.copyfile(project, override)
    with closing(sqlite3.connect(override)) as db, db:
        db.execute("UPDATE images SET cal_x=0.5, cal_y=1.0 WHERE id=1")
    array_crop = ("--level-coordinates", "--level", 1, "--x", 2, "--y", 2, "--width", 258, "--height", 4)
    physical_crop = ("--level", 1, "--x", 5, "--y", 5, "--width", 258, "--height", 4)
    for suffix, manifest, provider in (
        ("tif", args.scalar_tiff_writer, "org.qupathxx.tiff-writer"),
        ("png", args.gray_png_writer, "org.qupathxx.png-gray-writer"),
    ):
        if manifest is None:
            continue
        write = (region, "--format-plugins", manifest.resolve())
        switch = ("--writer", provider)
        direct = root / f"flat-direct.{suffix}"
        array = root / f"flat-array.{suffix}"
        saved = root / f"flat-saved.{suffix}"
        receipt = run(f"flat-{suffix}-direct", *write, *raw[1:], direct, *physical_crop, *switch)
        assert receipt["coordinate_space"] == "level-zero" and receipt["level_downsample"] == 2.5
        grid = receipt["source_grid"]
        assert (grid["level_x"], grid["level_y"]) == (2, 2)
        assert grid["scale"] == [1.25, 0.625] and grid["translation"] == [64.375, 128.1875]
        receipt = run(f"flat-{suffix}-array", *write, *raw[1:], array, *array_crop, *switch)
        assert receipt["coordinate_space"] == "level-array" and receipt["source_grid"] == grid
        receipt = run(f"flat-{suffix}-project", *write, "--raw-project", override, 1, saved, *array_crop, *switch)
        assert (receipt["pixel_width_um"], receipt["pixel_height_um"]) == (1.25, 2.5)
        assert receipt["source_grid"] == grid
        if suffix == "tif":
            assert_tiff(direct, expected, (.625, 1.25))
            assert direct.read_bytes() == array.read_bytes()
            assert_tiff(saved, expected, (1.25, 2.5))
            reopened = root / "flat-reopened.npy"
            run("flat-native-reopen", region, "--raw", saved, reopened)
            np.testing.assert_array_equal(np.load(reopened)[..., 0], expected)
        else:
            import struct

            from PIL import Image
            from check_png_writer import chunks

            for path, spacing, level_coords in ((direct, (1600000, 800000), False),
                                                 (array, (1600000, 800000), True),
                                                 (saved, (800000, 400000), True)):
                assert (b"pHYs", struct.pack(">IIB", *spacing, 1)) in list(chunks(path))
                with Image.open(path) as image:
                    np.testing.assert_array_equal(np.asarray(image), expected)
                    provenance = json.loads(image.text["QuPathxx raw crop"])
                    assert provenance["source_grid"] == grid
                    assert provenance["source_level"] == {"index": 1, "downsample": 2.5, "x": 2, "y": 2}
                    assert provenance.get("coordinate_space", "level-zero") == ("level-array" if level_coords else "level-zero")
                    assert (provenance["crop"]["x"], provenance["crop"]["y"]) == ((2, 2) if level_coords else (5, 5))
                    assert ("project" in provenance) == (path == saved)
        refused = root / f"flat-refused.{suffix}"
        run(f"flat-{suffix}-partial", *write, *raw[1:], refused, "--level-coordinates", "--level", 1,
            "--x", 259, "--width", 2, "--height", 2, *switch, error="complete valid crop")
        run(f"flat-{suffix}-stack", *write, *raw[1:], refused, *array_crop, *switch, "--pyramid-levels", 2,
            error="does not support pyramid export")
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


if __name__ == "__main__":
    main()
