# SPDX-License-Identifier: AGPL-3.0-only
"""Replay a QuPath-authored RGB raster project through the native CLI."""

import argparse
from contextlib import closing
from hashlib import file_digest, sha256
import json
from pathlib import Path
import subprocess
import sqlite3
import struct
import zlib

import numpy as np


def digest(path):
    with path.open("rb") as file:
        return file_digest(file, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "reader_manifest", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--fixture", type=lambda value: Path(value).resolve(),
                        default=Path(__file__).resolve().parents[2] / "tests/fixtures/qupath-png-project-0.7.0")
    parser.add_argument("--reader-id", choices=("org.qupathxx.png", "org.qupathxx.jpeg", "org.qupathxx.bmp"),
                        default="org.qupathxx.png")
    parser.add_argument("--legacy-reader", type=lambda value: Path(value).resolve())
    parser.add_argument("--source", type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    fixture = args.fixture
    reference = json.loads((fixture / "reference.json").read_bytes())
    original = fixture / "project/project.qpproj"
    source = args.source
    if source is None:
        source, = (fixture / "images").iterdir()
    label = args.reader_id.rsplit(".", 1)[-1].upper()
    original_hashes = {p: digest(p) for p in (original, source, original.parent / "data/1/data.qpdata")}
    host = args.bin / "qupathxx_format_import.exe"
    region = args.bin / "qupathxx_region.exe"
    read = ("--reader-plugins", args.reader_manifest)
    override = ("--source", reference["entry"], source)
    checks = {}

    def run(name, *command, expected=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (args.output / f"{name}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if expected else 0), (name, result.returncode, result.stderr)
        if expected:
            assert expected in result.stderr, (name, result.stderr)
        checks[name] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else None

    unavailable = run("without-plugin", host, "qupath-project-preview", original, *override)
    assert not unavailable["images"][0]["available"]
    assert unavailable["issues"][0]["code"] == "unavailable_image"
    assert f"requires the optional native {label} reader plugin" in unavailable["issues"][0]["message"]
    if args.legacy_reader:
        legacy = run("without-stored-orientation", host, "--reader-plugins", args.legacy_reader,
                     "qupath-project-preview", original, *override)
        assert not legacy["images"][0]["available"]
        assert legacy["issues"][0]["code"] == "unavailable_image"
        assert "accepts no options" in legacy["issues"][0]["message"]
    preview = run("preview", host, *read, "qupath-project-preview", original, *override)
    assert not preview["issues"]
    image, = preview["images"]
    assert image["available"] and image["reader"] == args.reader_id and image["objects"] == 1
    assert image["source_id"] == reference["entry"] and image["source_object_ids"] == [reference["annotation_id"]]
    native = args.output / "imported.qpxproj"
    stale = args.output / "stale.qpxproj"
    run("stale-review", host, *read, "qupath-project-import", original, stale, *override,
        "--expect-review", "0" * 64, expected="review")
    assert not stale.exists()
    run("import", host, *read, "qupath-project-import", original, native, *override,
        "--expect-review", preview["review_sha256"])
    raw = args.output / "rgb.npy"
    info = run("native-rgb", region, *read, "--raw-project", native, image["native_id"], raw, "--channels", 3)
    assert info["reader"] == image["reader"] and info["reader_snapshot"]["implementation"]["provider_id"] == image["reader"]
    if label == "JPEG":
        assert info["reader_snapshot"]["implementation"]["options"] == {"orientation": "stored"}
    if label == "BMP":
        metadata = json.loads(original.read_bytes())["images"][0]["serverBuilder"]["metadata"]
        calibration = metadata["pixelCalibration"]
        axes = [calibration[key] for key in ("pixelWidth", "pixelHeight")]
        assert [axis["unit"] for axis in axes] == ["µm", "µm"]
        expected_pitch = tuple(axis["value"] for axis in axes)
        raw_metadata = info["reader_snapshot"]["raw"]
        assert (raw_metadata["pixel_width_um"], raw_metadata["pixel_height_um"]) == expected_pitch
        with closing(sqlite3.connect(native.as_uri() + "?mode=ro", uri=True)) as db:
            pitch, = db.execute("SELECT cal_x,cal_y FROM images")
        assert tuple(map(float, pitch)) == expected_pitch
    rgb = np.load(raw)
    assert rgb.shape == (reference["height"], reference["width"], 3) and rgb.dtype == np.uint8
    assert sha256(rgb.tobytes()).hexdigest() == reference["rgb_sha256"]
    saved_builder = json.loads(original.read_bytes())["images"][0]["serverBuilder"]
    if label == "PNG" and saved_builder["providerClassName"] == "qupath.imagej.images.servers.ImageJServerBuilder":
        # Retain source pixels and dimensions while making one actually used RGB color transparent.
        encoded = source.read_bytes()
        assert encoded[8:16] == b"\0\0\0\rIHDR" and encoded[24:26] == b"\x08\x02" and b"tRNS" not in encoded
        transparency = b"tRNS" + struct.pack(">HHH", *rgb[0, 0])
        chunk = struct.pack(">I", len(transparency) - 4) + transparency + struct.pack(">I", zlib.crc32(transparency))
        transparent = args.output / "rgb-transparency.png"
        transparent.write_bytes(encoded[:33] + chunk + encoded[33:])
        replacement = ("--source", reference["entry"], transparent)
        refused = run("transparent-preview", host, *read, "qupath-project-preview", original, *replacement)
        assert not refused["images"][0]["available"]
        assert refused["issues"][0]["code"] == "unavailable_image"
        assert "opaque 8-bit RGB source" in refused["issues"][0]["message"]
        refused_output = args.output / "transparent.qpxproj"
        run("transparent-import", host, *read, "qupath-project-import", original, refused_output,
            *replacement, "--expect-review", refused["review_sha256"], expected="reported losses")
        assert not refused_output.exists()
    out = args.output / "annotation.geojson"
    run("native-annotation", host, *read, "geojson-export", native, image["native_id"], out)
    feature, = json.loads(out.read_bytes())["features"]
    assert str(feature["id"]) == str(image["imported_object_ids"][0])
    assert feature["properties"]["name"] == reference["name"]
    assert feature["properties"]["measurements"]["Reviewed area"] == reference["area"]
    assert feature["geometry"]["qupathxx"]["bounds"] == reference["bounds"]
    assert original_hashes == {path: digest(path) for path in original_hashes}
    print(json.dumps({"passed": True, "checks": checks, "rgb_sha256": reference["rgb_sha256"],
                      "reader_manifest_sha256": digest(args.reader_manifest)}))


if __name__ == "__main__":
    main()
