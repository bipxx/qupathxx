# SPDX-License-Identifier: AGPL-3.0-only
"""Verify optional native OME-TIFF crop export against schema and raw pixels."""

import argparse
from hashlib import file_digest
from importlib.metadata import version
import json
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

from lxml import etree
import numpy as np
import tifffile


WRITER = "org.qupathxx.ome-tiff-writer"
OME = "{http://www.openmicroscopy.org/Schemas/OME/2016-06}"


def sha(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "manifest", "schema", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    root = args.output / "保存"
    root.mkdir()
    region = args.bin_dir / "qupathxx_region.exe"
    host = args.bin_dir / "qupathxx_format_import.exe"
    prefix = [region, "--format-plugins", args.manifest]
    schema = etree.XMLSchema(etree.parse(str(args.schema)))
    records = {}

    def run(label, *args, status=0, expected=None):
        result = subprocess.run(list(map(str, args)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == status, (label, result.returncode, result.stdout, result.stderr)
        if expected:
            assert expected in result.stderr, (label, result.stderr)
        records[label] = status
        return json.loads(result.stdout) if not status and result.stdout.startswith("{") else {}

    catalog = run("catalog", host, "--format-plugins", args.manifest, "catalog")
    admitted, = catalog["providers"]
    assert admitted["provider_id"] == WRITER and admitted["domain"] == "image-write" and not catalog["diagnostics"]
    row, = run("capabilities", *prefix, "--formats")["image_writers"]
    assert row["provider_id"] == WRITER and row["export_file"]

    names = ["not selected", "DNA & tissue", "μ signal"]
    source = root / "source.ome.tif"
    data = np.arange(2*2*3*110*130, dtype=np.uint16).reshape(2, 2, 3, 110, 130)
    tifffile.imwrite(source, data, ome=True, photometric="minisblack",
                     metadata={"axes": "TZCYX", "PhysicalSizeX": .325, "PhysicalSizeY": .75,
                               "Channel": {"Name": names}})
    project = root / "base.qpx"
    run("project", host, "project-create", source, project, "--reader", "tiff")
    originals = {p: sha(p) for p in (source, project)}
    output = root / "crop.ome.tif"
    crop = ("--z", 1, "--time", 1, "--channel", 1, "--channels", 2,
            "--x", 3, "--y", 4, "--width", 101, "--height", 91)
    command = ("--raw-project", project, 1)
    result = run("project-export", *prefix, *command, output, *crop, "--writer", WRITER)
    assert result["writer_implementation_sha256"] == admitted["implementation_sha256"]
    assert result["output_bytes"] == output.stat().st_size and result["image_writer"] == WRITER
    expected = data[1, 1, 1:3, 4:95, 3:104]
    with tifffile.TiffFile(output) as doc:
        assert doc.is_ome and not doc.is_bigtiff and len(doc.pages) == 2
        assert "ImageDescription" not in doc.pages[1].tags
        assert doc.series[0].axes == "CYX"
        np.testing.assert_array_equal(doc.asarray(), expected)
        assert doc.pages[0].compression == doc.pages[1].compression == 1
        xml = doc.ome_metadata
    schema.assertValid(etree.fromstring(xml.encode("utf8")))
    assert (sha(source), sha(project)) == tuple(originals.values())
    ome = ET.fromstring(xml)
    pixels = ome.find(f"{OME}Image/{OME}Pixels")
    assert pixels.attrib["Type"] == "uint16" and pixels.attrib["SizeZ"] == pixels.attrib["SizeT"] == "1"
    assert float(pixels.attrib["PhysicalSizeX"]) == .325 and float(pixels.attrib["PhysicalSizeY"]) == .75
    assert [channel.get("Name") for channel in pixels.findall(f"{OME}Channel")] == names[1:]
    provenance = json.loads(ome.find(f"{OME}StructuredAnnotations/{OME}CommentAnnotation/{OME}Value").text)
    assert provenance["source_z"] == provenance["source_time"] == provenance["first_channel"] == 1
    assert provenance["crop"] == {"x": 3, "y": 4, "width": 101, "height": 91}
    assert provenance["project"]["project_sha256"] == originals[project]
    native = root / "native.npy"
    run("native-readback", region, "--raw", output, native, "--channels", 2)
    np.testing.assert_array_equal(np.load(native), np.moveaxis(expected, 0, 2))
    baseline = root / "prior.npy"
    run("legacy-npy", region, *command, baseline, *crop)
    np.testing.assert_array_equal(np.load(baseline), np.moveaxis(expected, 0, 2))

    floats = root / "float.tif"
    bits = np.array([[0x8000000000000000, 0x7ff8000000000071], [0x7ff0000000000000, 1]], dtype="<u8")
    tifffile.imwrite(floats, bits.view("<f8"), photometric="minisblack")
    float_result = root / "float.ome.tif"
    run("float-export", *prefix, "--raw", floats, float_result, "--writer", WRITER)
    with tifffile.TiffFile(float_result) as doc:
        np.testing.assert_array_equal(doc.asarray().view("<u8"), bits)
        xml = doc.ome_metadata
    schema.assertValid(etree.fromstring(xml.encode("utf8")))
    assert "PhysicalSizeX" not in xml and "PhysicalSizeY" not in xml
    maximum = root / "u64.tif"
    tifffile.imwrite(maximum, np.array([[2**64-1]], dtype=np.uint64), photometric="minisblack")
    refused = root / "refused.ome.tif"
    run("unsupported-type", *prefix, "--raw", maximum, refused, "--writer", WRITER, status=2,
        expected="no selected encoding for this sample type")
    run("invalid-crop", *prefix, *command, refused, "--x", -1, "--width", 4, "--height", 4,
        "--writer", WRITER, status=2, expected="requires a complete valid crop")
    run("bundled-refusal", *prefix, *command, refused, "--writer", WRITER, "--bundle", status=2,
        expected="no bundle or validity wrapper")
    run("missing-provider", region, *command, refused, *crop, "--writer", WRITER, status=2,
        expected="provider is not admitted")
    written = sha(output)
    run("existing", *prefix, *command, output, *crop, "--writer", WRITER, status=2, expected="nothing was replaced")
    run("protect-source", *prefix, *command, source, *crop, "--writer", WRITER, status=2,
        expected="output must not replace")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(output) == written and {p: sha(p) for p in originals} == originals
    entry, = json.loads(args.manifest.read_bytes())["plugins"]
    assert sha(args.manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": records, "region_sha256": sha(region),
                      "catalog_host_sha256": sha(host), "module_sha256": entry["module"]["sha256"],
                      "schema_sha256": sha(args.schema), "tifffile_version": version("tifffile")}))


if __name__ == "__main__":
    main()
