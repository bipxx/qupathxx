# SPDX-License-Identifier: AGPL-3.0-only
"""Verify saved-project ImageJ ZIP export with roifile and the native importer."""

import argparse
from hashlib import file_digest
from importlib.metadata import version
import json
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET
from zipfile import ZipFile

import numpy as np
import roifile
import tifffile


WRITER = "org.qupathxx.imagej-roi-writer"
READER = "org.qupathxx.imagej-roi"
OME = "{http://www.openmicroscopy.org/Schemas/OME/2016-06}"


def sha(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "writer_manifest", "reader_manifest", "ome_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    root = args.output / "保存"
    root.mkdir()
    prefix = [args.cli, "--format-plugins", args.writer_manifest, "--format-plugins", args.reader_manifest,
              "--format-plugins", args.ome_manifest]
    records = {}

    def run(label, *command, status=0, error=None):
        completed = subprocess.run(list(map(str, [*prefix, *command])), capture_output=True,
                                   encoding="utf8", timeout=45)
        (args.output / f"{label}.log").write_text(completed.stdout + completed.stderr, encoding="utf8")
        assert completed.returncode == status, (label, completed.returncode, completed.stdout, completed.stderr)
        if error:
            assert error in completed.stderr, (label, completed.stderr)
        records[label] = status
        return json.loads(completed.stdout) if status == 0 else {}

    catalogue = run("capabilities", "--formats")
    providers = {row["provider_id"]: row for row in catalogue["annotations"]}
    assert providers[WRITER]["export_file"] and not providers[WRITER]["import_file"]
    assert providers[READER]["import_file"] and not providers[READER]["export_file"]
    image, base, seed, authored = (root / n for n in ("image.ome.tif", "base.qpx", "author.ome.xml", "authored.qpx"))
    tifffile.imwrite(image, np.zeros((2, 2, 2, 32, 32), np.uint16), photometric="minisblack",
                     ome=True, metadata={"axes": "TZCYX"})
    run("project", "project-create", image, base, "--reader", "tiff")
    shapes = [
        ("Point", "Point 😀 μ", {"X": "1.25", "Y": "2.5"}),
        ("Line", "Line", {"X1": "2.25", "Y1": "3.5", "X2": "4", "Y2": "6"}),
        ("Rectangle", "Rectangle", {"X": "1.25", "Y": "2.5", "Width": "3.5", "Height": "4.25"}),
        ("Ellipse", "Ellipse", {"X": "12", "Y": "10", "RadiusX": "3", "RadiusY": "2"}),
        ("Polygon", "Polygon", {"Points": "1.25,2.5 7,2 8,8 2,7"}),
        ("Polyline", "Polyline", {"Points": "4,5 8.25,7.5 10,5"}),
        ("Point", "Inexact", {"X": "1.0000000000000002", "Y": "2"}),
        ("Point", "Locked", {"Locked": "true", "X": "7", "Y": "6"}),
    ]
    tree = ET.Element(OME + "OME")
    for i, (kind, name, coordinates) in enumerate(shapes):
        item = ET.SubElement(tree, OME + "ROI", ID=f"ROI:{i}", Name=name)
        union = ET.SubElement(item, OME + "Union")
        style = {"StrokeColor": "-15693569"} if i == 0 else {}
        ET.SubElement(union, OME + kind, ID=f"Shape:{i}", TheC="1", TheZ="1", TheT="1", **style, **coordinates)
    ET.ElementTree(tree).write(seed, encoding="utf-8", xml_declaration=True)
    saved = run("capture", "annotations-import", "org.qupathxx.ome-roi", base, 1, seed, authored)
    ids = [row["object_id"] for row in saved["objects"]]
    selected = [ids[i] for i in (5, 1, 3, 2, 4, 0)]
    object_args = [token for object_id in selected for token in ("--object", object_id)]
    protected = {p: sha(p) for p in (base, image, authored)}
    archive = root / "selected.zip"
    command = ("annotations-export", WRITER, authored, 1)
    run("loss-refusal", *command, archive, *object_args, status=2, error="object_facts_omitted")
    assert not archive.exists()
    result = run("export", *command, archive, *object_args, "--allow-losses")
    assert result["objects"] == 6 and result["bytes"] == archive.stat().st_size
    assert result["writer_sha256"] == providers[WRITER]["implementation_sha256"]
    assert [issue["code"] for issue in result["issues"]] == ["object_facts_omitted"]
    names = [f"roi-{number}.roi" for number in selected]
    with ZipFile(archive) as zipped:
        assert zipped.namelist() == names and zipped.testzip() is None
        assert all(item.compress_type == 0 for item in zipped.infolist())
        raw = [roifile.ImagejRoi.frombytes(zipped.read(name)) for name in names]
    assert [roi.roitype.name for roi in raw] == ["POLYLINE", "LINE", "OVAL", "RECT", "POLYGON", "POINT"]
    assert all((roi.c_position, roi.z_position, roi.t_position) == (2, 2, 2) for roi in raw)
    assert [roi.name for roi in raw] == [shapes[i][1] for i in (5, 1, 3, 2, 4, 0)]
    np.testing.assert_array_equal(raw[0].coordinates(), [[4, 5], [8.25, 7.5], [10, 5]])
    np.testing.assert_array_equal(raw[1].coordinates(), [[2.25, 3.5], [4, 6]])
    assert (raw[2].left, raw[2].top, raw[2].right, raw[2].bottom) == (9, 8, 15, 12)
    assert (raw[3].xd, raw[3].yd, raw[3].widthd, raw[3].heightd) == (1.25, 2.5, 3.5, 4.25)
    np.testing.assert_array_equal(raw[4].coordinates(), [[1.25, 2.5], [7, 2], [8, 8], [2, 7]])
    np.testing.assert_array_equal(raw[5].coordinates(), [[1.25, 2.5]])
    assert raw[5].stroke_color == bytes.fromhex("ffff1088")
    replay = root / "replayed.qpx"
    reimported = run("reimport", "annotations-import", READER, base, 1, archive, replay)
    assert [row["source_id"] for row in reimported["objects"]] == ["zip:" + name for name in names[:-1]] + [
        "zip:" + names[-1] + "#point/0"]
    before, after = root / "source.geojson", root / "replayed.geojson"
    run("export-before", "geojson-export", authored, 1, before, "--allow-losses")
    run("export-after", "geojson-export", replay, 1, after, "--allow-losses")

    def facts(path):
        return {row["properties"]["name"]: (row["geometry"], row["properties"].get("color"))
                for row in json.loads(path.read_bytes())["features"]}

    oracle, observed = facts(before), facts(after)
    assert observed == {name: oracle[name] for _, name, _ in shapes[:6]}
    refused = root / "refused.zip"
    # Both negative cases run after one usable member, exercising partial staging cleanup.
    run("inexact-refusal", *command, refused, "--object", ids[0], "--object", ids[6],
        "--allow-losses", status=2, error="exactly as binary32")
    run("locked-refusal", *command, refused, "--object", ids[0], "--object", ids[7],
        "--allow-losses", status=2, error="cannot preserve a locked object")
    run("protected-project", *command, authored, "--allow-losses", status=2, error="output must not replace its input")
    written = sha(archive)
    run("existing-output", *command, archive, "--allow-losses", status=2, error="nothing was replaced")
    assert sha(archive) == written and not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert {p: sha(p) for p in protected} == protected
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": records, "cli_sha256": sha(args.cli),
                      "module_sha256": entry["module"]["sha256"], "roifile_version": version("roifile"),
                      "archive_sha256": written}))


if __name__ == "__main__":
    main()
