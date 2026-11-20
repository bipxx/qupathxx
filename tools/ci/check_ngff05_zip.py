# SPDX-License-Identifier: AGPL-3.0-only
"""Read native OME-Zarr crop archives directly and verify saved source binding."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import zipfile

import numpy as np
import zarr


PROVIDER = "org.qupathxx.ngff05-zip"


def sha(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def producer_archive(path, values, channels):
    axes = [{"name": "c", "type": "channel"}]
    axes += [{"name": name, "type": "space", "unit": "micrometer"} for name in ("y", "x")]
    ome = {"version": "0.5", "multiscales": [{"name": "Independent crop", "axes": axes, "datasets": [
        {"path": "0", "coordinateTransformations": [{"type": "scale", "scale": [1, .75, .325]}]}
    ]}]}
    if channels:
        window = {"start": 0, "end": 65535, "min": 0, "max": 65535}
        ome["omero"] = {"channels": [{"label": label, "color": color, "window": window}
                                     for label, color in zip(channels, ("FF0000", "00FF00"))]}
    with zarr.storage.ZipStore(path, mode="w") as store:
        group = zarr.create_group(store=store, zarr_format=3, attributes={"ome": ome})
        group.create_array("0", data=values, chunks=(1, 5, 7), dimension_names=("c", "y", "x"),
                           compressors=None)
    with zipfile.ZipFile(path) as archive:
        entries = archive.infolist()
        assert len(entries) == 20 and all(entry.extract_version == 20 for entry in entries)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "manifest", "writer_fixtures", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    parser.add_argument("--independent-producer", action="store_true")
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    region = args.bin / "qupathxx_region.exe"
    host = args.bin / "qupathxx_format_import.exe"
    prefix = ("--reader-plugins", args.manifest)
    reader = (region, *prefix, "--reader", PROVIDER)
    checks = {}
    entry, = json.loads(args.manifest.read_bytes())["plugins"]

    def run(label, *command, expected=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if expected else 0), (label, result.returncode, result.stderr)
        if expected:
            assert expected in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalogue = run("catalogue", region, *prefix, "--readers")
    assert PROVIDER in json.dumps(catalogue) and "crop archive" in json.dumps(catalogue)
    fixture = args.writer_fixtures / "crop.ome.zarr.zip"
    source = root / fixture.name
    shutil.copyfile(fixture, source)
    original = sha(source)
    with zarr.storage.ZipStore(source, mode="r") as store:
        group = zarr.open_group(store, mode="r")
        expected = np.moveaxis(group["0"][:], 0, -1)
        names = group.attrs["qpx_channel_names"]
    direct = root / "direct.npy"
    report = run("direct", *reader, "--raw", source, direct, "--channels", 2)
    loaded = np.load(direct)
    assert loaded.dtype == expected.dtype and loaded.tobytes() == expected.tobytes()
    snapshot = report["reader_snapshot"]
    assert snapshot["observed"]["scope"] == "single_file"
    assert Path(snapshot["observed"]["primary"]["path"]) == source
    assert snapshot["raw"]["channel_names"] == names
    assert (snapshot["raw"]["pixel_width_um"], snapshot["raw"]["pixel_height_um"]) == (.325, .75)
    assert snapshot["implementation"]["capabilities"] == 3

    output = root / "small.npy"
    run("window", *reader, "--raw", source, output, "--x", 7, "--y", 77, "--width", 19, "--height", 13,
        "--channel", 1)
    np.testing.assert_array_equal(np.load(output).reshape(13, 19), expected[77:90, 7:26, 1])
    run("display", *reader, source, 0, 0, 0, 101, 91, root / "display.pam")
    assert (root / "display.pam").read_bytes().startswith(b"P7\n")

    project = root / "study.qpx"
    run("project-create", host, *prefix, "project-create", source, project, "--reader", PROVIDER)
    saved_project = sha(project)
    reopened = root / "reopened.npy"
    run("project-reopen", region, *prefix, "--raw-project", project, 1, reopened, "--channels", 2)
    assert np.load(reopened).tobytes() == expected.tobytes() and sha(source) == original

    for label in ("int8", "int16", "uint32", "int32", "uint64", "int64", "float32", "float64", "wide-uint8"):
        archive = args.writer_fixtures / f"{label}.zip"
        with zarr.storage.ZipStore(archive, mode="r") as store:
            values = zarr.open_group(store, mode="r")["0"][0]
        result = root / f"{label}.npy"
        run(label, *reader, "--raw", archive, result)
        loaded = np.load(result)
        assert loaded.dtype == values.dtype and loaded.tobytes() == values.tobytes()

    refused = root / "refused.npy"
    run("protect-archive", *reader, "--raw", source, source, "--channels", 2,
        expected="nothing was replaced")
    contents = source.read_bytes()
    with zipfile.ZipFile(source) as store:
        target = store.getinfo("0/c/0/1/0")
        offset = target.header_offset + 30 + len(target.filename)
    bad = root / "bad-crc.zip"
    altered = bytearray(contents)
    altered[offset] ^= 1
    bad.write_bytes(altered)
    run("bad-crc", *reader, "--raw", bad, refused, "--channels", 2, expected="CRC32 does not match")
    for label, name, message in (("missing-chunk", b"0/c/0/1/9", "missing or mis-sized crop chunk"),
                                 ("duplicate-chunk", b"0/c/0/0/0", "duplicate archive member")):
        archive = root / f"{label}.zip"
        assert contents.count(b"0/c/0/1/0") == 2
        archive.write_bytes(contents.replace(b"0/c/0/1/0", name))
        run(label, *reader, "--raw", archive, refused, "--channels", 2, expected=message)
    invalid_local = root / "bad-local.zip"
    altered = bytearray(contents)
    struct.pack_into("<H", altered, target.header_offset + 8, 8)
    invalid_local.write_bytes(altered)
    run("bad-local", *reader, "--raw", invalid_local, refused, "--channels", 2,
        expected=("unsupported ZIP member header" if entry["version"] == "1.0.0" else
                  "central directory differs from ZIP member"))

    # Replace the archive with a different valid image and check the saved link.
    shutil.copyfile(args.writer_fixtures / "uint64.zip", source)
    run("changed-project-source", region, *prefix, "--raw-project", project, 1, refused,
        expected="changed")
    assert not refused.exists() and sha(project) == saved_project
    if args.independent_producer:
        independent = np.arange(1, 481, dtype="<u2").reshape(2, 12, 20)
        independent[1] += 30000
        labels = ["Nucleus μ", "Marker B"]
        for label, channel_names in (("producer-standard-labels", labels), ("producer-default-labels", [])):
            path = root / f"{label}.ome.zarr.zip"
            producer_archive(path, independent, channel_names)
            native = root / f"{label}.npy"
            report = run(label, *reader, "--raw", path, native, "--channels", 2)
            raw = report["reader_snapshot"]["raw"]
            assert raw["channel_names"] == (channel_names or ["Channel 0", "Channel 1"])
            assert (raw["pixel_width_um"], raw["pixel_height_um"]) == (.325, .75)
            actual = np.load(native)
            assert actual.dtype == independent.dtype
            np.testing.assert_array_equal(actual, np.moveaxis(independent, 0, -1))
        external_project = root / "independent.qpx"
        run("producer-project", host, *prefix, "project-create", path, external_project, "--reader", PROVIDER)
        reopened = root / "producer-reopened.npy"
        run("producer-project-reopen", region, *prefix, "--raw-project", external_project, 1, reopened,
            "--channels", 2)
        np.testing.assert_array_equal(np.load(reopened), np.moveaxis(independent, 0, -1))

    assert not any(path.is_dir() for path in root.iterdir())
    assert sha(args.manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(region),
                      "catalog_host_sha256": sha(host), "module_sha256": entry["module"]["sha256"],
                      "producer_crop_sha256": original, "zarr_version": zarr.__version__}))


if __name__ == "__main__":
    main()
