# SPDX-License-Identifier: AGPL-3.0-only
"""Check exact saved-frame H5AD replay against retained native writer outputs."""

import argparse
from contextlib import closing
from hashlib import file_digest
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess

import h5py
import numpy as np


def sha(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def snapshot(path):
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro&immutable=1", uri=True)) as db:
        return (
            db.execute("SELECT id,name,type FROM features ORDER BY idx").fetchall(),
            db.execute("SELECT id FROM observations ORDER BY idx").fetchall(),
            db.execute("SELECT observation,feature,value FROM counts ORDER BY observation,feature").fetchall(),
            db.execute("SELECT x,y FROM coordinates ORDER BY observation").fetchall(),
            db.execute("SELECT value FROM metadata WHERE key='coordinate_frame'").fetchone(),
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "writer_manifest", "fixtures", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    checks = {}

    def run(label, *command, error=None):
        result = subprocess.run([str(args.cli), "--format-plugins", str(args.writer_manifest), *map(str, command)],
                                capture_output=True, encoding="utf8", timeout=60)
        (root / (label + ".log")).write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if error else 0), (label, result.stderr)
        if error:
            assert error in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout else None

    project = root / "target.qpx"
    image = args.fixtures / "image.ppm"
    run("project", "project-create", image, project, "--reader", "ppm")
    for label, domain in (("counts", "raw-counts"), ("real", "normalized-test")):
        native_export = args.fixtures / (label + ".h5ad")
        expected = snapshot(args.fixtures / (label + ".qmx"))
        if label == "real":
            edited = root / "named-features.h5ad"
            shutil.copyfile(native_export, edited)
            native_export = edited
            names = ["Gene α", "Gene α", "受容体 β"]
            types = ["Antibody Capture", "Gene Expression", "Custom"]
            with h5py.File(edited, "r+") as source:
                source["var/feature_name"][:3] = names
                source["var/feature_type"][:3] = types
            features = [(key, name, kind) for (key, _, _), name, kind in zip(expected[0], names, types)]
            expected = (features + expected[0][3:], *expected[1:])
        original = sha(native_export)
        qmx = root / (label + ".qmx")
        indexed = run(label + "-index", "matrix-project-index-h5ad", native_export, project, 1, qmx, domain)
        assert indexed["positions_sha256"] == original and indexed["position_source"] == "embedded"
        assert indexed["value_domain"] == domain and indexed["entries"] > 4096
        assert snapshot(qmx) == expected
        assert indexed["input_profile"] == "h5ad-native-csr/1"
        attached = root / (label + "-attached.qpx")
        attachment = run(label + "-attach", "matrix-attach", project, 1, qmx, indexed["file_sha256"], attached)
        restored = root / (label + "-roundtrip.h5ad")
        run(label + "-reopen-export", "project-matrix-export", attached, 1, attachment["association_id"],
            restored, "org.qupathxx.h5ad-writer")
        with h5py.File(native_export) as source, h5py.File(restored) as target:
            for name in ("X/data", "X/indices", "X/indptr", "obsm/spatial"):
                np.testing.assert_array_equal(source[name][:].view("<u8"), target[name][:].view("<u8"))
            for name in ("var/_index", "var/feature_name", "var/feature_type"):
                np.testing.assert_array_equal(source[name].asstr()[:], target[name].asstr()[:])
            assert source["uns/qpx_coordinate_frame"][()] == target["uns/qpx_coordinate_frame"][()]
        assert sha(native_export) == original

    counts, continuous = (args.fixtures / (label + ".h5ad") for label in ("counts", "real"))
    wrong_image, wrong_project = root / "different.ppm", root / "different.qpx"
    original_pixels = image.read_bytes()
    wrong_image.write_bytes(original_pixels[:-1] + bytes([original_pixels[-1] ^ 1]))
    run("same-canvas-project", "project-create", wrong_image, wrong_project, "--reader", "ppm")
    refused = root / "refused.qmx"
    run("wrong-source", "matrix-project-index-h5ad", counts, wrong_project, 1, refused, "raw-counts",
        error="embedded H5AD frame differs")
    run("wrong-domain", "matrix-project-index-h5ad", continuous, project, 1, refused, "wrong-normalization",
        error="embedded H5AD value domain differs")
    run("wrong-value-kind", "matrix-project-index-h5ad", continuous, project, 1, refused, "raw-counts",
        error="embedded H5AD value domain differs")
    edited = root / "malformed.h5ad"
    shutil.copyfile(counts, edited)
    with h5py.File(edited, "r+") as source:
        source["uns/qpx_coordinate_frame"][()] = "x" * 4097
    run("oversized-frame", "matrix-project-index-h5ad", edited, project, 1, refused, "raw-counts",
        error="read bounded scalar")
    with h5py.File(edited, "r+") as source:
        del source["uns/qpx_coordinate_frame"]
    run("missing-frame", "matrix-project-index-h5ad", edited, project, 1, refused, "raw-counts",
        error="missing selected link: uns/qpx_coordinate_frame")
    catalogue = root / "malformed-catalogue.h5ad"
    shutil.copyfile(counts, catalogue)
    with h5py.File(catalogue, "r+") as source:
        source["var/feature_name"][0] = ""
    run("empty-feature-name", "matrix-project-index-h5ad", catalogue, project, 1, refused, "raw-counts",
        error="Empty or invalid spatial-count identifier")
    with h5py.File(catalogue, "r+") as source:
        source["var/feature_name"][0] = "gene-0"
        del source["var/feature_type"]
        short = source["var"].create_dataset("feature_type", data=["Gene Expression"], dtype=h5py.string_dtype("utf-8"))
        short.attrs["encoding-type"] = "string-array"
        short.attrs["encoding-version"] = "0.2.0"
    run("short-feature-type", "matrix-project-index-h5ad", catalogue, project, 1, refused, "raw-counts",
        error="catalogue axis length differs from its contract: var/feature_type")
    tampered = root / "tampered-profile.qmx"
    shutil.copyfile(root / "counts.qmx", tampered)
    with closing(sqlite3.connect(tampered)) as db:
        db.execute("UPDATE metadata SET value='h5ad-csr_matrix/1' WHERE key='format'")
        db.commit()
    refused_project = root / "refused-project.qpx"
    run("profile-identity", "matrix-attach", project, 1, tampered, sha(tampered), refused_project,
        error="Stored H5AD selection/frame/domain recipe identity differs")
    assert not refused_project.exists()
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    print(json.dumps({"passed": True, "checks": checks, "cli_sha256": sha(args.cli)}))


if __name__ == "__main__":
    main()
