# SPDX-License-Identifier: AGPL-3.0-only
"""Verify Loom stored-entry replay, coordinates, paging and refusal."""

import argparse
from contextlib import closing
from hashlib import file_digest
import json
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess

import h5py
import numpy as np


PROVIDER = "org.qupathxx.loom-sparse"
DENSE = "org.qupathxx.loom"
WRITER = "org.qupathxx.loom-writer"


def sha(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def options(domain, sparse=True, observation_names=False):
    values = {"matrix": "/matrix", "feature_ids": "/row_attrs/ID", "observation_ids": "/col_attrs/ID",
              "feature_names": "/row_attrs/Name", "value_domain": domain,
              "domain": "counts" if domain == "raw-counts" else "continuous"}
    if sparse:
        values["presence"] = "/layers/qpx_stored"
    if observation_names:
        values["observation_names"] = "/col_attrs/Name"
    return json.dumps(values)


def verify_qmx(qmx, loom, positions):
    with closing(sqlite3.connect(qmx.as_uri() + "?mode=ro&immutable=1", uri=True)) as db, h5py.File(loom) as source:
        bits = source["matrix"][:].view("<u8")
        expected = {(f, o): int(bits[f, o]) for f, o in zip(*np.nonzero(source["layers/qpx_stored"][:]))}
        actual = {(f, o): int.from_bytes(value, "little")
                  for f, o, value in db.execute("SELECT feature,observation,value FROM counts")}
        assert actual == expected
        assert [r[0] for r in db.execute("SELECT id FROM observations ORDER BY idx")] == list(source["col_attrs/ID"].asstr()[:])
        assert db.execute("SELECT id,name FROM features ORDER BY idx").fetchall() == list(
            zip(source["row_attrs/ID"].asstr()[:], source["row_attrs/Name"].asstr()[:]))
        xy = [tuple(struct.unpack("<d", value)[0] for value in row)
              for row in db.execute("SELECT x,y FROM coordinates ORDER BY observation")]
        np.testing.assert_array_equal(np.asarray(xy, dtype="<f8").view("<u8"), positions.view("<u8"))
        return len(expected)


def independent_fixture(path, positions):
    count = 5003
    with h5py.File(path, "w") as file:
        strings = h5py.string_dtype("utf-8")
        attrs = file.create_group("attrs")
        attrs.create_dataset("LOOM_SPEC_VERSION", data="3.0.0", dtype=strings)
        attrs.create_dataset("qpx_matrix_domain", data="raw-counts", dtype=strings)
        rows, cols = file.create_group("row_attrs"), file.create_group("col_attrs")
        features = [f"g{i}" for i in range(count)]
        for key in ("ID", "Name"):
            rows.create_dataset(key, data=features, dtype=strings)
        cols.create_dataset("ID", data=["first", "second"], dtype=strings)
        file.create_group("row_graphs")
        file.create_group("col_graphs")
        presence = np.ones((count, 2), dtype="u1")
        presence[7:500, 0] = 0
        presence[4093:4110, 1] = 0
        values = np.arange(count*2, dtype="<u8").reshape(count, 2) + (2**53+13)
        values[presence == 0] = 0
        values[4096, 0] = 0
        values[5000, 1] = 2**64-1
        file.create_dataset("matrix", data=values, chunks=(137, 1), compression="gzip")
        file.create_group("layers").create_dataset("qpx_stored", data=presence, chunks=(277, 1), compression="gzip")
    positions.write_text("observation_id\tx_px\ty_px\nfirst\t1.25\t2.5\nsecond\t3.75\t4.25\n", encoding="utf8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--embedded", action="store_true")
    for name in ("cli", "manifest", "dense_manifest", "writer_manifest", "fixture", "image", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    prefix = [args.cli]
    for manifest in (args.manifest, args.dense_manifest, args.writer_manifest):
        prefix.extend(("--format-plugins", manifest))
    checks = {}

    def run(label, *command, expected=None):
        result = subprocess.run(list(map(str, [*prefix, *command])), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if expected else 0), (label, result.returncode, result.stderr)
        if expected:
            assert expected in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalog = run("catalog", "catalog")
    providers = {entry["provider_id"]: entry for entry in catalog["providers"]}
    assert not catalog["diagnostics"] and providers[PROVIDER]["abi"] == 5 and providers[DENSE]["abi"] == 2
    project = root / "fresh.qpx"
    run("project", "project-create", args.image, project, "--reader", "ppm")
    for label in ("counts", "real", "unframed"):
        source = args.fixture / f"{label}.loom"
        original = sha(source)
        tsv = args.fixture / f"{label}.tsv"
        with h5py.File(source) as loom:
            domain = loom["attrs/qpx_matrix_domain"].asstr()[()]
            if label == "unframed":
                positions = np.array([[.25,.5], [1.25,.5], [2.25,.5]], dtype="<f8")
            else:
                positions = np.column_stack((loom["col_attrs/qpx_x"][:], loom["col_attrs/qpx_y"][:]))
        qmx = root / f"{label}.qmx"
        command = ("matrix-project-index", PROVIDER, source, tsv, project, 1)
        report = run(f"{label}-index", *command, qmx, "--plugin-options-json", options(domain))
        assert "sparse" in report["input_profile"] and report["entries"] == verify_qmx(qmx, source, positions)
        if label == "unframed":
            assert report["entries"] == 3
            dense = root / "dense-control.qmx"
            dense_report = run("dense-control", "matrix-project-index", DENSE, source, tsv, project, 1, dense,
                               "--plugin-options-json", options(domain, sparse=False))
            assert dense_report["entries"] == 6
        else:
            attached = root / f"{label}-attached.qpx"
            joined = run(f"{label}-attach", "matrix-attach", project, 1, qmx, report["file_sha256"], attached)
            target = root / f"{label}-roundtrip.loom"
            run(f"{label}-roundtrip", "project-matrix-export", attached, 1, joined["association_id"], target, WRITER)
            with h5py.File(source) as original_loom, h5py.File(target) as exported:
                for name in ("matrix", "layers/qpx_stored", "col_attrs/qpx_x", "col_attrs/qpx_y"):
                    assert original_loom[name][:].tobytes() == exported[name][:].tobytes()
        assert sha(source) == original

    fixture, tsv = root / "paged.loom", root / "paged.tsv"
    independent_fixture(fixture, tsv)
    qmx = root / "paged.qmx"
    page = run("paged-index", "matrix-project-index", PROVIDER, fixture, tsv, project, 1, qmx,
               "--plugin-options-json", options("raw-counts"))
    assert page["entries"] > 8192
    assert verify_qmx(qmx, fixture, np.array([[1.25, 2.5], [3.75, 4.25]], dtype="<f8")) == page["entries"]
    refused = root / "refused.qmx"
    for label, mask, reason in (("nonbinary-mask", 2, "must be 0 or 1"),
                                ("hidden-value", 0, "must contain positive zero")):
        changed = root / f"{label}.loom"
        shutil.copyfile(fixture, changed)
        with h5py.File(changed, "r+") as file:
            file["layers/qpx_stored"][0, 0] = mask
        run(label, "matrix-project-index", PROVIDER, changed, tsv, project, 1, refused,
            "--plugin-options-json", options("raw-counts"), expected=reason)
    empty = root / "empty.loom"
    shutil.copyfile(fixture, empty)
    with h5py.File(empty, "r+") as file:
        file["layers/qpx_stored"][:] = 0
        file["matrix"][:] = 0
    empty_output = root / "empty.qmx"
    result = run("all-absent", "matrix-project-index", PROVIDER, empty, tsv, project, 1, empty_output,
                 "--plugin-options-json", options("raw-counts"))
    assert result["entries"] == verify_qmx(empty_output, empty, np.array([[1.25, 2.5], [3.75, 4.25]], dtype="<f8")) == 0
    assert not refused.exists()

    if args.embedded:
        assert providers[PROVIDER]["version"] in ("1.1.0", "1.2.0")
        named = providers[PROVIDER]["version"] == "1.2.0"

        def embedded_index(label, source, target, output, domain, provider=PROVIDER, expected=None,
                           observation_names=False):
            return run(label, "matrix-project-index-embedded", provider, source, target, 1, output,
                       "--plugin-options-json", options(domain, provider == PROVIDER, observation_names), expected=expected)

        for label in ("counts", "real"):
            source = args.fixture / f"{label}.loom"
            original = sha(source)
            with h5py.File(source) as file:
                domain = file["attrs/qpx_matrix_domain"].asstr()[()]
                positions = np.column_stack((file["col_attrs/qpx_x"][:], file["col_attrs/qpx_y"][:]))
            qmx = root / f"{label}-embedded.qmx"
            report = embedded_index(f"{label}-embedded", source, project, qmx, domain)
            assert report["position_source"] == "embedded"
            assert report["positions_sha256"] == original == report["receipt"]["source_sha256"]
            assert report["entries"] == verify_qmx(qmx, source, positions)
            attached = root / f"{label}-embedded-attached.qpx"
            joined = run(f"{label}-embedded-attach", "matrix-attach", project, 1, qmx, report["file_sha256"], attached)
            exported = root / f"{label}-embedded-roundtrip.loom"
            run(f"{label}-embedded-roundtrip", "project-matrix-export", attached, 1, joined["association_id"], exported, WRITER)
            with h5py.File(source) as old, h5py.File(exported) as new:
                for name in ("matrix", "layers/qpx_stored", "col_attrs/qpx_x", "col_attrs/qpx_y"):
                    assert old[name][:].tobytes() == new[name][:].tobytes()
                assert old["attrs/qpx_coordinate_frame"][()] == new["attrs/qpx_coordinate_frame"][()]
            assert sha(source) == original

        source = args.fixture / "counts.loom"
        other_image = root / "same-canvas.ppm"
        image_bytes = args.image.read_bytes()
        other_image.write_bytes(image_bytes[:-1] + bytes([image_bytes[-1] ^ 1]))
        other_project = root / "same-canvas.qpx"
        run("same-canvas-project", "project-create", other_image, other_project, "--reader", "ppm")
        embedded_index("wrong-frame", source, other_project, refused, "raw-counts",
                       expected="Embedded matrix frame differs from the saved image frame")
        embedded_index("no-spatial-capability", source, project, refused, "raw-counts", provider=DENSE,
                       expected="does not support embedded positions")

        # A producer with >64 observations exercises the native page boundary.
        with h5py.File(source) as original:
            frame = original["attrs/qpx_coordinate_frame"].asstr()[()]
        paged = root / "coordinate-pages.loom"
        with h5py.File(paged, "w") as file:
            strings = h5py.string_dtype("utf-8")
            attrs = file.create_group("attrs")
            attrs.create_dataset("LOOM_SPEC_VERSION", data="3.0.0", dtype=strings)
            attrs.create_dataset("qpx_matrix_domain", data="raw-counts", dtype=strings)
            attrs.create_dataset("qpx_coordinate_frame", data=frame, dtype=strings)
            rows, cols = file.create_group("row_attrs"), file.create_group("col_attrs")
            rows.create_dataset("ID", data=["gene"], dtype=strings)
            rows.create_dataset("Name", data=["gene"], dtype=strings)
            cols.create_dataset("ID", data=[f"spot-{i}" for i in range(67)], dtype=strings)
            positions = np.column_stack((np.arange(67) / 4., np.arange(67) / 8.)).astype("<f8")
            positions[64, 0] = -0.
            cols.create_dataset("qpx_x", data=positions[:, 0], chunks=(16,), compression="gzip")
            cols.create_dataset("qpx_y", data=positions[:, 1])
            file.create_group("row_graphs")
            file.create_group("col_graphs")
            file.create_group("layers").create_dataset("qpx_stored", data=np.ones((1, 67), dtype="u1"))
            file.create_dataset("matrix", data=np.arange(67, dtype="<u8").reshape((1, 67)))
        qmx = root / "coordinate-pages.qmx"
        assert embedded_index("coordinate-pages", paged, project, qmx, "raw-counts")["entries"] == 67
        assert verify_qmx(qmx, paged, positions) == 67
        if named:
            names = [""] * 67
            names[1] = names[64] = "Shared μ spot"
            names[66] = "最後のスポット"
            with h5py.File(paged, "r+") as file:
                file["col_attrs"].create_dataset("Name", data=names, dtype=h5py.string_dtype("utf-8"))
            unnamed_qmx = root / "omit-names.qmx"
            embedded_index("omit-names", paged, project, unnamed_qmx, "raw-counts")
            with closing(sqlite3.connect(unnamed_qmx)) as db:
                assert db.execute("PRAGMA user_version").fetchone() == (5,)
            named_qmx = root / "named.qmx"
            report = embedded_index("named-index", paged, project, named_qmx, "raw-counts", observation_names=True)
            assert verify_qmx(named_qmx, paged, positions) == 67
            ids = [f"spot-{i}" for i in range(67)]
            with closing(sqlite3.connect(named_qmx)) as db:
                assert db.execute("PRAGMA user_version").fetchone() == (8,)
                assert db.execute("SELECT id,name FROM observations ORDER BY idx").fetchall() == list(zip(ids, names))
            shuffled = root / "shuffled-named.tsv"
            shuffled.write_text("observation_id\tx_px\ty_px\n" + "".join(
                f"{ids[i]}\t{positions[i, 0]}\t{positions[i, 1]}\n" for i in reversed(range(67))), encoding="utf-8")
            joined_qmx = root / "named-from-tsv.qmx"
            run("named-from-tsv", "matrix-project-index", PROVIDER, paged, shuffled, project, 1, joined_qmx,
                "--plugin-options-json", options("raw-counts", observation_names=True))
            assert verify_qmx(joined_qmx, paged, positions) == 67
            with closing(sqlite3.connect(joined_qmx)) as db:
                assert db.execute("SELECT id,name FROM observations ORDER BY idx").fetchall() == list(zip(ids, names))
            attached = root / "named-attached.qpx"
            joined = run("named-attach", "matrix-attach", project, 1, named_qmx, report["file_sha256"], attached)
            exported = root / "named-roundtrip.loom"
            run("named-roundtrip", "project-matrix-export", attached, 1, joined["association_id"], exported, WRITER)
            with h5py.File(paged) as original, h5py.File(exported) as file:
                assert list(file["col_attrs/Name"].asstr()[:]) == names
                assert list(file["col_attrs/ID"].asstr()[:]) == ids
                for key in ("matrix", "layers/qpx_stored", "col_attrs/qpx_x", "col_attrs/qpx_y"):
                    assert original[key][:].tobytes() == file[key][:].tobytes()
            tampered = root / "changed-name.qmx"
            shutil.copyfile(named_qmx, tampered)
            with closing(sqlite3.connect(tampered)) as db:
                db.execute("UPDATE observations SET name='changed' WHERE idx=64")
                db.commit()
            run("changed-name", "matrix-attach", project, 1, tampered, sha(tampered), root / "refused.qpx",
                expected="Named observation axis identity differs")
            with h5py.File(paged, "r+") as file:
                del file["col_attrs/Name"]
                file["col_attrs/Name"] = np.array([b"short"])
            embedded_index("short-name-axis", paged, project, refused, "raw-counts", expected="axis",
                           observation_names=True)
        with h5py.File(paged, "r+") as file:
            file["col_attrs/qpx_x"][64] = np.nan
        embedded_index("late-nonfinite", paged, project, refused, "raw-counts", expected="finite")
        with h5py.File(paged, "r+") as file:
            del file["col_attrs/qpx_y"]
            file["col_attrs/qpx_y"] = positions[:-1, 1]
        embedded_index("short-coordinate-axis", paged, project, refused, "raw-counts",
                       expected="coordinate axis differs")
        assert not refused.exists()

    entry, = json.loads(args.manifest.read_bytes())["plugins"]
    assert sha(args.manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "cli_sha256": sha(args.cli),
                      "module_sha256": entry["module"]["sha256"], "h5py": h5py.__version__}))


if __name__ == "__main__":
    main()
