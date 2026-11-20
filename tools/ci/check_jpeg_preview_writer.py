# SPDX-License-Identifier: AGPL-3.0-only
"""Verify a saved display crop through JPEG-only review and native reopen."""

import argparse
from hashlib import file_digest
import json
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image
import tifffile


WRITER = "org.qupathxx.jpeg-preview-writer"


def sha(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "writer_manifest", "jpeg_reader", "png_reader", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output
    root.mkdir()
    region = args.bin_dir / "qupathxx_region.exe"
    host = args.bin_dir / "qupathxx_format_import.exe"
    write = (region, "--format-plugins", args.writer_manifest)
    checks = {}

    def run(label, *command, status=0, refusal=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == status, (label, result.returncode, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalog = run("writer-catalog", *write, "--formats")
    writer, = catalog["image_writers"]
    assert writer["provider_id"] == WRITER and writer["export_preview"] and writer["export_file"]
    assert not writer["export_stack"] and not writer["export_pyramid"]
    source = root / "source.tif"
    pixels = np.random.default_rng(75623).integers(0, 256, size=(242, 286, 3), dtype=np.uint8)
    with tifffile.TiffWriter(source) as tiff:
        tiff.write(pixels, photometric="rgb", resolution=(40000, 20000), resolutionunit="CENTIMETER", subifds=1)
        tiff.write(pixels[::2, ::2], photometric="rgb", subfiletype=1)
    project = root / "Review.qpx"
    run("project-create", host, "project-create", source, project, "--reader", "tiff")
    protected = {path: sha(path) for path in (source, project)}
    saved = ("--project-region", project, 1)
    crop = (24, 18, 0, 241, 193)
    pam = root / "display.pam"
    original = run("pam", region, *saved, *crop, pam, "--receipt")
    assert original["format"] == "pam-rgba8" and original["sha256"] == sha(pam)
    display = np.frombuffer(pam.read_bytes().split(b"ENDHDR\n", 1)[1], dtype=np.uint8).reshape(193, 241, 4)
    assert np.all(display[:, :, 3] == 255)
    np.testing.assert_array_equal(display[:, :, :3], pixels[18:211, 24:265])

    dest = root / "crop.jpg"
    report = run("preview", *write, *saved, *crop, dest, "--writer", WRITER)
    assert report["schema"] == original["schema"] and report["format"] == "jpeg-preview"
    assert report["writer_id"] == WRITER and report["writer_sha256"] == writer["implementation_sha256"]
    assert report["region"] == original["region"] and report["project"] == original["project"]
    assert report["project"]["project_sha256"] == protected[project]
    assert report["sha256"] == sha(dest) and report["bytes"] == dest.stat().st_size > 16384
    assert report["calibration"] == {"level_downsample": 1, "pixel_width_um": .25, "pixel_height_um": .5}
    decoded = jpeg_pixels(dest, (241, 193), (40000, 20000))
    error = np.abs(decoded.astype(int) - display[:, :, :3].astype(int))
    assert 0 < error.mean() <= 4 and error.max() <= 24, (error.mean(), error.max())

    native = root / "native.npy"
    run("native-reopen", region, "--reader-plugins", args.jpeg_reader, "--reader", "org.qupathxx.jpeg",
        "--raw", dest, native, "--channels", 3)
    native_pixels = np.load(native)
    assert native_pixels.dtype == np.uint8 and native_pixels.shape == decoded.shape
    assert np.abs(native_pixels.astype(int) - decoded.astype(int)).max() <= 1

    lower = root / "lower.jpg"
    small = (24, 18, 1, 44, 32)
    lower_report = run("pyramid-preview", *write, *saved, *small, lower, "--writer", WRITER)
    assert lower_report["calibration"] == {"level_downsample": 2, "pixel_width_um": .5, "pixel_height_um": 1}
    lower_pixels = jpeg_pixels(lower, (44, 32), (20000, 10000))
    assert np.abs(lower_pixels.astype(int) - pixels[18:82:2, 24:112:2].astype(int)).mean() <= 4

    microscopic = root / "fine.tif"
    tifffile.imwrite(microscopic, pixels[:12, :16], photometric="rgb", resolution=(100000, 20000), resolutionunit="CENTIMETER")
    fine_project, fine_crop = root / "fine.qpx", root / "fine.jpg"
    run("fine-project", host, "project-create", microscopic, fine_project, "--reader", "tiff")
    fine_report = run("fine-pitch", *write, "--project-region", fine_project, 1, 0, 0, 0, 16, 12, fine_crop,
                      "--writer", WRITER)
    assert fine_report["calibration"]["pixel_width_um"] == .1
    assert fine_report["calibration"]["pixel_height_um"] == .5
    jpeg_pixels(fine_crop, (16, 12), (65535, 13107), unit=0)

    alpha_source, alpha_project = root / "alpha.png", root / "alpha.qpx"
    alpha = np.full((12, 16, 4), 255, dtype=np.uint8)
    alpha[3, 5] = (48, 123, 211, 128)
    Image.fromarray(alpha).save(alpha_source)
    read_png = ("--reader-plugins", args.png_reader)
    run("alpha-project", host, *read_png, "project-create", alpha_source, alpha_project, "--reader", "org.qupathxx.png")
    refused = root / "refused.jpg"
    run("alpha-refusal", *write, *read_png, "--project-region", alpha_project, 1, 0, 0, 0, 16, 12,
        refused, "--writer", WRITER, status=1, refusal="requires an opaque crop")
    run("padding-refusal", *write, *saved, -1, 0, 0, 10, 10, refused, "--writer", WRITER,
        status=1, refusal="requires an opaque crop")
    run("raw-route-refusal", *write, "--raw-project", project, 1, refused, "--width", 4, "--height", 4,
        "--writer", WRITER, status=2, refusal="requires the project display preview route")
    run("existing-refusal", *write, *saved, *crop, dest, "--writer", WRITER, status=1, refusal="nothing was replaced")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*")) and sha(dest) == report["sha256"]
    assert {path: sha(path) for path in protected} == protected

    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert entry["abi"] == 10
    module = args.writer_manifest.parent / entry["module"]["path"]
    assert sha(module) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "module_sha256": sha(module), "region_sha256": sha(region),
                      "pillow": Image.__version__, "mean_error": float(error.mean()), "max_error": int(error.max())}, indent=2))


def jpeg_pixels(path, size, density, unit=2):
    data = path.read_bytes()
    assert data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9")
    with Image.open(path) as image:
        assert image.format == "JPEG" and image.mode == "RGB" and image.size == size
        assert not image.info.get("progressive") and all(component[1:3] == (1, 1) for component in image.layer)
        assert image.info["jfif_unit"] == unit
        assert image.info["jfif_density"] == density
        return np.asarray(image)


if __name__ == "__main__":
    main()
