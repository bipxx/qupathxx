# SPDX-License-Identifier: AGPL-3.0-only
"""Verify standalone polygon WKT/WKB exchange through a saved native project."""

import argparse
from contextlib import closing
from hashlib import file_digest
import json
from pathlib import Path
import re
import sqlite3
import struct
import subprocess

from check_wkt_wkb import GeosOracle, wkb, wkt
import numpy as np
import tifffile


READER = "org.qupathxx.wkt-wkb"
NUMERIC = re.compile(rb"[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?")


def sha(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def read_objects(path):
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        return {int(key): (geometry, z, t) for key, geometry, z, t in db.execute(
            "SELECT id,geometry,z,t FROM objects JOIN object_planes "
            "ON objects.image_id=object_planes.image_id AND objects.id=object_planes.object_id")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "reader", "wkt_writer", "wkb_writer", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output
    root.mkdir()
    cli = args.bin_dir / "qupathxx_format_import.exe"
    prefix = [cli]
    for manifest in (args.reader, args.wkt_writer, args.wkb_writer):
        prefix.extend(("--format-plugins", manifest))
    checks = {}

    def run(label, *command, refusal=None):
        result = subprocess.run(list(map(str, [*prefix, *command])), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalog = run("catalogue", "catalog")
    providers = {record["provider_id"]: record for record in catalog["providers"]}
    assert not catalog["diagnostics"]
    image, base, seed, project = (root / name for name in ("image.ome.tif", "base.qpx", "source.wkt", "source.qpx"))
    tifffile.imwrite(image, np.zeros((2, 2, 72, 96), np.uint8), ome=True, photometric="minisblack",
                     metadata={"axes": "TZYX"})
    run("project", "project-create", image, base, "--reader", "tiff")
    step = float.fromhex("0x1.0000000000001p+1")
    near_zero = float.fromhex("0x0.0000000000001p-1022")
    shell = [(-0., step), (16., near_zero), (18., 17.), (2., 18.), (-0., step)]
    hole = [(4., 4.), (5., 9.), (9., 8.), (9., 4.), (4., 4.)]
    first = (3, [shell, hole])
    second = (6, [[[(21., 21.), (26., 22.), (25., 30.), (21., 21.)]],
                  [[(29., 21.), (38., 21.), (40., 33.), (29., 21.)]]])
    other = (1, (53., 49.))
    seed.write_text(wkt((7, [first, second, other])), encoding="ascii")
    source_plane = ("--unpositioned-z", 1, "--unpositioned-time", 0)
    target_plane = ("--unpositioned-z", 0, "--unpositioned-time", 1)
    imported = run("import", "annotations-import", READER, base, 1, seed, project, *source_plane)
    ids = [row["object_id"] for row in imported["objects"]]
    assert len(ids) == 3
    original = read_objects(project)
    assert all((z, t) == (1, 0) for _, z, t in original.values())
    protected = {path: sha(path) for path in (image, base, seed, project)}
    oracle = GeosOracle(args.bin_dir)
    hashes = {}
    try:
        for encoding, manifest in (("wkt", args.wkt_writer), ("wkb", args.wkb_writer)):
            writer = f"org.qupathxx.{encoding}-annotation-writer"
            admitted = providers[writer]
            assert admitted["abi"] == 3 and admitted["domain"] == "annotation-write"
            out = root / f"review.{encoding}"
            command = ("annotations-export", writer, project, 1, out)
            selection = ("--object", ids[1], "--object", ids[0])
            run(f"{encoding}-loss-refusal", *command, *selection, refusal="object_ids_omitted")
            report = run(f"{encoding}-export", *command, *selection, "--allow-losses")
            assert report["writer_sha256"] == admitted["implementation_sha256"]
            assert report["objects"] == 2 and report["bytes"] == out.stat().st_size
            issues = {entry["code"] for entry in report["issues"]}
            assert issues == {"object_ids_omitted", "object_appearance_omitted", "object_planes_omitted", "object_facts_omitted"}
            expected = (7, [second, first])
            check_geometry(out, expected, encoding, oracle)
            reopened = root / f"reopened-{encoding}.qpx"
            result = run(f"{encoding}-reimport", "annotations-import", READER, base, 1, out, reopened, *target_plane)
            ids_again = [row["object_id"] for row in result["objects"]]
            new = read_objects(reopened)
            assert [new[key] for key in ids_again] == [(original[key][0], 0, 1) for key in ids[1::-1]]

            single = root / f"single.{encoding}"
            run(f"{encoding}-single", "annotations-export", writer, project, 1, single,
                "--object", ids[0], "--allow-losses")
            check_geometry(single, first, encoding, oracle)
            refused = root / f"refused.{encoding}"
            run(f"{encoding}-mixed-refusal", "annotations-export", writer, project, 1, refused,
                "--allow-losses", refusal="requires Polygon or MultiPolygon objects")
            digest = sha(out)
            run(f"{encoding}-existing-refusal", *command, *selection, "--allow-losses", refusal="nothing was replaced")
            assert not refused.exists() and sha(out) == digest
            row, = json.loads(manifest.read_bytes())["plugins"]
            assert sha(manifest.parent / row["module"]["path"]) == row["module"]["sha256"]
            hashes[encoding] = row["module"]["sha256"]
    finally:
        oracle.close()
    assert not list(root.glob("*.qpx-tmp-*")) and {path: sha(path) for path in protected} == protected
    print(json.dumps({"passed": True, "checks": checks, "module_sha256": hashes,
                      "geos_checks": oracle.checked, "geos_version": oracle.version}, indent=2))


def check_geometry(path, node, encoding, oracle):
    data = path.read_bytes()
    oracle.check(data, encoding == "wkt", node[0])
    if encoding == "wkb":
        assert data == wkb(node)
    else:
        assert data.startswith(wkt(node).split("(", 1)[0].encode("ascii"))
        expected = NUMERIC.findall(wkt(node).encode("ascii"))
        actual = NUMERIC.findall(data)
        assert len(expected) == len(actual)
        assert [struct.pack("<d", float(v)) for v in actual] == [struct.pack("<d", float(v)) for v in expected]


if __name__ == "__main__":
    main()
