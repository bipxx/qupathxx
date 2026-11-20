# SPDX-License-Identifier: AGPL-3.0-only
"""Verify a relocated native H5AD writer against the saved QMX records."""

import argparse
from contextlib import closing
from hashlib import file_digest
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess

import anndata
import numpy as np


WRITER = "org.qupathxx.h5ad-writer"
CSV = "org.qupathxx.csv-matrix"


def sha(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def check_matrix(matrix, target, domain):
    with closing(sqlite3.connect(matrix.as_uri() + "?mode=ro&immutable=1", uri=True)) as db:
        observations = db.execute("SELECT id FROM observations ORDER BY idx").fetchall()
        features = db.execute("SELECT id,name,type FROM features ORDER BY idx").fetchall()
        entries = db.execute("SELECT observation,feature,value FROM counts ORDER BY observation,feature").fetchall()
        xy = db.execute("SELECT x,y FROM coordinates ORDER BY observation").fetchall()
        frame = db.execute("SELECT value FROM metadata WHERE key='coordinate_frame'").fetchone()[0]
    adata = anndata.read_h5ad(target)
    assert adata.X.format == "csr" and adata.shape == (len(observations), len(features))
    assert list(adata.obs_names) == [row[0] for row in observations]
    assert list(zip(adata.var_names, adata.var["feature_name"], adata.var["feature_type"])) == features
    assert adata.uns["qpx_coordinate_frame"] == frame
    expected_xy = np.array([(struct.unpack("<d", x)[0], struct.unpack("<d", y)[0]) for x, y in xy])
    np.testing.assert_array_equal(adata.obsm["spatial"].view("<u8"), expected_xy.view("<u8"))
    first, counts = np.unique([row[0] for row in entries], return_counts=True)
    offsets = np.zeros(len(observations) + 1, dtype=np.int64)
    offsets[first + 1] = counts
    np.testing.assert_array_equal(adata.X.indptr, offsets.cumsum())
    np.testing.assert_array_equal(adata.X.indices, [row[1] for row in entries])
    expected = [int.from_bytes(row[2], "little") for row in entries]
    np.testing.assert_array_equal(adata.X.data.view("<u8"), np.array(expected, dtype="<u8"))
    if domain == "raw-counts":
        assert adata.X.dtype == np.dtype("<u8") and 2**64 - 1 in expected
        assert "qpx_matrix_domain" not in adata.uns
    else:
        assert adata.X.dtype == np.dtype("<f8") and 2**63 in expected
        assert adata.uns["qpx_matrix_domain"] == domain
    assert 0 in expected and len(entries) > 4096


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "manifest", "csv", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    plugins = args.output / "relocated plugins"
    plugins.mkdir()
    manifest = plugins / args.manifest.name
    dll = json.loads(args.manifest.read_text(encoding="utf8"))["plugins"][0]["module"]["path"]
    shutil.copyfile(args.manifest, manifest)
    shutil.copyfile(args.manifest.parent / dll, plugins / dll)
    records = {}

    def run(label, *command, status=0, candidate=manifest, env=None):
        completed = subprocess.run([str(args.cli), "--format-plugins", str(candidate),
                                    "--format-plugins", str(args.csv), *map(str, command)],
                                   check=False, capture_output=True, encoding="utf8", env=env)
        (args.output / (label + ".log")).write_text(completed.stdout + completed.stderr, encoding="utf8")
        assert completed.returncode == status, (label, completed.returncode, completed.stdout, completed.stderr)
        records[label] = completed.returncode
        return json.loads(completed.stdout or completed.stderr)

    catalog = run("catalog", "catalog")
    assert not catalog["diagnostics"], catalog
    writer = next(row for row in catalog["providers"] if row["provider_id"] == WRITER)
    assert writer["domain"] == "matrix-write"
    matrix_row = next(row for row in run("capabilities", "--formats")["matrix"] if row["provider_id"] == WRITER)
    assert matrix_row["can_export"] and not matrix_row["can_import"] and not matrix_row["can_open"]
    wrong = plugins / "bad-hash.json"
    descriptor = json.loads(manifest.read_text(encoding="utf8"))
    descriptor["plugins"][0]["module"]["sha256"] = "0" * 64
    wrong.write_text(json.dumps(descriptor), encoding="utf8")
    refused = run("reject-digest", "catalog", candidate=wrong)
    assert WRITER not in {row["provider_id"] for row in refused["providers"]}
    assert any("digest" in diagnostic or "SHA-256" in diagnostic for diagnostic in refused["diagnostics"])

    root = args.output / "保存"
    root.mkdir()
    ppm, base, positions = (root / name for name in ("image.ppm", "base.qpx", "positions.tsv"))
    ppm.write_bytes(b"P6\n32 32\n255\n" + bytes([186]) * (32 * 32 * 3))
    run("project", "project-create", ppm, base, "--reader", "ppm")
    n = 270
    ids = ["0001", "1", "α"] + [f"id-{i}" for i in range(3, n)]
    features = [f"gene-{i}" for i in range(20)]
    positions.write_text("observation_id\tx_px\ty_px\n" + "".join(
        f"{ids[i]}\t{i % 20 + .25}\t{i // 20 + .5}\n" for i in reversed(range(n))), encoding="utf8")
    for label, domain, rows in (
        ("counts", "raw-counts", ["0", str(2**64 - 1), str(2**53 + 1)] + ["12"] * 17),
        ("real", "normalized-test", ["0", "-0", "1.0000000000000002"] + ["-2.5"] * 17),
    ):
        table, matrix, project, target = (root / (label + suffix) for suffix in (".csv", ".qmx", ".qpx", ".h5ad"))
        table.write_text("spot," + ",".join(features) + "\n" + "".join(
            identifier + "," + ",".join(rows[i % 20:] + rows[:i % 20]) + "\n" for i, identifier in enumerate(ids)),
            encoding="utf8")
        options = json.dumps({"observation_id": "spot", "feature_columns": features, "value_domain": domain})
        indexed = run(label + "-index", "matrix-project-index", CSV, table, positions, base, 1, matrix,
                      "--plugin-options-json", options)
        saved = run(label + "-attach", "matrix-attach", base, 1, matrix, indexed["file_sha256"], project)
        assert saved["owned"] and saved["frame_sha256"] == indexed["frame_sha256"]
        retained = Path(run(label + "-reopen", "project-matrix-info", project, 1, saved["association_id"])["input"])
        table.rename(table.with_suffix(".offline"))
        original = (sha(matrix), sha(project), sha(retained), sha(ppm))
        command = ("project-matrix-export", project, 1, saved["association_id"])
        report = run(label + "-export", *command, target, WRITER)
        assert report["writer_implementation_sha256"] == writer["implementation_sha256"]
        assert report["frame_sha256"] == indexed["frame_sha256"] and report["entries"] == indexed["entries"]
        assert report["bytes"] == target.stat().st_size and report["value_domain"] == domain
        check_matrix(matrix, target, domain)
        written = sha(target)
        run(label + "-refuse-existing", *command, target, WRITER, status=2)
        run(label + "-protect-owned", *command, retained, WRITER, status=2)
        refused = root / "refused.h5ad"
        run(label + "-refuse-reader", *command, refused, CSV, status=2)
        assert sha(target) == written and not refused.exists()
        failure = run(label + "-stage-failure", *command, refused, WRITER, status=2,
                      env={**os.environ, "HDF5_PREFER_WINDOWS_CODE_PAGE": "true"})
        assert "UTF-8 path" in failure["error"] and not refused.exists()
        assert not list(root.glob(".qpx-matrix-*")) and not list(root.glob("*.qpx-tmp-*"))
        assert (sha(matrix), sha(project), sha(retained), sha(ppm)) == original

    matrix, axes, observations, table, project, target = (root / name for name in (
        "unframed.mtx", "features.tsv", "observations.tsv", "unframed.qmx", "unframed.qpx", "unframed.h5ad"
    ))
    matrix.write_text("%%MatrixMarket matrix coordinate integer general\n2 3 3\n1 3 0\n1 1 7\n2 1 5\n", encoding="ascii")
    axes.write_text("feature_id\nA\nB\n", encoding="ascii")
    observations.write_text("observation_id\n0001\n1\nα\n", encoding="utf8")
    run("unframed-index", "matrix-market-index", matrix, axes, observations, table, "--catalogue", "qpx")
    positions.write_text("observation_id\tx_px\ty_px\n0001\t1\t2\n1\t2\t3\nα\t3\t4\n", encoding="utf8")
    saved = run("unframed-attach", "project-matrix-import-positions", base, 1, table, positions, project)
    report = run("unframed-export", "project-matrix-export", project, 1, saved["matrix_source_sha256"], target, WRITER)
    assert "frame_sha256" not in report
    adata = anndata.read_h5ad(target)
    assert list(adata.obs_names) == ["0001", "1", "α"] and list(adata.var_names) == ["A", "B"]
    np.testing.assert_array_equal(adata.X.indptr, [0, 2, 2, 3])
    np.testing.assert_array_equal(adata.X.indices, [0, 1, 0])
    np.testing.assert_array_equal(adata.X.data, [7, 5, 0])
    assert "spatial" not in adata.obsm and "qpx_coordinate_frame" not in adata.uns
    print(json.dumps({"passed": True, "checks": records, "cli_sha256": sha(args.cli), "module_sha256": sha(plugins / dll)}))


if __name__ == "__main__":
    main()
