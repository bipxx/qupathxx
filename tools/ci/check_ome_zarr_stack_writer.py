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
    parser.add_argument("--stored-level-stack", action="store_true", help="Verify a multi-plane crop at one stored NGFF level")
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
        observed = run(f"native-{time}-{z}", cli, *read, "--raw-project", linked, 1, native,
                       "--time", time, "--z", z, "--channels", 2)
        assert observed["acquisition_timepoint_seconds"] == time * 2.5
        np.testing.assert_array_equal(np.load(native), np.moveaxis(expected[time, :, z], 0, -1))

    for kind, route, samples in (
        ("tiff", ("--raw", source), data[1, 2, :2, :4, :4]),
        ("ngff05", (*read, "--reader", READER, "--raw", out), expected[1, :, 2, :4, :4]),
    ):
        prefix = f"regular-time-{kind}"
        options = ("--time", 1, "--z", 2, "--channels", 2, "--width", 4, "--height", 4)
        plain, bundle, extracted = (root / f"{prefix}{suffix}" for suffix in (".npy", ".zip", "-extracted.npy"))
        raw = run(prefix, cli, *route, plain, *options)
        zipped = run(f"{prefix}-bundle", cli, *route, bundle, *options, "--bundle")
        verified = run(f"{prefix}-verify", cli, "--verify-raw-bundle", bundle)
        replay = run(f"{prefix}-extract", cli, "--extract-raw-bundle", bundle, extracted)
        assert all(value["acquisition_timepoint_seconds"] == 2.5
                   for value in (raw, zipped, verified["region"], replay["region"]))
        np.testing.assert_array_equal(np.load(plain), np.moveaxis(samples, 0, -1), strict=True)
        assert plain.read_bytes() == extracted.read_bytes()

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
        odd_crop = ("--x", 1, "--y", 3, "--width", 23, "--height", 15)
        generated = root / "crop-nearest.ome.zarr"
        direct_generated = root / "crop-nearest-direct.ome.zarr"
        grid = ("--pyramid-grid", "crop-nearest")
        report_generated = run("pyramid-crop-nearest", *write, "--raw-project", source_project, 1,
                               generated, *selection, *odd_crop, *grid)
        run("pyramid-crop-nearest-direct", *write, "--raw", pyramid_source,
            direct_generated, *selection, *odd_crop, *grid)
        assert report_generated["pyramid_grid"] == "crop-nearest" and report_generated["pyramid_levels"] == 3
        assert report_generated["valid_pixels"] == 4 * (23*15 + 12*8 + 6*4)
        crop_base = source_levels[0][:, :, :, 3:18, 1:24].transpose(0, 2, 1, 3, 4)
        generated_group = zarr.open_group(generated, mode="r")
        direct_group = zarr.open_group(direct_generated, mode="r")
        attrs = json.loads(generated_group.attrs["qpx_raw_region"])
        assert attrs["pyramid_grid"] == "crop-nearest" and "source_pyramid_levels" not in attrs
        assert attrs["crop"] == {"x": 1, "y": 3, "width": 23, "height": 15}
        generated_values = []
        for i, factor in enumerate((1, 2, 4)):
            ys = np.minimum(np.arange((15 + factor - 1)//factor)*factor + factor//2, 14)
            xs = np.minimum(np.arange((23 + factor - 1)//factor)*factor + factor//2, 22)
            expected = crop_base[..., ys[:, None], xs]
            generated_values.append(expected)
            np.testing.assert_array_equal(generated_group[str(i)][:], expected)
            np.testing.assert_array_equal(direct_group[str(i)][:], expected)
        assert generated_group.attrs["ome"]["multiscales"][0]["datasets"] == coordinates
        generated_project = root / "crop-nearest-reopen.qpx"
        run("pyramid-crop-nearest-link", project_cli, *read, "project-create", generated,
            generated_project, "--reader", READER)
        generated_native = root / "crop-nearest-native.npy"
        run("pyramid-crop-nearest-reopen", cli, *read, "--raw-project", generated_project, 1,
            generated_native, "--level", 2, "--time", 1, "--z", 1, "--channels", 2)
        np.testing.assert_array_equal(np.load(generated_native), np.moveaxis(generated_values[2][1, :, 1], 0, -1))
        flat = root / "crop-nearest-flat.ome.zarr"
        run("pyramid-crop-nearest-flat", *write, "--raw", source, flat, "--writer", WRITER,
            "--pyramid-levels", 2, "--width", 5, "--height", 3, *grid)
        flat_group = zarr.open_group(flat, mode="r")
        np.testing.assert_array_equal(flat_group["1"][:], flat_group["0"][:][..., [1, 2], :][..., [1, 3, 4]])
        tripled = root / "crop-factor-three.ome.zarr"
        tripled_report = run("pyramid-crop-factor-three", *write, "--raw", source, tripled, "--writer", WRITER,
                             "--pyramid-levels", 3, "--pyramid-factor", 3,
                             "--width", 27, "--height", 18, *grid)
        tripled_group = zarr.open_group(tripled, mode="r")
        assert tripled_report["pyramid_factor"] == json.loads(tripled_group.attrs["qpx_raw_region"])["pyramid_factor"] == 3
        base = data[0, 0, 0, :18, :27]
        datasets = tripled_group.attrs["ome"]["multiscales"][0]["datasets"]
        for i, scale, expected in ((0, 1, base), (1, 3, base[1::3, 1::3]), (2, 9, base[4::9, 4::9])):
            np.testing.assert_array_equal(tripled_group[str(i)][0, 0, 0], expected)
            assert datasets[i]["coordinateTransformations"][0]["scale"][-2:] == [scale * .75, scale * .325]
        tripled_project = root / "crop-factor-three.qpx"
        run("pyramid-crop-factor-three-link", project_cli, *read, "project-create", tripled,
            tripled_project, "--reader", READER)
        tripled_native = root / "crop-factor-three.npy"
        run("pyramid-crop-factor-three-reopen", cli, *read, "--raw-project", tripled_project, 1,
            tripled_native, "--level", 2)
        np.testing.assert_array_equal(np.load(tripled_native), base[4::9, 4::9, None])
        run("pyramid-crop-nearest-exhausted", *write, "--raw", source, refused, "--writer", WRITER,
            "--pyramid-levels", 4, "--width", 2, "--height", 2, *grid,
            expected="exceed distinct crop grids")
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
    if args.stored_level_stack:
        check_stored_ngff_stack(run, root, cli, project_cli, read, manifest)
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "wide": wide_result, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "zarr_version": zarr.__version__}))


def authored_ngff_stack(path, modern):
    group = zarr.open_group(path, mode="w-", zarr_format=3 if modern else 2)
    axes = [{"name": "t", "type": "time"}, {"name": "c", "type": "channel"},
            {"name": "z", "type": "space", "unit": "micrometer"},
            {"name": "y", "type": "space", "unit": "micrometer"},
            {"name": "x", "type": "space", "unit": "micrometer"}]
    nonspatial_scale, base_origin = [1, 1, 3], [0, 0, 0, 0, 0]
    if not modern:
        axes[0]["unit"], axes[2]["unit"] = "millisecond", "nanometer"
        nonspatial_scale, base_origin = [2000, 1, 3000], [1250, 0, -2500, 64, 128]
    datasets = []
    for level, (height, width, scale) in enumerate(((20, 30, 1), (8, 12, 2.5), (4, 6, 5), (4, 5, 6.25))):
        shape = (3, 3, 3, height, width)
        pixels = np.arange(np.prod(shape), dtype=np.uint16).reshape(shape) + level * 20_000
        options = {"dimension_names": ("t", "c", "z", "y", "x")} if modern else {"fill_value": None}
        name = str(level)
        group.create_array(name, data=pixels, chunks=(1, 1, 1, 4, 4), compressors=None, **options)
        origin = base_origin.copy()
        origin[3] += (scale - 1) * .25
        origin[4] += (scale - 1) * .125
        transforms = [{"type": "scale", "scale": [*nonspatial_scale, .5 * scale, .25 * scale]},
                      {"type": "translation", "translation": origin}]
        datasets.append({"path": name, "coordinateTransformations": transforms})
    scene = {"axes": axes, "datasets": datasets}
    if modern:
        group.attrs["ome"] = {"version": "0.5", "multiscales": [scene]}
        times = np.fromfunction(lambda t, z, c: 9 * t + 1.5 * z + c * .125, (3, 3, 3))
        group.attrs["qpx_time_coordinates"] = {"version": 2, "seconds": times.ravel().tolist()}
        timing = {"version": 2, "seconds": times[1:3, 1:3, 1:3].ravel().tolist()}
    else:
        group.attrs["multiscales"] = [{"version": "0.4", **scene}]
        timing = {"version": 1, "seconds": [3.25, 5.25]}
    return group["1"][1:3, 1:3, 1:3, 2:6, 2:7], timing


def check_stored_ngff_stack(run, root, cli, host, read, manifest):
    planes = ("--level", 1, "--z", 1, "--z-count", 2, "--time", 1, "--time-count", 2,
              "--channel", 1, "--channels", 2, "--writer", WRITER)
    selection = (*planes, "--width", 5, "--height", 4)
    for version, reader in (("04", "ome-zarr"), ("05", READER)):
        prefix = f"stored-ngff{version}"
        source = root / f"{prefix}.ome.zarr"
        expected, timing = authored_ngff_stack(source, version == "05")
        reader_args = read if version == "05" else ()
        project = root / f"{prefix}.qpxproj"
        run(f"{prefix}-link", host, *reader_args, "project-create", source, project, "--reader", reader)
        with closing(sqlite3.connect(project)) as db, db:
            db.execute("UPDATE images SET cal_x=0.5, cal_y=1.0 WHERE id=1")
        indices = ("--level-coordinates", "--x", 2, "--y", 2) if version == "04" else ("--x", 6, "--y", 7)
        for kind, route, coords, xy in (
            ("direct", ("--reader", reader, "--raw", source), ("--x", 6, "--y", 7), (.625, 1.25)),
            ("saved", ("--raw-project", project, 1), indices, (1.25, 2.5)),
        ):
            output = root / f"{prefix}-{kind}.ome.zarr"
            report = run(f"{prefix}-{kind}", cli, *reader_args, *manifest, *route, output, *selection, *coords)
            assert report["source_level"] == {"index": 1, "downsample": 2.5, "x": 2, "y": 2}
            assert (report["pixel_width_um"], report["pixel_height_um"], report["valid_pixels"]) == (*xy, 80)
            group = zarr.open_group(output, mode="r")
            assert group.attrs["qpx_time_coordinates"] == timing
            np.testing.assert_array_equal(group["0"][:], expected, strict=True)
            layer, = group.attrs["ome"]["multiscales"][0]["datasets"]
            assert layer["coordinateTransformations"][0]["scale"] == [1, 1, 3, xy[1], xy[0]]
            provenance = json.loads(group.attrs["qpx_raw_region"])
            assert provenance["source_level"] == report["source_level"]
            if version == "04":
                assert provenance["source_grid"] == report["source_grid"]
                assert provenance["source_grid"]["translation"] == [1250, 0, -2500, 64.375, 128.1875]
                assert provenance["source_z_origin_um"] == .5 and provenance["source_time_origin_seconds"] == 3.25
            else:
                assert provenance["source_plane_time_count"] == 8 and len(provenance["reader_snapshot_sha256"]) == 64
        reopened = root / f"{prefix}-reopened.qpxproj"
        run(f"{prefix}-reopen", host, *read, "project-create", output, reopened, "--reader", READER)
        for t, z in np.ndindex((2, 2)):
            samples = root / f"{prefix}-{t}-{z}.npy"
            result = run(f"{prefix}-plane-{t}-{z}", cli, *read, "--raw-project", reopened, 1, samples,
                         "--time", t, "--z", z, "--channels", 2)
            np.testing.assert_array_equal(np.load(samples), np.moveaxis(expected[t, :, z], 0, -1), strict=True)
            if version == "04":
                assert result["acquisition_timepoint_seconds"] == timing["seconds"][t]
            else:
                start = (t * 2 + z) * 2
                assert result["acquisition_channel_times_seconds"] == timing["seconds"][start:start + 2]
        refused = root / f"{prefix}-refused.ome.zarr"
        run(f"{prefix}-multiple-levels-refusal", cli, *reader_args, *manifest, "--reader", reader, "--raw", source,
            refused, *selection, "--pyramid-levels", 2, expected="must align")
        copied = root / f"{prefix}-stored-pyramid.ome.zarr"
        report = run(f"{prefix}-stored-pyramid", cli, *reader_args, *manifest, "--raw-project", project, 1,
                     copied, *planes, "--width", 4, "--height", 4, *indices,
                     "--pyramid-levels", 2)
        assert report["source_level"] == {"index": 1, "downsample": 2.5, "x": 2, "y": 2}
        group = zarr.open_group(copied, mode="r")
        stored = zarr.open_group(source, mode="r")
        coarse = stored["2"][1:3, 1:3, 1:3, 1:3, 1:3]
        np.testing.assert_array_equal(group["0"][:], expected[..., :4], strict=True)
        np.testing.assert_array_equal(group["1"][:], coarse, strict=True)
        assert group.attrs["qpx_time_coordinates"] == timing
        layers = group.attrs["ome"]["multiscales"][0]["datasets"]
        assert layers[1]["coordinateTransformations"] == [
            {"type": "scale", "scale": [1, 1, 3, 5, 2.5]},
            {"type": "translation", "translation": [0, 0, 0, 1.25, .625]}]
        copy_link = root / f"{prefix}-stored-pyramid.qpxproj"
        run(f"{prefix}-stored-pyramid-link", host, *read, "project-create", copied, copy_link, "--reader", READER)
        copy_plane = root / f"{prefix}-stored-pyramid.npy"
        reopened_copy = run(f"{prefix}-stored-pyramid-native", cli, *read, "--raw-project", copy_link, 1,
                            copy_plane, "--level", 1, "--time", 1, "--z", 1, "--channels", 2)
        np.testing.assert_array_equal(np.load(copy_plane), np.moveaxis(coarse[1, :, 1], 0, -1), strict=True)
        if version == "04":
            assert reopened_copy["acquisition_timepoint_seconds"] == timing["seconds"][1]
        else:
            assert reopened_copy["acquisition_channel_times_seconds"] == timing["seconds"][-2:]
        fractional = root / f"{prefix}-stored-pyramid-fractional.ome.zarr"
        run(f"{prefix}-stored-pyramid-fractional", cli, *reader_args, *manifest, "--reader", reader, "--raw",
            source, fractional, *planes, "--width", 12, "--height", 8,
            "--pyramid-levels", 3)
        group = zarr.open_group(fractional, mode="r")
        for level in range(3):
            np.testing.assert_array_equal(group[str(level)][:], stored[str(level+1)][1:3, 1:3, 1:3],
                                          strict=True)
        assert json.loads(group.attrs["qpx_raw_region"])["source_pyramid_scales"] == [1, 2, 2.5]
        unrepresentable = root / f"{prefix}-nonbinary-relative.ome.zarr"
        shutil.copytree(source, unrepresentable)
        metadata = unrepresentable / ("zarr.json" if version == "05" else ".zattrs")
        spec = json.loads(metadata.read_bytes())
        multiscales = spec["attributes"]["ome"]["multiscales"] if version == "05" else spec["multiscales"]
        scale, shift = multiscales[0]["datasets"][3]["coordinateTransformations"]
        scale["scale"][-2:] = [3, 1.5]
        shift["translation"][-2:] = [1.25, .625] if version == "05" else [65.25, 128.625]
        metadata.write_text(json.dumps(spec), encoding="utf8")
        run(f"{prefix}-nonbinary-relative-refusal", cli, *reader_args, *manifest, "--reader", reader, "--raw",
            unrepresentable, refused, *planes, "--width", 12, "--height", 8, "--pyramid-levels", 3,
            expected="increasing representable source scales")
        generated = root / f"{prefix}-crop-nearest.ome.zarr"
        pyramid = ("--pyramid-grid", "crop-nearest", "--pyramid-levels", 3)
        report = run(f"{prefix}-crop-nearest", cli, *reader_args, *manifest, "--raw-project", project, 1,
                     generated, *selection, *indices, *pyramid)
        assert report["source_level"] == {"index": 1, "downsample": 2.5, "x": 2, "y": 2}
        assert report["pyramid_grid"] == "crop-nearest" and report["pyramid_levels"] == 3
        group = zarr.open_group(generated, mode="r")
        assert group.attrs["qpx_time_coordinates"] == timing
        provenance = json.loads(group.attrs["qpx_raw_region"])
        assert provenance["source_level"] == report["source_level"]
        assert provenance["pyramid_grid"] == "crop-nearest" and "source_pyramid_levels" not in provenance
        layers = group.attrs["ome"]["multiscales"][0]["datasets"]
        for level, factor in enumerate((1, 2, 4)):
            y = np.minimum(np.arange((4 + factor - 1)//factor)*factor + factor//2, 3)
            x = np.minimum(np.arange((5 + factor - 1)//factor)*factor + factor//2, 4)
            values = expected[..., y[:, None], x]
            np.testing.assert_array_equal(group[str(level)][:], values, strict=True)
            transforms = layers[level]["coordinateTransformations"]
            assert transforms[0]["scale"] == [1, 1, 3, 2.5*factor, 1.25*factor]
            if level:
                assert transforms[1]["translation"] == [0, 0, 0, 2.5*(factor-1)/2, 1.25*(factor-1)/2]
        link = root / f"{prefix}-crop-nearest.qpxproj"
        run(f"{prefix}-crop-nearest-link", host, *read, "project-create", generated, link, "--reader", READER)
        plane = root / f"{prefix}-crop-nearest.npy"
        result = run(f"{prefix}-crop-nearest-native", cli, *read, "--raw-project", link, 1, plane,
                     "--level", 2, "--time", 1, "--z", 1, "--channels", 2)
        np.testing.assert_array_equal(np.load(plane), np.moveaxis(values[1, :, 1], 0, -1), strict=True)
        if version == "04":
            assert result["acquisition_timepoint_seconds"] == timing["seconds"][1]
        else:
            assert result["acquisition_channel_times_seconds"] == timing["seconds"][-2:]
        if version == "04":
            plain = root / "stored-ngff04-translated-time.npy"
            bundle = root / "stored-ngff04-translated-time.zip"
            extracted = root / "stored-ngff04-translated-time-extracted.npy"
            crop = ("--level", 1, "--z", 1, "--time", 1, "--channel", 1,
                    "--channels", 2, "--width", 5, "--height", 4)
            raw = run("stored-ngff04-translated-time", cli, "--reader", reader, "--raw", source,
                      plain, *crop, "--x", 6, "--y", 7)
            zipped = run("stored-ngff04-translated-time-bundle", cli, "--raw-project", project, 1,
                         bundle, *crop, *indices, "--bundle")
            verified = run("stored-ngff04-translated-time-verify", cli, "--verify-raw-bundle", bundle)
            receipt = run("stored-ngff04-translated-time-extract", cli, "--extract-raw-bundle", bundle,
                          extracted)
            assert all(report["acquisition_timepoint_seconds"] == 3.25
                       for report in (raw, zipped, verified["region"], receipt["region"]))
            assert plain.read_bytes() == extracted.read_bytes()
            np.testing.assert_array_equal(np.load(extracted), np.moveaxis(expected[0, :, 0], 0, -1),
                                          strict=True)
            overflow = root / "overflow-time.ome.zarr"
            shutil.copytree(source, overflow)
            metadata = overflow / ".zattrs"
            spec = json.loads(metadata.read_bytes())
            scene, = spec["multiscales"]
            scene["axes"][0]["unit"] = "second"
            for layer in scene["datasets"]:
                scale, shift = layer["coordinateTransformations"]
                scale["scale"][0] = shift["translation"][0] = 1e308
            metadata.write_text(json.dumps(spec), encoding="utf8")
            overflow_output = root / "refused-overflow-time.npy"
            run("stored-ngff04-translated-time-overflow", cli, "--reader", reader, "--raw", overflow,
                overflow_output, *crop, *indices, expected="acquisition timestamp exceeds binary64 range")
            assert not overflow_output.exists()
            broken = root / "missing-later-plane.ome.zarr"
            shutil.copytree(source, broken)
            (broken / "1/1.1.2.0.0").unlink()
            run("stored-ngff04-later-plane-refusal", cli, *manifest, "--reader", reader, "--raw", broken, refused,
                *selection, *indices, expected="missing chunk has undefined null fill")
            run("stored-ngff04-crop-nearest-later-plane-refusal", cli, *manifest, "--reader", reader, "--raw",
                broken, refused, *selection, *indices, *pyramid, expected="missing chunk has undefined null fill")
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


if __name__ == "__main__":
    main()
