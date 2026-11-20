# SPDX-License-Identifier: AGPL-3.0-only
"""Compare native Loom exports to saved QMX and reimport the numeric matrix natively."""

import argparse
from contextlib import closing
from hashlib import file_digest
from importlib.metadata import version
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess

import h5py
import loompy
import numpy as np


WRITER = "org.qupathxx.loom-writer"


def sha(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def matrix_bits(db, shape):
    bits = np.zeros(shape, dtype="<u8")
    present = np.zeros(shape, dtype="u1")
    for f, o, value in db.execute("SELECT feature,observation,value FROM counts"):
        bits[f, o] = int.from_bytes(value, "little")
        present[f, o] = 1
    return bits, present


def check_file(source, target):
    with closing(sqlite3.connect(source.as_uri() + "?mode=ro&immutable=1", uri=True)) as db:
        obs = [row[0] for row in db.execute("SELECT id FROM observations ORDER BY idx")]
        features = db.execute("SELECT id,name,type FROM features ORDER BY idx").fetchall()
        meta = dict(db.execute("SELECT key,value FROM metadata"))
        coords = []
        if "coordinate_frame" in meta:
            coords = [(struct.unpack("<d", x)[0], struct.unpack("<d", y)[0])
                      for x, y in db.execute("SELECT x,y FROM coordinates ORDER BY observation")]
        bits, present = matrix_bits(db, (len(features), len(obs)))
    validator = loompy.LoomValidator(version="3.0.0")
    assert validator.validate(str(target)), validator.errors
    domain = meta["domain"]
    dtype = "<u8" if domain == "raw-counts" else "<f8"
    with h5py.File(target) as loom:
        assert loom["attrs/LOOM_SPEC_VERSION"].asstr()[()] == "3.0.0"
        assert loom["attrs/qpx_matrix_domain"].asstr()[()] == domain
        assert loom["matrix"].dtype == np.dtype(dtype)
        np.testing.assert_array_equal(loom["matrix"][:].view("<u8"), bits)
        assert loom["layers/qpx_stored"].dtype == np.dtype("u1")
        np.testing.assert_array_equal(loom["layers/qpx_stored"][:], present)
        assert list(loom["col_attrs/ID"].asstr()[:]) == obs
        row_attrs = loom["row_attrs"]
        assert list(zip(*(row_attrs[k].asstr()[:] for k in ("ID", "Name", "Type")))) == features
        if coords:
            assert loom["attrs/qpx_coordinate_frame"].asstr()[()] == meta["coordinate_frame"]
            xy = np.column_stack((loom["col_attrs/qpx_x"][:], loom["col_attrs/qpx_y"][:]))
            np.testing.assert_array_equal(xy.view("<u8"), np.array(coords).view("<u8"))
        else:
            assert "qpx_coordinate_frame" not in loom["attrs"] and "qpx_x" not in loom["col_attrs"]
        assert len(loom["row_graphs"]) == len(loom["col_graphs"]) == 0
    return domain, obs, bits, present, coords


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "writer_manifest", "reader_manifest", "projects", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    relocated = args.output / "relocated writer"
    relocated.mkdir()
    writer_manifest = relocated / args.writer_manifest.name
    shutil.copyfile(args.writer_manifest, writer_manifest)
    module = json.loads(writer_manifest.read_text(encoding="utf8"))["plugins"][0]["module"]["path"]
    shutil.copyfile(args.writer_manifest.parent / module, relocated / module)
    records = {}

    def run(label, *command, status=0, env=None):
        completed = subprocess.run([str(args.cli), "--format-plugins", str(writer_manifest),
                                    "--format-plugins", str(args.reader_manifest), *map(str, command)],
                                   capture_output=True, encoding="utf8", env=env)
        (args.output / f"{label}.log").write_text(completed.stdout + completed.stderr, encoding="utf8")
        assert completed.returncode == status, (label, completed.returncode, completed.stdout, completed.stderr)
        records[label] = completed.returncode
        return json.loads(completed.stdout or completed.stderr)

    catalog = run("catalog", "catalog")
    assert not catalog["diagnostics"]
    providers = {row["provider_id"]: row for row in catalog["providers"]}
    assert providers[WRITER]["domain"] == "matrix-write" and providers["org.qupathxx.loom"]["domain"] == "matrix"
    path = args.output / "保存"
    path.mkdir()
    for label in ("counts", "real", "unframed"):
        project = args.projects / f"{label}.qpx"
        matrix, = run(f"{label}-matrix", "project-matrices", project, 1)["matrices"]
        source = Path(matrix["path"])
        original = (sha(project), sha(source))
        target = path / f"{label}.loom"
        command = ("project-matrix-export", project, 1, matrix["association_id"])
        report = run(f"{label}-export", *command, target, WRITER)
        assert report["writer_implementation_sha256"] == providers[WRITER]["implementation_sha256"]
        domain, observations, bits, stored, coords = check_file(source, target)
        assert report["bytes"] == target.stat().st_size and report["value_domain"] == domain
        assert bool(report.get("frame_sha256")) == bool(coords)
        if label == "unframed":
            assert np.count_nonzero(stored) == 3 and np.any((stored == 1) & (bits == 0))
            assert np.any(np.sum(stored, axis=0) == 0)
        else:
            assert np.count_nonzero(stored) > 4096
            sentinel = 2**64 - 1 if label == "counts" else 2**63
            assert np.any(bits == sentinel)
        original_payload = sha(target)
        options = json.dumps({"matrix": "/matrix", "feature_ids": "/row_attrs/ID", "observation_ids": "/col_attrs/ID",
                              "feature_names": "/row_attrs/Name",
                              "domain": "counts" if domain == "raw-counts" else "continuous", "value_domain": domain})
        positions = path / f"{label}.tsv"
        positions.write_text("observation_id\tx_px\ty_px\n" + "".join(
            f"{identifier}\t{x!r}\t{y!r}\n" for identifier, (x, y) in
            zip(observations, coords or [(i + .25, .5) for i in range(len(observations))])), encoding="utf8")
        reimported = path / f"{label}.qmx"
        run(f"{label}-native-import", "matrix-index", "org.qupathxx.loom", target, positions,
            args.projects / "image.ppm", reimported, "--plugin-options-json", options)
        with closing(sqlite3.connect(reimported.as_uri() + "?mode=ro&immutable=1", uri=True)) as db:
            np.testing.assert_array_equal(matrix_bits(db, bits.shape)[0], bits)
        run(f"{label}-existing", *command, target, WRITER, status=2)
        run(f"{label}-protected", *command, source, WRITER, status=2)
        refused = path / "refused.loom"
        refusal = run(f"{label}-cleanup", *command, refused, WRITER, status=2,
                      env={**os.environ, "HDF5_PREFER_WINDOWS_CODE_PAGE": "true"})
        assert "UTF-8 path" in refusal["error"] and not refused.exists()
        assert not list(path.glob(".qpx-matrix-*")) and not list(path.glob("*.qpx-tmp-*"))
        assert (sha(project), sha(source)) == original and sha(target) == original_payload
    print(json.dumps({"passed": True, "checks": records,
                      "versions": {p: version(p) for p in ("loompy", "h5py", "numpy")},
                      "cli_sha256": sha(args.cli), "module_sha256": sha(relocated / module)}))


if __name__ == "__main__":
    main()
