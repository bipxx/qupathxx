# SPDX-License-Identifier: AGPL-3.0-only
"""Check exact TCZYX crop order, calibration and saved-project reopen."""

import argparse
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
from xml.etree import ElementTree

from check_ome_zarr_writer import sha
import numpy as np
import tifffile
import zarr


WRITER = "org.qupathxx.ome-zarr-stack-writer"
READER = "org.qupathxx.ngff05"


def ngff04_copy(source, output):
    group = zarr.open_group(source, mode="r")
    result = zarr.open_group(output, mode="w", zarr_format=2)
    scene, = group.attrs["ome"]["multiscales"]
    result.attrs["multiscales"] = [{**scene, "version": "0.4"}]
    for entry in scene["datasets"]:
        name = entry["path"]
        result.create_array(name, data=group[name][:], compressors=None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wide-source", type=lambda path: Path(path).resolve(),
                        help="Reuse the 1,025-plane compact OME-BigTIFF verifier input")
    parser.add_argument("--timed-source", type=lambda path: Path(path).resolve(),
                        help="Reuse the irregular classic OME-TIFF verifier output")
    parser.add_argument("--plane-timed-source", type=lambda path: Path(path).resolve(),
                        help="Reuse the OME-TIFF fixture with distinct C/Z plane timestamps")
    parser.add_argument("--pyramid", action="store_true", help="Verify separately authored ranks of a source pyramid")
    for name in ("bin", "writer_manifest", "reader_manifest", "directory_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    cli, project_cli = (args.bin / name for name in ("qupathxx_region.exe", "qupathxx_format_import.exe"))
    read = ("--reader-plugins", args.reader_manifest)
    manifest = ("--format-plugins", args.writer_manifest)
    write = (cli, *manifest)
    checks = {}

    def run(label, *command, expected=None, timeout=60):
        proc = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=timeout)
        (root / (label + ".log")).write_text(proc.stdout + proc.stderr, encoding="utf8")
        assert proc.returncode == (2 if expected else 0), (label, proc.returncode, proc.stderr)
        if expected:
            assert expected in proc.stderr, (label, proc.stderr)
        checks[label] = proc.returncode
        return json.loads(proc.stdout) if proc.stdout else None

    catalog = run("catalogue", project_cli, *manifest, "catalog")
    provider, = catalog["providers"]
    assert not catalog["diagnostics"] and provider["provider_id"] == WRITER and provider["abi"] in (3, 6, 7)

    source = root / "source.ome.tif"
    names = ["Unused", "DNA μ", "Antibody β"]
    shape = (4, 4, 3, 108, 132)
    data = np.arange(np.prod(shape), dtype="<u2").reshape(shape)
    tifffile.imwrite(source, data, ome=True, photometric="minisblack", metadata={
        "axes": "TZCYX", "Channel": {"Name": names}, "PhysicalSizeX": .325, "PhysicalSizeY": .75,
        "PhysicalSizeZ": 1.25, "PhysicalSizeZUnit": "µm", "TimeIncrement": 2.5, "TimeIncrementUnit": "s",
    })
    project = root / "source.qpx"
    run("project", project_cli, "project-create", source, project, "--reader", "tiff")
    original = {path: sha(path) for path in (source, project)}
    out = root / "stack.ome.zarr"
    saved = ("--raw-project", project, 1)
    crop = ("--z", 1, "--z-count", 3, "--time", 1, "--time-count", 2,
            "--channel", 1, "--channels", 2, "--x", 3, "--y", 4, "--width", 101, "--height", 91)
    report = run("export", *write, *saved, out, *crop, "--writer", WRITER)
    group = zarr.open_group(out, mode="r")
    array = group["0"]
    expected = data[1:3, 1:4, 1:3, 4:95, 3:104].transpose(0, 2, 1, 3, 4)
    assert array.shape == expected.shape and array.chunks == (1, 1, 1, 81, 101)
    assert array.metadata.dimension_names == ("t", "c", "z", "y", "x")
    np.testing.assert_array_equal(array[:], expected)
    attrs = group.attrs.asdict()
    assert attrs["qpx_channel_names"] == names[1:]
    scale, = attrs["ome"]["multiscales"]
    assert [axis["unit"] for axis in scale["axes"] if "unit" in axis] == ["second", "micrometer", "micrometer", "micrometer"]
    assert scale["datasets"][0]["coordinateTransformations"] == [{"type": "scale", "scale": [2.5, 1, 1.25, .75, .325]}]
    provenance = json.loads(attrs["qpx_raw_region"])
    assert provenance["source_z"] == provenance["source_time"] == provenance["first_channel"] == 1
    assert provenance["source_z_count"] == report["z_count"] == 3
    assert provenance["source_time_count"] == report["time_count"] == 2
    assert provenance["source_z_origin_um"] == 1.25 and provenance["source_time_origin_seconds"] == 2.5
    assert provenance["project"]["project_sha256"] == original[project]
    assert report["valid_pixels"] == expected.shape[0] * expected.shape[2] * 91 * 101
    members = {path: sha(path) for path in out.rglob("*") if path.is_file()}
    assert len(members) == 26 and report["output_bytes"] == sum(p.stat().st_size for p in members)

    linked = root / "linked.qpx"
    run("link-stack", project_cli, *read, "project-create", out, linked, "--reader", READER)
    for time, z in ((0, 0), (1, 2)):
        native = root / f"native-{time}-{z}.npy"
        run(f"native-{time}-{z}", cli, *read, "--raw-project", linked, 1, native,
            "--time", time, "--z", z, "--channels", 2)
        np.testing.assert_array_equal(np.load(native), np.moveaxis(expected[time, :, z], 0, -1))

    refused = root / "refused.ome.zarr"
    run("range", *write, *saved, refused, "--z", 3, "--z-count", 2, "--writer", WRITER,
        expected="range exceeds the source axes")
    run("time-range", *write, *saved, refused, "--time", 3, "--time-count", 2, "--writer", WRITER,
        expected="range exceeds the source axes")
    run("legacy-writer", cli, "--format-plugins", args.directory_manifest, *saved, refused, "--z-count", 2,
        "--writer", "org.qupathxx.ome-zarr-directory-writer", expected="supports one Z/time plane")
    run("no-writer", cli, *saved, refused, "--z-count", 2, expected="counts require an image stack writer")
    run("existing", *write, *saved, out, *crop, "--writer", WRITER, expected="nothing was replaced")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert {path: sha(path) for path in members} == members and {path: sha(path) for path in original} == original
    if args.timed_source:
        row, = run("timing-capability", *write, "--formats")["image_writers"]
        assert provider["abi"] in (6, 7) and row["export_directory"] and row["export_stack"] and row["export_explicit_time"]
        times = [-1.125, 1. / 3., 2.345678901234]
        timed = root / "timed.ome.zarr"
        run("timed-export", *write, "--raw", args.timed_source, timed, "--time-count", 3,
            "--z-count", 3, "--channels", 2, "--writer", WRITER)
        timed_group = zarr.open_group(timed, mode="r")
        attrs = timed_group.attrs.asdict()
        assert attrs["qpx_time_coordinates"] == {"version": 1, "seconds": times}
        scale, = attrs["ome"]["multiscales"]
        assert scale["axes"][0] == {"name": "t", "type": "time"}
        assert scale["datasets"][0]["coordinateTransformations"][0]["scale"][0] == 1
        expected = tifffile.imread(args.timed_source).transpose(0, 2, 1, 3, 4)
        np.testing.assert_array_equal(timed_group["0"][:], expected)
        timed_link = root / "timed-reopen.qpx"
        run("timed-link", project_cli, *read, "project-create", timed, timed_link, "--reader", READER)
        for t, exact in enumerate(times):
            native = root / f"timed-native-{t}.npy"
            value = run(f"timed-native-{t}", cli, *read, "--raw-project", timed_link, 1, native,
                        "--time", t, "--channels", 2)
            assert value["acquisition_timepoint_seconds"] == exact
            np.testing.assert_array_equal(np.load(native), np.moveaxis(expected[t, :, 0], 0, -1))
        recrop = root / "timed-recrops.ome.zarr"
        run("timed-reexport", cli, *read, *manifest, "--raw-project", timed_link, 1, recrop,
            "--time", 1, "--time-count", 2, "--width", 2, "--height", 2, "--writer", WRITER)
        assert zarr.open_group(recrop, mode="r").attrs["qpx_time_coordinates"]["seconds"] == times[1:]
        malformed = root / "malformed-time.ome.zarr"
        shutil.copytree(timed, malformed)
        metadata = malformed / "zarr.json"
        spec = json.loads(metadata.read_bytes())
        spec["attributes"]["qpx_time_coordinates"]["seconds"].pop()
        metadata.write_text(json.dumps(spec), encoding="utf8")
        run("timed-short-table", project_cli, *read, "project-create", malformed, root / "refused-time.qpx",
            "--reader", READER, expected="explicit time coordinates differ from time axis")
        spec["attributes"]["qpx_time_coordinates"]["seconds"] = times
        spec["attributes"]["ome"]["multiscales"][0]["axes"][0]["unit"] = "second"
        metadata.write_text(json.dumps(spec), encoding="utf8")
        run("timed-conflicting-unit", project_cli, *read, "project-create", malformed, root / "refused-time.qpx",
            "--reader", READER, expected="explicit time coordinates require an uncalibrated time index")
        assert not (root / "refused-time.qpx").exists()
    if args.plane_timed_source:
        row, = run("plane-times-capability", *write, "--formats")["image_writers"]
        assert row["export_plane_times"]
        with tifffile.TiffFile(args.plane_timed_source) as doc:
            values = doc.asarray().transpose(0, 2, 1, 3, 4)
            xml = ElementTree.fromstring(doc.ome_metadata)
        coordinates = {(int(p.get("TheT")), int(p.get("TheZ")), int(p.get("TheC"))): float(p.get("DeltaT"))
                       for p in xml.findall(".//{*}Plane")}
        t_count, c_count, z_count = values.shape[:3]
        seconds = [coordinates[t, z, c] for t in range(t_count) for z in range(z_count) for c in range(c_count)]
        selection = ("--z-count", z_count, "--channels", c_count, "--writer", WRITER)
        store = root / "distinct-times.ome.zarr"
        run("plane-times-export", *write, "--raw", args.plane_timed_source, store,
            "--time-count", t_count, *selection)

        def check_plane_times(path):
            group = zarr.open_group(path, mode="r")
            assert group.attrs["qpx_time_coordinates"] == {"version": 2, "seconds": seconds}
            assert group.attrs["ome"]["multiscales"][0]["axes"][0] == {"name": "t", "type": "time"}
            np.testing.assert_array_equal(group["0"][:], values, strict=True)

        check_plane_times(store)
        linked = root / "distinct-times.qpx"
        run("plane-times-link", project_cli, *read, "project-create", store, linked, "--reader", READER)
        raw_crop = root / "plane-times-crop.npy"
        raw_options = ("--channels", c_count, "--width", 2, "--height", 2)
        raw_report = run("plane-times-raw-crop", cli, *read, "--raw-project", linked, 1, raw_crop, *raw_options)
        expected_channels = [coordinates[0, 0, c] for c in range(c_count)]
        assert raw_report["acquisition_channel_times_seconds"] == expected_channels
        assert "acquisition_timepoint_seconds" not in raw_report
        np.testing.assert_array_equal(np.load(raw_crop), np.moveaxis(values[0, :, 0, :2, :2], 0, -1), strict=True)
        bundle = root / "plane-times-crop.zip"
        run("plane-times-bundle", cli, *read, "--raw-project", linked, 1, bundle, *raw_options, "--bundle")
        receipt = run("plane-times-bundle-verify", cli, "--verify-raw-bundle", bundle)
        assert receipt["region"]["acquisition_channel_times_seconds"] == expected_channels
        extracted = root / "plane-times-extracted.npy"
        run("plane-times-bundle-extract", cli, "--extract-raw-bundle", bundle, extracted)
        assert extracted.read_bytes() == raw_crop.read_bytes()
        replay = root / "distinct-times-replayed.ome.zarr"
        run("plane-times-replay", cli, *read, *manifest, "--raw-project", linked, 1, replay,
            "--time-count", t_count, *selection)
        check_plane_times(replay)
        subset = root / "distinct-times-uniform-subset.ome.zarr"
        run("plane-times-uniform-subset", cli, *read, *manifest, "--raw-project", linked, 1, subset,
            "--time", 1, "--time-count", t_count-1, *selection)
        expected_uniform = [coordinates[t, 0, 0] for t in range(1, t_count)]
        assert zarr.open_group(subset, mode="r").attrs["qpx_time_coordinates"] == {
            "version": 1, "seconds": expected_uniform}
        malformed = root / "distinct-times-short.ome.zarr"
        shutil.copytree(store, malformed)
        metadata = malformed / "zarr.json"
        spec = json.loads(metadata.read_bytes())
        spec["attributes"]["qpx_time_coordinates"]["seconds"].pop()
        metadata.write_text(json.dumps(spec), encoding="utf8")
        bad = root / "refused-plane-times.qpx"
        run("plane-times-short", project_cli, *read, "project-create", malformed, bad,
            "--reader", READER, expected="explicit plane timestamps differ from T/Z/C axes")
        assert not bad.exists()
    if args.pyramid:
        row, = run("pyramid-capability", *write, "--formats")["image_writers"]
        assert provider["abi"] == 7 and row["export_pyramid"]
        pyramid_source = root / "source-pyramid.ome.tif"
        source_levels = [
            (np.arange(8*h*w, dtype="<u2").reshape(2, 2, 2, h, w) + i * 15000)
            for i, (h, w) in enumerate(((33, 41), (17, 21), (9, 11)))
        ]
        with tifffile.TiffWriter(pyramid_source, ome=True) as doc:
            doc.write(source_levels[0], subifds=2, photometric="minisblack", metadata={
                "axes": "TZCYX", "PhysicalSizeX": .25, "PhysicalSizeY": .5,
                "PhysicalSizeZ": 3., "TimeIncrement": 2.,
            })
            for level in source_levels[1:]:
                doc.write(level, subfiletype=1, photometric="minisblack")
        source_project = root / "source-pyramid.qpx"
        run("pyramid-project", project_cli, "project-create", pyramid_source, source_project, "--reader", "tiff")
        pyramid = root / "pyramid.ome.zarr"
        selection = ("--time-count", 2, "--z-count", 2, "--channels", 2, "--pyramid-levels", 3, "--writer", WRITER)
        crop = ("--x", 4, "--y", 8, "--width", 24, "--height", 16)
        report = run("pyramid-crop", *write, "--raw-project", source_project, 1, pyramid, *selection, *crop)
        assert report["pyramid_levels"] == 3 and report["valid_pixels"] == 4 * (24*16 + 12*8 + 6*4)
        group = zarr.open_group(pyramid, mode="r")
        datasets, = group.attrs["ome"]["multiscales"]
        coordinates = datasets["datasets"]
        assert [item["path"] for item in coordinates] == ["0", "1", "2"]
        for i, factor in enumerate((1, 2, 4)):
            expected = source_levels[i][:, :, :, 8//factor:24//factor, 4//factor:28//factor].transpose(0, 2, 1, 3, 4)
            np.testing.assert_array_equal(group[str(i)][:], expected)
            transforms = [{"type": "scale", "scale": [2, 1, 3, .5*factor, .25*factor]}]
            if i:
                transforms.append({"type": "translation", "translation": [0, 0, 0, .25*(factor-1), .125*(factor-1)]})
            assert coordinates[i]["coordinateTransformations"] == transforms
        linked = root / "pyramid-reopen.qpx"
        run("pyramid-link", project_cli, *read, "project-create", pyramid, linked, "--reader", READER)
        native = root / "native-pyramid.npy"
        run("pyramid-native-level", cli, *read, "--raw-project", linked, 1, native, "--level", 2,
            "--time", 1, "--z", 1, "--channels", 2)
        np.testing.assert_array_equal(np.load(native), np.moveaxis(source_levels[2][1, 1, :, 2:6, 1:7], 0, -1))
        replayed = root / "replayed-pyramid.ome.zarr"
        run("pyramid-reexport", cli, *read, *manifest, "--raw-project", linked, 1, replayed, *selection)
        replayed_group = zarr.open_group(replayed, mode="r")
        assert replayed_group.attrs["ome"]["multiscales"][0]["datasets"] == coordinates
        for i in range(3):
            np.testing.assert_array_equal(replayed_group[str(i)][:], group[str(i)][:])
        whole = root / "whole-pyramid.ome.zarr"
        run("pyramid-image-edge", *write, "--raw", pyramid_source, whole, *selection)
        whole_group = zarr.open_group(whole, mode="r")
        for i, level in enumerate(source_levels):
            np.testing.assert_array_equal(whole_group[str(i)][:], level.transpose(0, 2, 1, 3, 4))
        legacy = root / "source-ngff04.zarr"
        ngff04_copy(whole, legacy)
        legacy_project = root / "source-ngff04.qpx"
        run("pyramid-ngff04-link", project_cli, "project-create", legacy, legacy_project, "--reader", "ome-zarr")
        legacy_output = root / "ngff04-crop.ome.zarr"
        run("pyramid-ngff04-crop", *write, "--raw-project", legacy_project, 1, legacy_output, *selection, *crop)
        converted = zarr.open_group(legacy_output, mode="r")
        assert converted.attrs["ome"]["multiscales"][0]["datasets"] == coordinates
        for i in range(3):
            np.testing.assert_array_equal(converted[str(i)][:], group[str(i)][:])
        bad = root / "shifted-ngff04.zarr"
        shutil.copytree(legacy, bad)
        metadata = bad / ".zattrs"
        shifted = json.loads(metadata.read_bytes())
        shifted["multiscales"][0]["datasets"][1]["coordinateTransformations"][1]["translation"][-1] = 0
        metadata.write_text(json.dumps(shifted), encoding="utf8")
        run("pyramid-ngff04-shifted", *write, "--reader", "ome-zarr", "--raw", bad, refused, *selection, *crop,
            expected="pixel-center lattice")
        source_attrs = json.loads((legacy / ".zattrs").read_bytes())
        for dataset in source_attrs["multiscales"][0]["datasets"]:
            transforms = dataset["coordinateTransformations"]
            if len(transforms) == 1:
                transforms.append({"type": "translation", "translation": [0] * 5})
            offset = transforms[1]["translation"]
            offset[-2] += 12.5
            offset[-1] -= 3.25
        metadata.write_text(json.dumps(source_attrs), encoding="utf8")
        translated_project = root / "translated-ngff04.qpx"
        run("pyramid-ngff04-origin-link", project_cli, "project-create", bad, translated_project, "--reader", "ome-zarr")
        translated = root / "translated-crop.ome.zarr"
        translated_report = run("pyramid-ngff04-origin", *write, "--raw-project", translated_project, 1,
                                translated, *selection, *crop)
        translated_group = zarr.open_group(translated, mode="r")
        assert translated_group.attrs["ome"]["multiscales"][0]["datasets"] == coordinates
        for i in range(3):
            np.testing.assert_array_equal(translated_group[str(i)][:], group[str(i)][:])
        source_grid = json.loads(translated_group.attrs["qpx_raw_region"])["source_grid"]
        assert source_grid == translated_report["source_grid"]
        assert source_grid["axes"] == ["t", "c", "z", "y", "x"]
        assert source_grid["scale"] == [2, 1, 3, .5, .25] and source_grid["translation"] == [0, 0, 0, 12.5, -3.25]
        assert (source_grid["level_x"], source_grid["level_y"]) == (4, 8)
        time_shifted = root / "time-shifted-ngff04.zarr"
        shutil.copytree(bad, time_shifted)
        scene = source_attrs["multiscales"][0]
        scene["axes"][0]["unit"] = "millisecond"
        scene["axes"][2]["unit"] = "nanometer"
        for dataset in scene["datasets"]:
            transforms = dataset["coordinateTransformations"]
            transforms[0]["scale"][0] = 2000
            transforms[0]["scale"][2] = 3000
            transforms[1]["translation"][0] = 1250
            transforms[1]["translation"][2] = -2500
        (time_shifted / ".zattrs").write_text(json.dumps(source_attrs), encoding="utf8")
        nonspatial = root / "translated-time-crop.ome.zarr"
        run("pyramid-ngff04-time-origin", *write, "--reader", "ome-zarr", "--raw", time_shifted,
            nonspatial, *selection, *crop)
        nonspatial_group = zarr.open_group(nonspatial, mode="r")
        times = [1.25, 3.25]
        assert nonspatial_group.attrs["qpx_time_coordinates"]["seconds"] == times
        provenance = json.loads(nonspatial_group.attrs["qpx_raw_region"])
        assert provenance["source_z_origin_um"] == -2.5 and provenance["source_time_origin_seconds"] == 1.25
        assert provenance["source_grid"]["translation"] == [1250, 0, -2500, 12.5, -3.25]
        for i in range(3):
            np.testing.assert_array_equal(nonspatial_group[str(i)][:], group[str(i)][:])
        time_reopen = root / "translated-time.qpx"
        run("pyramid-ngff04-time-link", project_cli, *read, "project-create", nonspatial, time_reopen, "--reader", READER)
        for index, time in enumerate(times):
            observed = run(f"pyramid-ngff04-time-{index}", cli, *read, "--raw-project", time_reopen, 1,
                           root / f"time-{index}.npy", "--time", index, "--width", 1, "--height", 1)
            assert observed["acquisition_timepoint_seconds"] == time

        override = root / "translated-time-override.qpx"
        run("pyramid-ngff04-time-override-link", project_cli, "project-create", time_shifted, override,
            "--reader", "ome-zarr")
        payload = b"QAC\x01\x01" + struct.pack("<dQ2d", 4., 2, 7., 9.)
        with closing(sqlite3.connect(override)) as db:
            image, = db.execute("SELECT id FROM images").fetchone()
            db.execute("INSERT INTO image_axis_calibration VALUES (?,?)",
                       (image, payload + sha256(payload).hexdigest().encode("ascii")))
            db.commit()
        overridden = root / "overridden-time-crop.ome.zarr"
        run("pyramid-ngff04-time-override", *write, "--raw-project", override, 1, overridden, *selection, *crop)
        overridden_group = zarr.open_group(overridden, mode="r")
        assert overridden_group.attrs["qpx_time_coordinates"]["seconds"] == [7., 9.]
        overridden_provenance = json.loads(overridden_group.attrs["qpx_raw_region"])
        assert overridden_provenance["source_z_origin_um"] == 0 and overridden_provenance["source_time_origin_seconds"] == 7
        assert overridden_provenance["source_grid"] == provenance["source_grid"]

        collapsed = root / "collapsed-time-ngff04.zarr"
        shutil.copytree(time_shifted, collapsed)
        for dataset in scene["datasets"]:
            dataset["coordinateTransformations"][1]["translation"][0] = 1e20
        (collapsed / ".zattrs").write_text(json.dumps(source_attrs), encoding="utf8")
        run("pyramid-ngff04-collapsed-time", *write, "--reader", "ome-zarr", "--raw", collapsed,
            refused, *selection, *crop, expected="translated timestamps cannot be represented")
        run("pyramid-unaligned", *write, "--raw", pyramid_source, refused, *selection, *crop[2:], "--x", 1,
            expected="Pyramid crop must align")
        run("pyramid-budget", *write, "--raw-project", source_project, 1, refused, *selection, *crop,
            "--writer-max-bytes", report["output_bytes"]-1, expected="exceed the output byte limit")
        run("pyramid-legacy", cli, "--format-plugins", args.directory_manifest, "--raw", pyramid_source, refused,
            "--pyramid-levels", 2, "--writer", "org.qupathxx.ome-zarr-directory-writer",
            expected="does not support pyramid export")
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    wide_result = {}
    if args.wide_source:
        assert provider["version"] in ("1.1.0", "1.2.0", "1.3.0")
        count, height, width = 1025, 2048, 1024
        budget = ("--writer-max-bytes", 5 * 2**30)
        wide = root / "wide.ome.zarr"
        run("default-budget", *write, "--raw", args.wide_source, wide, "--z-count", 129, "--writer", WRITER,
            expected="exceed the output byte limit")
        assert not wide.exists() and not list(root.glob("*.qpx-tmp-*"))

        edge = root / "wide-edge.ome.zarr"
        run("wide-edge", *write, "--raw", args.wide_source, edge, "--z-count", 2,
            "--width", width, "--height", 513, "--writer", WRITER, *budget)
        row = np.arange(width, dtype="<u2")
        edge_array = zarr.open_group(edge, mode="r")["0"]
        assert edge_array.chunks == (1, 1, 1, 512, width)
        np.testing.assert_array_equal(edge_array[0, 0, 1], np.broadcast_to(row + 1, (513, width)))
        last_chunk = np.fromfile(edge / "0/c/0/0/1/1/0", dtype="<u2").reshape(512, width)
        np.testing.assert_array_equal(last_chunk[0], row + 1)
        assert not last_chunk[1:].any()

        wide_export = run("wide-export", *write, "--raw", args.wide_source, wide, "--z-count", count,
                          "--writer", WRITER, *budget, timeout=480)
        files = [path for path in wide.rglob("*") if path.is_file()]
        size = sum(path.stat().st_size for path in files)
        assert size == wide_export["output_bytes"] > 2**32
        assert len(files) == count * 4 + 2
        wide_array = zarr.open_group(wide, mode="r")["0"]
        assert wide_array.shape == (1, 1, count, height, width) and wide_array.chunks == (1, 1, 1, 512, width)
        digest = sha256()
        for index in range(count):
            plane = wide_array[0, 0, index]
            np.testing.assert_array_equal(plane, np.broadcast_to(row + index, (height, width)))
            digest.update(plane.tobytes())
        linked_wide = root / "linked-wide.qpx"
        run("wide-link", project_cli, *read, "project-create", wide, linked_wide, "--reader", READER, timeout=240)
        native = root / "native-last.npy"
        run("wide-native-last", cli, *read, "--raw-project", linked_wide, 1, native, "--z", count - 1,
            "--x", 7, "--y", 511, "--width", 8, "--height", 3, timeout=240)
        np.testing.assert_array_equal(np.load(native), np.broadcast_to(row[7:15] + count - 1, (3, 8))[..., None])
        wide_result = {"bytes": size, "files": len(files), "planes": count, "decoded_sha256": digest.hexdigest(),
                       "metadata_sha256": [sha(wide / "zarr.json"), sha(wide / "0/zarr.json")]}
        assert wide.resolve().parent == root.resolve() and not wide.is_symlink()
        shutil.rmtree(wide)
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "wide": wide_result, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "zarr_version": zarr.__version__}))


if __name__ == "__main__":
    main()
