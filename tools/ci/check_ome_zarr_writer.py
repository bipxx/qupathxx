# SPDX-License-Identifier: AGPL-3.0-only
"""Verify native OME-Zarr ZipStore exports with independent and native readers."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import zipfile

import numpy as np
import tifffile
import zarr


WRITER = "org.qupathxx.ome-zarr-writer"
READER = "org.qupathxx.ngff05"


def sha(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "writer_manifest", "reader_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    cli = args.bin / "qupathxx_region.exe"
    project_cli = args.bin / "qupathxx_format_import.exe"
    writer = (cli, "--format-plugins", args.writer_manifest)
    reader = (cli, "--reader-plugins", args.reader_manifest)
    checks = {}

    def run(label, *command, expected=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if expected else 0), (label, result.returncode, result.stderr)
        if expected:
            assert expected in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalogue = run("catalogue", project_cli, "--format-plugins", args.writer_manifest, "catalog")
    provider, = catalogue["providers"]
    assert provider["provider_id"] == WRITER and provider["domain"] == "image-write" and not catalogue["diagnostics"]
    source = root / "source.ome.tif"
    names = ["unselected", 'DNA "control"', "μ signal"]
    data = np.arange(2*2*3*110*130, dtype="<u2").reshape(2, 2, 3, 110, 130)
    tifffile.imwrite(source, data, ome=True, photometric="minisblack",
                     metadata={"axes": "TZCYX", "Channel": {"Name": names},
                               "PhysicalSizeX": .325, "PhysicalSizeY": .75})
    project = root / "source.qpx"
    run("project", project_cli, "project-create", source, project, "--reader", "tiff")
    originals = {p: sha(p) for p in (project, source)}
    archive = root / "crop.ome.zarr.zip"
    crop = ("--z", 1, "--time", 1, "--channel", 1, "--channels", 2,
            "--x", 3, "--y", 4, "--width", 101, "--height", 91)
    saved = ("--raw-project", project, 1)
    export = run("export", *writer, *saved, archive, *crop, "--writer", WRITER)
    assert export["output_bytes"] == archive.stat().st_size
    assert export["writer_implementation_sha256"] == provider["implementation_sha256"]
    expected = data[1, 1, 1:3, 4:95, 3:104]
    with zarr.storage.ZipStore(archive, mode="r") as store:
        group = zarr.open_group(store, mode="r")
        array = group["0"]
        assert array.shape == (2, 91, 101) and array.chunks == (1, 81, 101)
        assert array.metadata.dimension_names == ("c", "y", "x")
        np.testing.assert_array_equal(array[:], expected)
        attrs = group.attrs.asdict()
    assert attrs["qpx_channel_names"] == names[1:]
    assert attrs["ome"]["version"] == "0.5"
    multiscale, = attrs["ome"]["multiscales"]
    assert [axis["name"] for axis in multiscale["axes"]] == ["c", "y", "x"]
    assert multiscale["datasets"] == [{"path": "0", "coordinateTransformations": [
        {"type": "scale", "scale": [1, .75, .325]}]}]
    provenance = json.loads(attrs["qpx_raw_region"])
    assert provenance["crop"] == {"x": 3, "y": 4, "width": 101, "height": 91}
    assert provenance["source_z"] == provenance["source_time"] == provenance["first_channel"] == 1
    assert provenance["project"]["project_sha256"] == originals[project]
    assert provenance["writer_sha256"] == export["writer_implementation_sha256"]

    extracted = root / "crop.ome.zarr"
    with zipfile.ZipFile(archive) as store:
        assert store.testzip() is None
        keys = ["zarr.json", "0/zarr.json", "0/c/0/0/0", "0/c/0/1/0", "0/c/1/0/0", "0/c/1/1/0"]
        assert store.namelist() == keys and all(row.compress_type == zipfile.ZIP_STORED for row in store.infolist())
        np.testing.assert_array_equal(np.frombuffer(store.read(keys[-1]), dtype="<u2")[10*101:], 0)
        store.extractall(extracted)
    native = root / "native.npy"
    run("native-readback", *reader, "--reader", READER, "--raw", extracted, native, "--channels", 2)
    np.testing.assert_array_equal(np.load(native), np.moveaxis(expected, 0, -1))

    uint64 = np.array([[0, 2**53+1, 2**64-1]], dtype="<u8")
    float_bits = np.array([[0x8000000000000000, 0x7ff8000000000071, 0x7ff0000000000000, 1]], dtype="<u8")
    for label, values in (
        ("int8", np.array([[-128, -1, 127]], dtype="i1")),
        ("int16", np.array([[-32768, -1, 32767]], dtype="<i2")),
        ("uint32", np.array([[0, 1, 2**32-1]], dtype="<u4")),
        ("int32", np.array([[-2**31, -1, 2**31-1]], dtype="<i4")),
        ("uint64", uint64),
        ("int64", np.array([[-2**63, -2**53-1, 2**63-1]], dtype="<i8")),
        ("float32", np.array([[0x80000000, 0x7fc00102, 0x7f800000, 1]], dtype="<u4").view("<f4")),
        ("float64", float_bits.view("<f8")),
        ("wide-uint8", np.arange(2*8201, dtype="u1").reshape(2, 8201)),
    ):
        image, zipped = root / f"{label}.tif", root / f"{label}.zip"
        tifffile.imwrite(image, values, photometric="minisblack")
        run(label, *writer, "--raw", image, zipped, "--writer", WRITER)
        with zarr.storage.ZipStore(zipped, mode="r") as store:
            group = zarr.open_group(store, mode="r")
            actual = group["0"][0]
            assert actual.dtype == values.dtype and actual.tobytes() == values.tobytes()
            axes = group.attrs["ome"]["multiscales"][0]["axes"]
            assert all("unit" not in axis for axis in axes)

    refused = root / "refused.zip"
    run("invalid-crop", *writer, *saved, refused, "--x", -1, "--width", 4, "--height", 4,
        "--writer", WRITER, expected="requires a complete valid crop")
    run("bundle-refusal", *writer, *saved, refused, "--writer", WRITER, "--bundle",
        expected="no bundle or validity wrapper")
    run("missing-provider", cli, *saved, refused, *crop, "--writer", WRITER, expected="provider is not admitted")
    archive_digest = sha(archive)
    run("existing", *writer, *saved, archive, *crop, "--writer", WRITER, expected="nothing was replaced")
    run("protect-source", *writer, *saved, source, *crop, "--writer", WRITER, expected="output must not replace")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(archive) == archive_digest and {p: sha(p) for p in originals} == originals
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "zarr_version": zarr.__version__}))


if __name__ == "__main__":
    main()
