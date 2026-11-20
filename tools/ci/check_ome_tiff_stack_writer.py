# SPDX-License-Identifier: AGPL-3.0-only
"""Check a calibrated file stack against OME-XML, tifffile and native reopen."""

import argparse
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess

from check_ome_tiff_writer import OME, sha
from lxml import etree
import numpy as np
import tifffile


WRITER = "org.qupathxx.ome-tiff-stack-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bigtiff", action="store_true")
    parser.add_argument("--large", action="store_true", help="Verify a real output past the 32-bit offset boundary")
    parser.add_argument("--legacy-manifest", type=lambda path: Path(path).resolve(),
                        help="Exercise explicit timing and compare the retained ABI4 module")
    parser.add_argument("--pyramid-source", type=lambda path: Path(path).resolve(),
                        help="Reuse the independently authored three-level OME-TIFF fixture")
    for name in ("bin_dir", "manifest", "schema", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    if args.large and not args.bigtiff:
        parser.error("--large requires --bigtiff")
    writer = "org.qupathxx.ome-bigtiff-stack-writer" if args.bigtiff else WRITER
    root = args.output / "保存"
    root.mkdir(parents=True)
    region, host = (args.bin_dir / name for name in ("qupathxx_region.exe", "qupathxx_format_import.exe"))
    manifest = ("--format-plugins", args.manifest)
    schema = etree.XMLSchema(etree.parse(str(args.schema)))
    checks = {}

    def run(label, *command, expected=None, timeout=60):
        proc = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=timeout)
        (root / (label + ".log")).write_text(proc.stdout + proc.stderr, encoding="utf8")
        assert proc.returncode == (2 if expected else 0), (label, proc.returncode, proc.stderr)
        if expected:
            assert expected in proc.stderr, (label, proc.stderr)
        checks[label] = proc.returncode
        return json.loads(proc.stdout) if proc.stdout else None

    catalogue = run("catalogue", host, *manifest, "catalog")
    provider, = catalogue["providers"]
    assert not catalogue["diagnostics"] and provider["provider_id"] == writer and provider["abi"] in (4, 5, 8)
    if args.legacy_manifest:
        row, = run("timing-capability", region, *manifest, "--formats")["image_writers"]
        assert provider["abi"] in (5, 8) and row["export_file"] and row["export_stack"] and row["export_explicit_time"]
        plane_times = row.get("export_plane_times", False)
    source = root / "source.ome.tif"
    names = ["Unused", "DNA & μ", "Antibody β"]
    shape = (4, 4, 3, 108, 132)
    data = np.arange(np.prod(shape), dtype="<u2").reshape(shape)
    tifffile.imwrite(source, data, ome=True, photometric="minisblack", metadata={
        "axes": "TZCYX", "Channel": {"Name": names}, "PhysicalSizeX": .325, "PhysicalSizeY": .75,
        "PhysicalSizeZ": 1.25, "PhysicalSizeZUnit": "µm", "TimeIncrement": 2.5, "TimeIncrementUnit": "s",
    })
    project = root / "source.qpx"
    run("project", host, "project-create", source, project, "--reader", "tiff")
    original = {path: sha(path) for path in (source, project)}
    output = root / "stack.ome.tif"
    crop = ("--z", 1, "--z-count", 3, "--time", 1, "--time-count", 2, "--channel", 1, "--channels", 2,
            "--x", 3, "--y", 4, "--width", 101, "--height", 91)
    saved = (region, *manifest, "--raw-project", project, 1)
    report = run("export", *saved, output, *crop, "--writer", writer)
    assert report["output_bytes"] == output.stat().st_size and report["writer_implementation_sha256"] == provider["implementation_sha256"]
    assert (report["z_count"], report["time_count"], report["valid_pixels"]) == (3, 2, 6 * 91 * 101)
    expected = data[1:3, 1:4, 1:3, 4:95, 3:104]
    with tifffile.TiffFile(output) as doc:
        assert doc.is_ome and doc.is_bigtiff == args.bigtiff and doc.series[0].axes == "TZCYX" and len(doc.pages) == 12
        np.testing.assert_array_equal(doc.asarray(), expected)
        for i, page in enumerate(doc.pages):
            if isinstance(page, tifffile.TiffFrame):
                page = page.aspage()
            assert page.compression == 1 and ("ImageDescription" in page.tags) == (i == 0)
            if args.bigtiff:
                assert page.offset % 8 == 0 and page.dataoffsets[0] % 8 == 0
                assert page.tags[273].dtype == 16 and page.tags[279].dtype == 16
            np.testing.assert_array_equal(page.asarray(), expected.reshape(-1, 91, 101)[i])
        ome = etree.fromstring(doc.ome_metadata.encode("utf8"))
    schema.assertValid(ome)
    pixels = ome.find(f"{OME}Image/{OME}Pixels")
    assert pixels.get("DimensionOrder") == "XYCZT"
    assert [pixels.get(k) for k in ("SizeC", "SizeZ", "SizeT")] == ["2", "3", "2"]
    assert pixels.find(f"{OME}TiffData").attrib == {"IFD": "0", "PlaneCount": "12"}
    assert [float(pixels.get(k)) for k in ("PhysicalSizeX", "PhysicalSizeY", "PhysicalSizeZ", "TimeIncrement")] == [.325, .75, 1.25, 2.5]
    assert pixels.get("TimeIncrementUnit") == "s"
    assert [c.get("Name") for c in pixels.findall(f"{OME}Channel")] == names[1:]
    provenance = json.loads(ome.find(f"{OME}StructuredAnnotations/{OME}CommentAnnotation/{OME}Value").text)
    assert provenance["source_z"] == provenance["source_time"] == provenance["first_channel"] == 1
    assert (provenance["source_z_count"], provenance["source_time_count"]) == (3, 2)
    assert (provenance["source_z_origin_um"], provenance["source_time_origin_seconds"]) == (1.25, 2.5)
    assert provenance["project"]["project_sha256"] == original[project]

    linked = root / "linked.qpx"
    run("link", host, "project-create", output, linked, "--reader", "tiff")
    for time, z in ((0, 0), (1, 2)):
        native = root / f"plane-{time}-{z}.npy"
        run(f"native-{time}-{z}", region, "--raw-project", linked, 1, native, "--time", time, "--z", z, "--channels", 2)
        np.testing.assert_array_equal(np.load(native), np.moveaxis(expected[time, z], 0, -1))

    float_source, float_output = root / "float.ome.tif", root / "float-stack.ome.tif"
    bits = np.array([0x8000000000000000, 0x7ff8000000000071, 0x7ff0000000000000, 1,
                     0, 2, 0x7ff8000000000001, 0xfff0000000000000], dtype="<u8").reshape(2, 2, 1, 2)
    tifffile.imwrite(float_source, bits.view("<f8"), ome=True, photometric="minisblack", metadata={"axes": "TZYX"})
    run("float-stack", region, *manifest, "--raw", float_source, float_output, "--z-count", 2, "--time-count", 2, "--writer", writer)
    with tifffile.TiffFile(float_output) as doc:
        np.testing.assert_array_equal(doc.asarray().view("<u8"), bits)
        schema.assertValid(etree.fromstring(doc.ome_metadata.encode("utf8")))

    deep_source, deep_output = root / "deep.ome.tif", root / "deep-stack.ome.tif"
    deep = np.arange(512 * 2 * 3, dtype="<u2").reshape(512, 2, 3)
    tifffile.imwrite(deep_source, deep, ome=True, photometric="minisblack", metadata={"axes": "ZYX"})
    run("paged-ifds", region, *manifest, "--raw", deep_source, deep_output, "--z-count", 512, "--writer", writer)
    with tifffile.TiffFile(deep_output) as doc:
        assert len(doc.pages) == 512 and doc.pages[0].dataoffsets[0] > 65536
        assert "PhysicalSizeZ" not in doc.ome_metadata and "TimeIncrement" not in doc.ome_metadata
        np.testing.assert_array_equal(doc.asarray(), deep)

    refused = root / "refused.ome.tif"
    run("range", *saved, refused, "--z", 3, "--z-count", 2, "--writer", writer, expected="range exceeds the source axes")
    run("invalid-crop", *saved, refused, "--x", -1, "--width", 2, "--height", 2,
        "--writer", writer, expected="requires a complete valid crop")
    digest = sha(output)
    run("existing", *saved, output, *crop, "--writer", writer, expected="nothing was replaced")
    run("protect-source", *saved, source, *crop, "--writer", writer, expected="output must not replace")
    if args.bigtiff:
        run("too-small-budget", *saved, refused, *crop, "--writer", writer, "--writer-max-bytes", output.stat().st_size - 1,
            expected="exceeds its output byte limit")
        run("no-writer-budget", *saved, refused, "--writer-max-bytes", 1024,
            expected="requires an explicit image writer")
        run("oversized-budget", *saved, refused, "--writer", writer, "--writer-max-bytes", 8 * 2**30 + 1,
            expected="within 8 GiB")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(output) == digest and {path: sha(path) for path in original} == original
    if args.legacy_manifest:
        def with_timestamps(name, values):
            target = root / name
            shutil.copyfile(project, target)
            payload = b"QAC\x01\x01" + struct.pack(f"<dQ{len(values)}d", 1.25, len(values), *values)
            with closing(sqlite3.connect(target)) as db:
                image, = db.execute("SELECT id FROM images").fetchone()
                db.execute("INSERT INTO image_axis_calibration VALUES (?,?)",
                           (image, payload + sha256(payload).hexdigest().encode("ascii")))
                db.commit()
            return target

        times = [0., -1.125, 1. / 3., 2.345678901234]
        tagged = with_timestamps("tagged.qpx", times)
        timed = root / "timed.ome.tif"
        selected = (*crop[:7], 3, *crop[8:])
        run("timed-saved", region, *manifest, "--raw-project", tagged, 1, timed, *selected, "--writer", writer)
        with tifffile.TiffFile(timed) as doc:
            np.testing.assert_array_equal(doc.asarray(), data[1:4, 1:4, 1:3, 4:95, 3:104])
            timed_xml = etree.fromstring(doc.ome_metadata.encode("utf8"))
        schema.assertValid(timed_xml)
        pixels = timed_xml.find(f"{OME}Image/{OME}Pixels")
        assert pixels.get("TimeIncrement") is None
        assert [(int(p.get("TheT")), int(p.get("TheZ")), int(p.get("TheC")), float(p.get("DeltaT")),
                 p.get("DeltaTUnit")) for p in pixels.findall(f"{OME}Plane")] == [
            (t, z, c, times[t + 1], "s") for t in range(3) for z in range(3) for c in range(2)]
        timed_link = root / "timed-reopen.qpx"
        run("timed-link", host, "project-create", timed, timed_link, "--reader", "tiff")
        for t, exact in enumerate(times[1:]):
            value = run(f"timed-native-{t}", region, "--raw-project", timed_link, 1, root / f"timed-{t}.npy",
                        "--time", t, "--width", 2, "--height", 2)
            assert value["acquisition_timepoint_seconds"] == exact
        pixels.find(f"{OME}Plane").set("DeltaT", "17")
        conflict = root / "conflicting-times.ome.tif"
        planes = data[1:4, 1:4, 1:3, 4:95, 3:104].reshape(-1, 91, 101)
        tifffile.imwrite(conflict, planes, photometric="minisblack", metadata=None,
                         description=etree.tostring(timed_xml).decode("ascii"))
        incompatible = run("timed-conflict", region, "--raw", conflict, root / "conflicting-times.npy")
        assert "acquisition_timepoint_seconds" not in incompatible
        assert incompatible["acquisition_channel_times_seconds"] == [17.]
        channel_crop = root / "conflicting-channel-times.npy"
        channels = run("timed-raw-channels", region, "--raw", conflict, channel_crop, "--channels", 2,
                       "--width", 2, "--height", 2)
        assert channels["acquisition_channel_times_seconds"] == [17., times[1]]
        np.testing.assert_array_equal(np.load(channel_crop), np.moveaxis(planes.reshape(3, 3, 2, 91, 101)[0, 0, :, :2, :2], 0, -1))
        stack_selection = ("--time-count", 3, "--z-count", 3, "--channels", 2, "--writer", writer)
        if plane_times:
            distinct = root / "distinct-plane-times.ome.tif"
            run("timed-distinct-stack", region, *manifest, "--raw", conflict, distinct, *stack_selection)
            expected_times = [(int(p.get("TheT")), int(p.get("TheZ")), int(p.get("TheC")), float(p.get("DeltaT")))
                              for p in pixels.findall(f"{OME}Plane")]

            def check_distinct(path):
                with tifffile.TiffFile(path) as doc:
                    info = etree.fromstring(doc.ome_metadata.encode("utf8"))
                    schema.assertValid(info)
                    assert [(int(p.get("TheT")), int(p.get("TheZ")), int(p.get("TheC")), float(p.get("DeltaT")))
                            for p in info.findall(f".//{OME}Plane")] == expected_times
                    np.testing.assert_array_equal(doc.asarray(), planes.reshape(3, 3, 2, 91, 101))

            check_distinct(distinct)
            distinct_project = root / "distinct-plane-times.qpx"
            run("timed-distinct-link", host, "project-create", distinct, distinct_project, "--reader", "tiff")
            distinct_copy = root / "distinct-plane-times-copy.ome.tif"
            run("timed-distinct-replay", region, *manifest, "--raw-project", distinct_project, 1,
                distinct_copy, *stack_selection)
            check_distinct(distinct_copy)
        else:
            run("timed-conflicting-stack", region, *manifest, "--raw", conflict, refused,
                *stack_selection, expected="planes have different timestamps")
        selected_output = root / "selected-plane-times.ome.tif"
        selected_plane = ("--time-count", 3, "--width", 2, "--height", 2, "--writer", writer)
        run("timed-selected-plane", region, *manifest, "--raw", conflict, selected_output, *selected_plane)
        with tifffile.TiffFile(selected_output) as doc:
            xml = etree.fromstring(doc.ome_metadata.encode("utf8"))
            schema.assertValid(xml)
            assert [float(p.get("DeltaT")) for p in xml.findall(f".//{OME}Plane")] == [17., *times[2:]]
            np.testing.assert_array_equal(doc.asarray(), planes.reshape(3, 3, 2, 91, 101)[:, 0, 0, :2, :2])
        selected_readback = run("timed-selected-readback", region, "--raw", selected_output,
                                root / "selected-first-time.npy", "--width", 1, "--height", 1)
        assert selected_readback["acquisition_timepoint_seconds"] == 17.
        missing = root / "incomplete-plane-times.ome.tif"
        del pixels.find(f"{OME}Plane").attrib["DeltaT"]
        tifffile.imwrite(missing, planes, photometric="minisblack", metadata=None,
                         description=etree.tostring(timed_xml).decode("ascii"))
        partial_output = root / "incomplete-times.npy"
        partial_options = ("--channels", 2, "--width", 2, "--height", 2)
        partial = run("timed-partial-raw", region, "--raw", missing, partial_output, *partial_options)
        assert partial["acquisition_channel_times_seconds"] == [None, times[1]]
        np.testing.assert_array_equal(np.load(partial_output), np.load(channel_crop), strict=True)
        no_time = run("timed-missing-channel", region, "--raw", missing, root / "missing-channel.npy",
                      "--width", 2, "--height", 2)
        assert "acquisition_channel_times_seconds" not in no_time
        partial_bundle = root / "incomplete-times.zip"
        run("timed-partial-bundle", region, "--raw", missing, partial_bundle, *partial_options, "--bundle")
        receipt = run("timed-partial-verify", region, "--verify-raw-bundle", partial_bundle)
        assert receipt["region"]["acquisition_channel_times_seconds"] == [None, times[1]]
        extracted = root / "incomplete-times-extracted.npy"
        run("timed-partial-extract", region, "--extract-raw-bundle", partial_bundle, extracted)
        assert extracted.read_bytes() == partial_output.read_bytes()
        run("timed-partial-selection", region, *manifest, "--raw", missing, refused, *selected_plane,
            expected="Selected OME-TIFF timestamps are incomplete")
        recrop = root / "timed-recrops.ome.tif"
        run("timed-acquisition", region, *manifest, "--raw", timed, recrop, "--time", 1, "--time-count", 2,
            "--width", 2, "--height", 2, "--writer", writer)
        with tifffile.TiffFile(recrop) as doc:
            explicit = etree.fromstring(doc.ome_metadata.encode("utf8")).find(f"{OME}Image/{OME}Pixels")
            assert [float(plane.get("DeltaT")) for plane in explicit.findall(f"{OME}Plane")] == times[2:]
        short = with_timestamps("short-axis.qpx", times[:2])
        run("timed-incomplete", region, *manifest, "--raw-project", short, 1, refused, *selected, "--writer", writer,
            expected="requires complete saved timestamps")
        oversized = with_timestamps("oversized-time.qpx", [0., -1.125, 1e100, times[3]])
        run("timed-nonrepresentable", region, *manifest, "--raw-project", oversized, 1, refused, *selected,
            "--writer", writer, expected="DeltaT exceeds the finite OME-XML time range")
        legacy, = json.loads(args.legacy_manifest.read_bytes())["plugins"]
        run("timed-legacy", region, "--format-plugins", args.legacy_manifest, "--raw-project", tagged, 1, refused,
            *selected, "--writer", legacy["provider_id"], expected="requires regular saved timestamps")
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    if args.pyramid_source:
        assert provider["abi"] == 8
        row, = run("pyramid-capability", region, *manifest, "--formats")["image_writers"]
        assert row["export_file"] and row["export_pyramid"]
        with tifffile.TiffFile(args.pyramid_source) as doc:
            levels = [level.asarray() for level in doc.series[0].levels]
        assert [level.shape for level in levels] == [(2, 2, 2, h, w) for h, w in ((33, 41), (17, 21), (9, 11))]
        pyramid_project = root / "source-pyramid.qpx"
        run("pyramid-project", host, "project-create", args.pyramid_source, pyramid_project, "--reader", "tiff")
        select = ("--time-count", 2, "--z-count", 2, "--channels", 2, "--writer", writer)
        crop = ("--x", 4, "--y", 8, "--width", 24, "--height", 16)
        pyramid = root / "pyramid.ome.tif"
        source_route = (region, *manifest, "--raw-project", pyramid_project, 1)
        report = run("pyramid-crop", *source_route, pyramid, *select, *crop, "--pyramid-levels", 3)
        assert report["pyramid_levels"] == 3 and report["output_bytes"] == pyramid.stat().st_size
        expected = [level[:, :, :, 8//factor:24//factor, 4//factor:28//factor]
                    for level, factor in zip(levels, (1, 2, 4))]
        with tifffile.TiffFile(pyramid) as doc:
            assert doc.is_bigtiff == args.bigtiff and len(doc.pages) == 8 and len(doc.series[0].levels) == 3
            pixels = etree.fromstring(doc.ome_metadata.encode("utf8"))
            schema.assertValid(pixels)
            pixels = pixels.find(f"{OME}Image/{OME}Pixels")
            assert pixels.find(f"{OME}TiffData").attrib == {"IFD": "0", "PlaneCount": "8"}
            assert [float(pixels.get(name)) for name in ("PhysicalSizeX", "PhysicalSizeY", "PhysicalSizeZ", "TimeIncrement")] == [.25, .5, 3., 2.]
            primary = {page.offset for page in doc.pages}
            offsets = set()
            for index, page in enumerate(doc.pages):
                if isinstance(page, tifffile.TiffFrame):
                    page = page.aspage()
                assert page.tags[330].dtype == (18 if args.bigtiff else 13)
                assert len(page.subifds) == 2 and len(page.pages) == 2
                for child, level in zip(page.pages, expected[1:]):
                    assert child.offset not in primary and child.offset not in offsets
                    assert child.subfiletype == 1 and child.subifds is None
                    if args.bigtiff:
                        assert child.offset % 8 == 0 and child.dataoffsets[0] % 8 == 0
                    offsets.add(child.offset)
                    np.testing.assert_array_equal(child.asarray(), level.reshape(-1, *level.shape[-2:])[index])
            for level, data in zip(doc.series[0].levels, expected):
                np.testing.assert_array_equal(level.asarray(), data)
        reopen = root / "pyramid-reopen.qpx"
        run("pyramid-link", host, "project-create", pyramid, reopen, "--reader", "tiff")
        plane = root / "pyramid-native.npy"
        run("pyramid-native", region, "--raw-project", reopen, 1, plane, "--level", 2,
            "--time", 1, "--z", 1, "--channels", 2)
        np.testing.assert_array_equal(np.load(plane), np.moveaxis(expected[2][1, 1], 0, -1))
        edge = root / "pyramid-edge.ome.tif"
        run("pyramid-edge", *source_route, edge, *select, "--pyramid-levels", 2)
        with tifffile.TiffFile(edge) as doc:
            assert len(doc.pages[0].subifds) == 1
            np.testing.assert_array_equal(doc.series[0].levels[1].asarray(), levels[1])
        run("pyramid-budget", *source_route, refused, *select, *crop, "--pyramid-levels", 3,
            "--writer-max-bytes", report["output_bytes"] - 1, expected="exceeds its output byte limit")
        assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    entry, = json.loads(args.manifest.read_bytes())["plugins"]
    assert sha(args.manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    large = {}
    if args.large:
        source = root / "wide-source.ome.tif"
        output = root / "wide.ome.tif"
        count, height, width = 1025, 2048, 1024
        row = np.arange(width, dtype="<u2")
        planes = (np.tile(row + i, (height, 1)) for i in range(count))
        wide_pyramid = args.pyramid_source is not None
        with tifffile.TiffWriter(source, ome=True) as doc:
            doc.write(planes, shape=(count, height, width), dtype="<u2", subifds=1 if wide_pyramid else None,
                      compression="deflate", photometric="minisblack", metadata={"axes": "ZYX"})
            if wide_pyramid:
                reduced_row = row[:width//2] + 4096
                reduced = (np.tile(reduced_row + i, (height//2, 1)) for i in range(count))
                doc.write(reduced, shape=(count, height//2, width//2), dtype="<u2", subfiletype=1,
                          compression="deflate", photometric="minisblack")
        command = (region, *manifest, "--raw", source, output, "--z-count", count, "--writer", writer,
                   "--pyramid-levels", 2 if wide_pyramid else 1)
        run("wide-default-refused", *command, expected="exceeds the output limit")
        assert not output.exists()
        report = run("wide-write", *command, "--writer-max-bytes", (6 if wide_pyramid else 5) * 2**30, timeout=240)
        assert report["output_bytes"] == output.stat().st_size > 2**32
        with tifffile.TiffFile(output) as doc:
            assert doc.is_bigtiff and doc.series[0].shape == (count, height, width)
            for i, page in enumerate(doc.pages):
                np.testing.assert_array_equal(page.asarray(), np.broadcast_to(row + i, (height, width)))
            final_offset = doc.pages[-1].dataoffsets[0]
            assert final_offset > 2**32
            if wide_pyramid:
                child = doc.pages[0].pages[0]
                reduced_offset = child.dataoffsets[0]
                assert reduced_offset > 2**32 and child.subfiletype == 1
                np.testing.assert_array_equal(child.asarray(), np.broadcast_to(reduced_row, (height//2, width//2)))
        reopened = root / "wide-reopened.qpx"
        run("wide-link", host, "project-create", output, reopened, "--reader", "tiff", timeout=240)
        last_plane = root / "wide-last.npy"
        run("wide-native-last", region, "--raw-project", reopened, 1, last_plane, "--z", count - 1,
            "--width", 8, "--height", 3, "--level", 1 if wide_pyramid else 0, timeout=240)
        expected_row = reduced_row if wide_pyramid else row
        np.testing.assert_array_equal(np.load(last_plane), np.broadcast_to(expected_row[:8] + count - 1, (3, 8))[..., None])
        large = {"bytes": output.stat().st_size, "planes": count, "last_strip_offset": final_offset,
                 "sha256": sha(output)}
        if wide_pyramid:
            large["first_subifd_strip_offset"] = reduced_offset
        # Keep the compact input and exact evidence. The multi-GiB validation output is reproducible.
        output.unlink()
    print(json.dumps({"passed": True, "checks": checks, "large": large, "region_sha256": sha(region),
                      "catalog_host_sha256": sha(host), "module_sha256": entry["module"]["sha256"],
                      "schema_sha256": sha(args.schema), "tifffile_version": tifffile.__version__}))


if __name__ == "__main__":
    main()
