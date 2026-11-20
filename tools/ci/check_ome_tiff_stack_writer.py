# SPDX-License-Identifier: AGPL-3.0-only
"""Check a calibrated file stack against OME-XML, tifffile and native reopen."""

import argparse
import json
from pathlib import Path
import subprocess

from check_ome_tiff_writer import OME, sha
from lxml import etree
import numpy as np
import tifffile


WRITER = "org.qupathxx.ome-tiff-stack-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "manifest", "schema", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    region, host = (args.bin_dir / name for name in ("qupathxx_region.exe", "qupathxx_format_import.exe"))
    manifest = ("--format-plugins", args.manifest)
    schema = etree.XMLSchema(etree.parse(str(args.schema)))
    checks = {}

    def run(label, *command, expected=None):
        proc = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / (label + ".log")).write_text(proc.stdout + proc.stderr, encoding="utf8")
        assert proc.returncode == (2 if expected else 0), (label, proc.returncode, proc.stderr)
        if expected:
            assert expected in proc.stderr, (label, proc.stderr)
        checks[label] = proc.returncode
        return json.loads(proc.stdout) if proc.stdout else None

    catalogue = run("catalogue", host, *manifest, "catalog")
    provider, = catalogue["providers"]
    assert not catalogue["diagnostics"] and provider["provider_id"] == WRITER and provider["abi"] == 4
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
    report = run("export", *saved, output, *crop, "--writer", WRITER)
    assert report["output_bytes"] == output.stat().st_size and report["writer_implementation_sha256"] == provider["implementation_sha256"]
    assert (report["z_count"], report["time_count"], report["valid_pixels"]) == (3, 2, 6 * 91 * 101)
    expected = data[1:3, 1:4, 1:3, 4:95, 3:104]
    with tifffile.TiffFile(output) as doc:
        assert doc.is_ome and not doc.is_bigtiff and doc.series[0].axes == "TZCYX" and len(doc.pages) == 12
        np.testing.assert_array_equal(doc.asarray(), expected)
        for i, page in enumerate(doc.pages):
            if isinstance(page, tifffile.TiffFrame):
                page = page.aspage()
            assert page.compression == 1 and ("ImageDescription" in page.tags) == (i == 0)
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
    run("float-stack", region, *manifest, "--raw", float_source, float_output, "--z-count", 2, "--time-count", 2, "--writer", WRITER)
    with tifffile.TiffFile(float_output) as doc:
        np.testing.assert_array_equal(doc.asarray().view("<u8"), bits)
        schema.assertValid(etree.fromstring(doc.ome_metadata.encode("utf8")))

    deep_source, deep_output = root / "deep.ome.tif", root / "deep-stack.ome.tif"
    deep = np.arange(512 * 2 * 3, dtype="<u2").reshape(512, 2, 3)
    tifffile.imwrite(deep_source, deep, ome=True, photometric="minisblack", metadata={"axes": "ZYX"})
    run("paged-ifds", region, *manifest, "--raw", deep_source, deep_output, "--z-count", 512, "--writer", WRITER)
    with tifffile.TiffFile(deep_output) as doc:
        assert len(doc.pages) == 512 and doc.pages[0].dataoffsets[0] > 65536
        assert "PhysicalSizeZ" not in doc.ome_metadata and "TimeIncrement" not in doc.ome_metadata
        np.testing.assert_array_equal(doc.asarray(), deep)

    refused = root / "refused.ome.tif"
    run("range", *saved, refused, "--z", 3, "--z-count", 2, "--writer", WRITER, expected="range exceeds the source axes")
    run("invalid-crop", *saved, refused, "--x", -1, "--width", 2, "--height", 2,
        "--writer", WRITER, expected="requires a complete valid crop")
    digest = sha(output)
    run("existing", *saved, output, *crop, "--writer", WRITER, expected="nothing was replaced")
    run("protect-source", *saved, source, *crop, "--writer", WRITER, expected="output must not replace")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(output) == digest and {path: sha(path) for path in original} == original
    entry, = json.loads(args.manifest.read_bytes())["plugins"]
    assert sha(args.manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(region),
                      "catalog_host_sha256": sha(host), "module_sha256": entry["module"]["sha256"],
                      "schema_sha256": sha(args.schema), "tifffile_version": tifffile.__version__}))


if __name__ == "__main__":
    main()
