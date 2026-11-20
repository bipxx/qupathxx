# SPDX-License-Identifier: AGPL-3.0-only
"""Check canvas-bound SVG export and native reimport of saved annotations."""

import argparse
from hashlib import file_digest
import json
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

import numpy as np
import tifffile


WRITER = "org.qupathxx.svg-annotation-writer"
READER = "org.qupathxx.svg-annotations"
OME = "{http://www.openmicroscopy.org/Schemas/OME/2016-06}"
SVG = "{http://www.w3.org/2000/svg}"


def sha(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "writer_manifest", "reader_manifest", "ome_manifest", "abi1_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    prefix = [args.cli]
    for manifest in (args.writer_manifest, args.reader_manifest, args.ome_manifest, args.abi1_manifest):
        prefix.extend(("--format-plugins", manifest))
    records = {}

    def run(label, *command, error=None):
        completed = subprocess.run(list(map(str, [*prefix, *command])), capture_output=True,
                                   encoding="utf8", timeout=45)
        (root / f"{label}.log").write_text(completed.stdout + completed.stderr, encoding="utf8")
        expected = 2 if error else 0
        assert completed.returncode == expected, (label, completed.returncode, completed.stdout, completed.stderr)
        if error:
            assert error in completed.stderr, (label, completed.stderr)
        records[label] = expected
        return json.loads(completed.stdout) if expected == 0 else {}

    catalog = run("catalogue", "catalog")
    providers = {row["provider_id"]: row for row in catalog["providers"]}
    assert not catalog["diagnostics"] and providers[WRITER]["abi"] == 2
    assert providers["org.qupathxx.imagej-roi-writer"]["abi"] == 1
    image, base, seed, authored = (root / n for n in ("image.ome.tif", "base.qpx", "author.ome.xml", "authored.qpx"))
    tifffile.imwrite(image, np.zeros((2, 2, 2, 37, 61), np.uint16), photometric="minisblack",
                     ome=True, metadata={"axes": "TZCYX"})
    run("project", "project-create", image, base, "--reader", "tiff")
    shapes = [
        ("Line", "Line μ <&>", {"X1": "2.0000000000000004", "Y1": "3.5", "X2": "42", "Y2": "6"}),
        ("Rectangle", "Rectangle", {"X": "1.25", "Y": "2.5", "Width": "3.5", "Height": "4.25"}),
        ("Ellipse", "Ellipse", {"X": "12", "Y": "10", "RadiusX": "3", "RadiusY": "2"}),
        ("Polygon", "Polygon", {"Points": "1.25,2.5 7,2 8,8 2,7"}),
        ("Polyline", "Polyline", {"Points": "4,5 8.25,7.5 10,5"}),
        ("Point", "Point", {"X": "7", "Y": "6"}),
        ("Rectangle", "Locked", {"Locked": "true", "X": "1", "Y": "2", "Width": "3", "Height": "4"}),
        ("Line", "Other plane", {"TheZ": "1", "X1": "2", "Y1": "3", "X2": "4", "Y2": "5"}),
    ]
    tree = ET.Element(OME + "OME")
    for i, (kind, name, coords) in enumerate(shapes):
        item = ET.SubElement(tree, OME + "ROI", ID=f"ROI:{i}", Name=name)
        union = ET.SubElement(item, OME + "Union")
        ET.SubElement(union, OME + kind, ID=f"Shape:{i}", StrokeColor="-15693569", **coords)
    ET.ElementTree(tree).write(seed, encoding="utf-8", xml_declaration=True)
    plane = ("--unpositioned-z", 0, "--unpositioned-time", 0)
    captured = run("capture", "annotations-import", "org.qupathxx.ome-roi", base, 1, seed, authored, *plane)
    ids = [row["object_id"] for row in captured["objects"]]
    order = (4, 1, 3, 2, 0)
    selected = [ids[i] for i in order]
    object_args = [token for object_id in selected for token in ("--object", object_id)]
    protected = {p: sha(p) for p in (base, image, authored)}
    overlay = root / "selected.svg"
    command = ("annotations-export", WRITER, authored, 1)
    run("loss-refusal", *command, overlay, *object_args, error="object_facts_omitted")
    assert not overlay.exists()
    result = run("export", *command, overlay, *object_args, "--allow-losses")
    assert result["objects"] == 5 and result["bytes"] == overlay.stat().st_size
    assert result["writer_sha256"] == providers[WRITER]["implementation_sha256"]
    assert [issue["code"] for issue in result["issues"]] == ["object_facts_omitted"]
    document = ET.parse(overlay).getroot()
    assert document.tag == SVG + "svg" and document.attrib == {"width": "61", "height": "37"}
    assert [child.tag.removeprefix(SVG) for child in document] == ["polyline", "rect", "polygon", "ellipse", "line"]
    assert [child.attrib["id"] for child in document] == [f"qpx-{i}" for i in selected]
    assert [child.findtext(SVG + "title") for child in document] == [shapes[i][1] for i in order]
    color = f"#{((-15693569 & 0xffffffff) >> 8):06x}"
    assert all(child.attrib["fill"] == "none" and child.attrib["stroke"] == color for child in document)
    assert document[-1].attrib["x1"] == "2.0000000000000004"

    replay = root / "replayed.qpx"
    imported = run("reimport", "annotations-import", READER, base, 1, overlay, replay, *plane)
    assert [row["source_id"] for row in imported["objects"]] == [f"qpx-{i}" for i in selected]
    before, after = root / "source.geojson", root / "replayed.geojson"
    run("geojson-before", "geojson-export", authored, 1, before, "--allow-losses")
    run("geojson-after", "geojson-export", replay, 1, after, "--allow-losses")

    def facts(path):
        return {row["properties"]["name"]: (row["geometry"], row["properties"].get("color"))
                for row in json.loads(path.read_bytes())["features"]}

    source, restored = facts(before), facts(after)
    assert restored == {shapes[i][1]: source[shapes[i][1]] for i in order}
    other_image, other_project = root / "other.tif", root / "other.qpx"
    tifffile.imwrite(other_image, np.zeros((37, 62), np.uint16), photometric="minisblack")
    run("other-canvas", "project-create", other_image, other_project, "--reader", "tiff")
    wrong = root / "wrong-canvas.qpx"
    run("canvas-refusal", "annotations-import", READER, other_project, 1, overlay, wrong, error="canvas")
    assert not wrong.exists()

    refused = root / "refused.svg"
    for label, i, error in (("point", 5, "cannot represent"), ("locked", 6, "lock state"), ("plane", 7, "default image plane")):
        run(label, *command, refused, "--object", ids[1], "--object", ids[i], "--allow-losses", error=error)
    run("protect-project", *command, authored, "--allow-losses", error="output must not replace its input")
    written = sha(overlay)
    run("existing-overlay", *command, overlay, *object_args, "--allow-losses", error="nothing was replaced")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert {p: sha(p) for p in protected} == protected and sha(overlay) == written
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": records, "cli_sha256": sha(args.cli),
                      "module_sha256": entry["module"]["sha256"], "overlay_sha256": written}))


if __name__ == "__main__":
    main()
