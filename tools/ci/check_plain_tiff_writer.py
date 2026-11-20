# SPDX-License-Identifier: AGPL-3.0-only
"""Replay native plain TIFF exchange and verify its standard tags and exact samples."""

import argparse
from fractions import Fraction
from hashlib import file_digest
from importlib.metadata import version
from io import BytesIO
import json
from math import isclose
from pathlib import Path
import subprocess
from zipfile import ZipFile

import numpy as np
import tifffile


WRITER = "org.qupathxx.tiff-writer"


def assert_tiff(path, expected, pitch=None):
    with tifffile.TiffFile(path) as image:
        assert not image.is_bigtiff and not image.is_ome and len(image.pages) == 1
        page = image.pages[0]
        assert page.axes == "YX" and page.photometric == 1 and page.compression == 1
        assert page.tags[274].value == 1 and "ImageDescription" not in page.tags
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
    args = parser.parse_args()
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
    assert admitted["provider_id"] == WRITER and admitted["domain"] == "image-write" and not catalog["diagnostics"]
    with args.manifest.with_name("qpx_tiff_writer.dll").open("rb") as module:
        assert admitted["module_sha256"] == file_digest(module, "sha256").hexdigest()
    capability, = run("formats", *prefix, "--formats")["image_writers"]
    assert capability["provider_id"] == WRITER and capability["export_file"]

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


if __name__ == "__main__":
    main()
