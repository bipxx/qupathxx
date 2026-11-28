# SPDX-License-Identifier: AGPL-3.0-only
"""Verify native ImageJ TIFF C/Z/T samples against independently decoded TIFF."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess

import numpy as np
import tifffile


PROVIDER = "org.qupathxx.imagej-tiff"
SAVED_ANNOTATION = "61ffd7a4-b368-4d5d-af6b-6d675641907c"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_migration(run, project_cli, region_cli, readers, root, qpproj, source, cube, module_sha):
    inputs = {path: digest(path) for path in (qpproj, qpproj.parent / "data/1/data.qpdata", source)}
    preview = (project_cli, *readers, "qupath-project-preview", qpproj)
    unavailable = run("migration-no-plugin", project_cli, "qupath-project-preview", qpproj)
    assert not unavailable["images"][0]["available"]
    assert PROVIDER in unavailable["issues"][0]["message"]
    wrong = run("migration-wrong-reader", *preview, "--source-reader", 1, "org.qupathxx.png")
    assert not wrong["images"][0]["available"] and wrong["issues"][0]["code"] == "unavailable_image"
    assert "requires the native ImageJ TIFF reader" in wrong["issues"][0]["message"]
    reviewed = run("migration-preview", *preview)
    image, = reviewed["images"]
    assert not reviewed["issues"] and image["available"] and image["reader"] == PROVIDER
    assert image["source_object_ids"] == [SAVED_ANNOTATION] and image["imported_object_ids"] == [1]
    assert Path(image["source_path"]) == source
    project = root / "migrated.qpxproj"
    run("migration-apply", project_cli, *readers, "qupath-project-import", qpproj, project,
        "--expect-review", reviewed["review_sha256"])

    geojson = root / "migrated.geojson"
    run("migration-annotation", project_cli, *readers, "geojson-export", project, 1, geojson)
    feature, = json.loads(geojson.read_bytes())["features"]
    assert feature["id"] == "1" and feature["properties"]["name"] == "Plane-specific annotation"
    assert feature["properties"]["measurements"] == {"Synthetic intensity": 43.125}
    geometry = feature["geometry"]
    assert geometry["plane"] == {"c": 1, "z": 2, "t": 1}
    assert geometry["coordinates"] == [[[1, 2], [5, 2], [5, 5], [1, 5], [1, 2]]]

    for time, z in np.ndindex(cube.shape[:2]):
        key = f"migration-reopen-{time}-{z}"
        output = root / (key + ".npy")
        report = run(key, region_cli, *readers, "--raw-project", project, 1, output,
                     "--time", time, "--z", z, "--channels", 2)
        snapshot = report["reader_snapshot"]
        assert snapshot["implementation"]["module_sha256"] == module_sha
        raw = snapshot["raw"]
        assert (raw["pixel_width_um"], raw["pixel_height_um"]) == (.25, .5)
        assert report["project_axes"] == {"timepoint_seconds": time*2.25, "z_position_um": z*1.5,
                                          "z_spacing_um": 1.5}
        expected = np.moveaxis(cube[time, z], 0, -1)
        actual = np.load(output)
        assert actual.dtype == expected.dtype and actual.tobytes() == expected.tobytes()
    assert all(digest(path) == before for path, before in inputs.items())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    parser.add_argument("--reference", type=lambda path: Path(path).resolve())
    parser.add_argument("--qupath-project", type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    if args.qupath_project and not args.reference:
        parser.error("--qupath-project requires --reference")
    root = args.output
    root.mkdir()
    cli = args.bin / "qupathxx_region.exe"
    project_cli = args.bin / "qupathxx_format_import.exe"
    readers = ("--reader-plugins", args.manifest)
    checks = {}

    def run(label, *cmd, refusal=None):
        result = subprocess.run([str(item) for item in cmd], capture_output=True, text=True,
                                encoding="utf-8", timeout=60)
        (root / (label + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == (2 if refusal else 0), (label, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout else None

    catalog = run("admission", cli, *readers, "--readers")
    provider, = (reader for reader in catalog["readers"] if reader["provider_id"] == PROVIDER)
    assert provider["available"] and provider["raw_samples"] and provider["display_rgba"]
    fixture = np.arange(2*3*2*7*9, dtype=np.uint16).reshape(2, 3, 2, 7, 9)*53
    little = root / "calibrated.tif"
    big = root / "big-endian.tif"
    floats = root / "float32.tif"
    bytes_source = root / "uint8.tif"
    metadata = {"axes": "TZCYX", "unit": "um", "spacing": 1.5, "finterval": 2.25, "tunit": "sec"}
    for path, endian in [(little, "<"), (big, ">")]:
        tifffile.imwrite(path, fixture, imagej=True, byteorder=endian, photometric="minisblack",
                         rowsperstrip=3, resolution=(4, 2), metadata=metadata)
    float_values = fixture.astype(np.float32)/2048
    float_values.view(np.uint32)[1, 2, 1, 3, :3] = [0x80000000, 0x7fc01234, 0xff800000]
    tifffile.imwrite(floats, float_values, imagej=True, byteorder=">", photometric="minisblack",
                     resolution=(4, 2), metadata=metadata)
    tifffile.imwrite(bytes_source, (fixture % 251).astype(np.uint8), imagej=True, photometric="minisblack",
                     resolution=(4, 2), metadata=metadata)

    sources = {"little": little, "big": big, "float": floats, "uint8": bytes_source}
    if args.reference:
        sources["imagej"] = args.reference
        np.testing.assert_array_equal(tifffile.imread(args.reference), fixture)
    for label, source in sources.items():
        before = digest(source)
        cube = tifffile.imread(source)
        assert cube.shape == (2, 3, 2, 7, 9)
        for time, z in ((0, 0), (0, 2), (1, 0), (1, 2)):
            key = f"{label}-{time}-{z}"
            output = root / (key + ".npy")
            report = run(key, cli, *readers, "--reader", PROVIDER, "--raw", source, output,
                         "--time", time, "--z", z, "--channels", 2, "--x", 1, "--y", 3,
                         "--width", 7, "--height", 4)
            raw = report["reader_snapshot"]["raw"]
            assert (raw["channels"], raw["z_planes"], raw["timepoints"]) == (2, 3, 2)
            assert (raw["pixel_width_um"], raw["pixel_height_um"], raw["z_spacing_um"],
                    raw["time_interval_seconds"]) == (.25, .5, 1.5, 2.25)
            result = np.load(output)
            expected = np.moveaxis(cube[time, z, :, 3:7, 1:8], 0, -1)
            assert result.dtype == expected.dtype and result.tobytes() == expected.tobytes()
        assert digest(source) == before

    project = root / "linked.qpxproj"
    selected = args.reference or little
    run("project-link", project_cli, *readers, "project-create", selected, project, "--reader", PROVIDER)
    linked = root / "reopened.npy"
    reopened = run("reopen", cli, *readers, "--raw-project", project, 1, linked, "--time", 1, "--z", 2,
                   "--channel", 1, "--with-validity", "--x", 7, "--y", 5, "--width", 3, "--height", 3)
    implementation = reopened["reader_snapshot"]["implementation"]
    assert implementation["module_sha256"] == provider["module_sha256"] and implementation["dependencies"] == []
    block = np.load(linked)
    expected = tifffile.imread(selected)[1, 2, 1, 5:7, 7:9]
    np.testing.assert_array_equal(block["values"][:2, :2, 0], expected)
    np.testing.assert_array_equal(block["valid"], [[1, 1, 0], [1, 1, 0], [0, 0, 0]])
    assert np.all(block["values"][~block["valid"].astype(bool)] == 0)

    pam = root / "preview.pam"
    run("preview", cli, *readers, "--project-region", project, 1, 0, 0, 0, 9, 7, pam, "--receipt")
    _, rgba = pam.read_bytes().split(b"ENDHDR\n", 1)
    preview = np.frombuffer(rgba, dtype=np.uint8).reshape(7, 9, 4)
    gray = np.floor(tifffile.imread(selected)[0, 0, 0]* (255. / 65535.) + .5).astype(np.uint8)
    np.testing.assert_array_equal(preview[:, :, :3], np.repeat(gray[:, :, None], 3, axis=2))
    assert np.all(preview[:, :, 3] == 255)

    refused = root / "refused.npy"
    run("time-range", cli, *readers, "--reader", PROVIDER, "--raw", little, refused, "--time", 2,
        refusal="outside the image")
    run("saved-without-provider", cli, "--raw-project", project, 1, refused, refusal=PROVIDER)
    for name, old, new, error in (
        ("count", b"images=12", b"images=11", "declared image count"),
        ("invalid-unit", b"unit=um", b"unit=xx", "spatial unit"),
        ("invalid-description", b"ImageJ=", b"ImageK=", "description signature"),
    ):
        contents = little.read_bytes()
        assert old in contents
        bad = root / (name + ".tif")
        bad.write_bytes(contents.replace(old, new, 1))
        run(name, cli, *readers, "--reader", PROVIDER, "--raw", bad, refused, refusal=error)
    with tifffile.TiffFile(little) as file:
        strips = file.pages[0].tags["StripOffsets"]
        assert strips.dtype == 4 and len(strips.value) > 1
        damaged = bytearray(little.read_bytes())
        struct.pack_into("<I", damaged, strips.valueoffset + 4, strips.value[0])
    bad = root / "overlapping-strips.tif"
    bad.write_bytes(damaged)
    run("overlapping-strips", cli, *readers, "--reader", PROVIDER, "--raw", bad, refused,
        refusal="overlap")
    assert not refused.exists()
    if args.qupath_project:
        check_migration(run, project_cli, cli, readers, root, args.qupath_project, args.reference,
                        fixture, provider["module_sha256"])
    print(json.dumps({"passed": True, "checks": checks, "module_sha256": provider["module_sha256"],
                      "sources": {key: digest(path) for key, path in sources.items()}}))


if __name__ == "__main__":
    main()
