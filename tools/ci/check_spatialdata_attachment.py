# SPDX-License-Identifier: AGPL-3.0-only
"""Replay exact SpatialData table-to-polygon attachment through the native CLI."""

import argparse
from contextlib import closing
import csv
from hashlib import file_digest, sha256
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess

from anndata import AnnData, read_zarr, settings
from anndata.io import write_elem
import numpy as np
import pandas as pd
from scipy import sparse
from spatialdata.models import TableModel
import zarr


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def check_polygon_cohorts(batch, root, saved, changed, association, expected):
    def run(label, *args, refusal=None):
        result = subprocess.run(list(map(str, (batch, *args, "--image", 1))), capture_output=True,
                                encoding="utf8", timeout=90)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        else:
            return json.loads(result.stdout)

    regions = {name: [row for row in expected if row["region"] == name] for name in ("outer", "inner")}
    groups = [{"id": name, "polygons": [row["object"] for row in reversed(rows)]} for name, rows in regions.items()]
    spec = {"schema": "qpx.expression-aggregation-spec/1", "kind": "regional-summary",
            "overlap": "reject", "polygon_cohorts": groups}
    specification = root / "polygon-cohorts.json"
    specification.write_text(json.dumps(spec), encoding="utf8")
    output = root / "polygon-summary.qpx"
    create = run("polygon-aggregate", "--aggregate-expression", saved, output,
                 "--matrix", association, "--spec", specification)
    verify = run("polygon-verify", "--verify-expression-aggregation", output, "--record", create["record"])
    assert verify["result_sha256"] == create["result_sha256"]
    summary = root / "polygon-summary.csv"
    run("polygon-export", "--export-expression-aggregation", output, summary, "--record", create["record"])
    with summary.open(encoding="utf8", newline="") as source:
        actual = {(row["cohort_id"], int(row["feature_index"])):
                  (int(row["sum"]), int(row["observations"]), row["membership_origin"]) for row in csv.DictReader(source)}
    assert actual == {(name, col): (sum(row["counts"][col] for row in rows), len(rows), "spatialdata-polygon-links/1")
                      for name, rows in regions.items() for col in range(2)}
    members = root / "polygon-members.csv"
    run("polygon-members", "--export-expression-aggregation", output, members, "--record", create["record"], "--members")
    with members.open(encoding="utf8", newline="") as source:
        assert [(int(row["observation_index"]), row["cohort_id"], row["observation_id"])
                for row in csv.DictReader(source)] == [
            (index, row["region"], row["observation"]) for index, row in enumerate(expected)]
    for label, project, groups, refusal in (
        ("stale", changed, groups, "Linked saved polygon is missing or its imported identity changed"),
        ("unlinked", saved, [{"id": "other", "polygons": [999]}], "no SpatialData expression link"),
        ("duplicate", saved, [{"id": "dup", "polygons": [expected[0]["object"]] * 2}], "Duplicate polygon"),
        ("overlap", saved, [{"id": name, "polygons": [expected[0]["object"]]} for name in regions], "Overlapping expression cohorts"),
    ):
        rejected_spec = root / f"polygon-{label}.json"
        rejected_spec.write_text(json.dumps({**spec, "polygon_cohorts": groups}), encoding="utf8")
        refused = root / f"polygon-{label}.qpx"
        run(f"polygon-{label}", "--aggregate-expression", project, refused,
            "--matrix", association, "--spec", rejected_spec, refusal=refusal)
        assert not refused.exists()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "matrix_manifest", "shape_manifest", "fixture", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--legacy-identical-fixture", type=lambda value: Path(value).resolve())
    parser.add_argument("--resave-table", action="store_true")
    parser.add_argument("--auto-shape-index", action="store_true")
    parser.add_argument("--batch", type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    root = args.output
    root.mkdir()
    store = root / "paired.zarr"
    shutil.copytree(args.fixture / "linked.zarr", store)
    project = args.fixture / "with-inner.qpx"
    project_hash = digest(project)
    expected = json.loads((args.fixture / "expected.json").read_bytes())
    text_ids = expected[0].get("instance_kind") == "string"
    options = dict(matrix="X", observation_ids="obs/_index", feature_ids="var/_index",
                   domain="counts", value_domain="raw-counts")
    if args.resave_table:
        tables = zarr.open_group(store / "tables", mode="r+")
        attrs = tables["expr"].attrs.asdict()
        table = read_zarr(store / "tables/expr")
        del tables["expr"]
        with settings.override(allow_write_nullable_strings=True):
            write_elem(tables, "expr", table)
        tables["expr"].attrs.update(attrs)
        assert tables["expr/obs/_index"].attrs["encoding-type"] == "nullable-string-array"

    def run(label, *command, plugins=True, refusal=None):
        manifests = ("--format-plugins", args.matrix_manifest, "--format-plugins", args.shape_manifest) if plugins else ()
        result = subprocess.run(list(map(str, (args.cli, *manifests, *command))), capture_output=True,
                                encoding="utf8", timeout=90)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
            return None
        return json.loads(result.stdout)

    def attach(label, paired=store, original=project, refusal=None, standalone=None, selected=options):
        qmx = standalone or root / f"{label}.qmx"
        saved = root / f"{label}.qpx"
        receipt = run(label, "spatialdata-table-attach", paired / "tables/expr", original, 1, qmx, saved,
                      "--plugin-options-json", json.dumps(selected), refusal=refusal)
        assert qmx.exists() == saved.exists() == (not refusal), (label, qmx, saved)
        return receipt, qmx, saved

    if args.legacy_identical_fixture:
        # Only outer was imported by a host that did not record the region
        # name. The selected table references inner alone, with the same ID.
        alias = root / "legacy-single-region.zarr"
        shutil.copytree(args.legacy_identical_fixture / "linked.zarr", alias)
        tables = zarr.open_group(alias / "tables", mode="r+")
        obs = pd.DataFrame({"region": pd.Categorical(["inner"]),
                            "instance": np.array([2**53], dtype="uint64")},
                           index=pd.Index(["cell-c"], dtype=object))
        var = pd.DataFrame(index=pd.Index(["gene-1", "gene-2"], dtype=object))
        table = TableModel.parse(AnnData(np.array([[3, 5]], dtype="uint64"), obs=obs, var=var),
                                 region="inner", region_key="region", instance_key="instance")
        del tables["expr"]
        write_elem(tables, "expr", table)
        tables["expr"].attrs.update({"spatialdata-encoding-type": "ngff:regions_table", "version": "0.2",
                                     "region": "inner", "region_key": "region", "instance_key": "instance"})
        attach("legacy-sibling-alias", paired=alias, original=args.legacy_identical_fixture / "with-outer.qpx",
               refusal="legacy shape provenance also matches a sibling region")

    attach("missing-layer", original=args.fixture / "with-outer.qpx", refusal="no saved polygon in region")
    clone = root / "invalid.zarr"
    shutil.copytree(store, clone)
    link = zarr.open_group(clone / "tables/expr", mode="r+")["obs/instance"]
    if isinstance(link, zarr.Group):
        codes = link["codes"]
        first_category = int(codes[0])
        codes[0] = codes[2]
        attach("duplicate", paired=clone, refusal="Duplicate SpatialData region and instance link")
        codes[0] = first_category
        link["categories"][first_category] = "unmatched" if text_ids else 12345
    else:
        link[0] = expected[2]["instance"] if text_ids else int(expected[2]["instance"])
        attach("duplicate", paired=clone, refusal="Duplicate SpatialData region and instance link")
        link[0] = "unmatched" if text_ids else 12345
    attach("wrong-instance", paired=clone, refusal="no saved polygon in region")
    if text_ids:
        cross_type = root / "cross-type.zarr"
        shutil.copytree(store, cross_type)
        write_elem(zarr.open_group(cross_type / "tables/expr", mode="r+")["obs"], "instance",
                   np.array([int(row["instance"]) for row in expected], dtype="uint64"))
        attach("cross-type-instance", paired=cross_type, refusal="no saved polygon in region")

    outer = store / "shapes/outer"
    duplicate_project = root / "ambiguous-source.qpx"
    shape_options = dict(geometry="geometry", coordinate_system="image")
    if not args.auto_shape_index:
        shape_options["id"] = "shape_id"
    run("duplicate-polygons", "annotations-import", "org.qupathxx.spatialdata-shapes", project, 1,
        outer / "shapes.parquet", duplicate_project, "--plugin-metadata-json", outer / "zarr.json",
        "--plugin-options-json", json.dumps(shape_options))
    attach("ambiguous", original=duplicate_project, refusal="matches multiple saved polygons")

    wrong_descriptor = root / "wrong-descriptor.zarr"
    shutil.copytree(store, wrong_descriptor)
    metadata = wrong_descriptor / "shapes/inner/zarr.json"
    metadata.write_bytes(metadata.read_bytes() + b"\n")
    attach("wrong-provenance", paired=wrong_descriptor, refusal="no saved polygon in region")
    attach("inside-source", standalone=store / "result.qmx", refusal="input")

    sparse_store = root / "sparse.zarr"
    shutil.copytree(store, sparse_store)
    sparse_group = zarr.open_group(sparse_store / "tables/expr", mode="r+")
    del sparse_group["X"]
    write_elem(sparse_group, "X", sparse.csr_matrix(np.array([row["counts"] for row in expected], dtype="uint64")))
    sparse_receipt, sparse_qmx, sparse_saved = attach("sparse", paired=sparse_store)
    with closing(sqlite3.connect(sparse_qmx.as_uri() + "?mode=ro", uri=True)) as db:
        assert {(r, c): int.from_bytes(v, "little") for r, c, v in db.execute("SELECT observation,feature,value FROM counts")} == {
            (r, c): value for r, row in enumerate(expected) for c, value in enumerate(row["counts"]) if value}
    assert len(run("sparse-links", "project-matrix-polygon-links", sparse_saved, 1, sparse_receipt["association_id"],
                   0, len(expected), plugins=False)["links"]) == len(expected)

    continuous_store = root / "continuous.zarr"
    shutil.copytree(store, continuous_store)
    continuous_group = zarr.open_group(continuous_store / "tables/expr", mode="r+")
    reals = np.array([[-0., 1.5], [3.25, -5.], [0., 2.75]], dtype="<f8")
    write_elem(continuous_group, "X", reals)
    _, continuous_qmx, _ = attach("continuous", paired=continuous_store,
                                  selected=dict(options, domain="continuous", value_domain="expression"))
    with closing(sqlite3.connect(continuous_qmx.as_uri() + "?mode=ro", uri=True)) as db:
        assert b"".join(v for v, in db.execute("SELECT value FROM counts ORDER BY observation,feature")) == reals.tobytes()

    shape_digests = {name: digest(store / "shapes" / name / "shapes.parquet") for name in ("outer", "inner")}
    attachment, standalone, saved = attach("saved")
    assert attachment["observations"] == len(expected) and attachment["owned"]
    assert attachment["file_sha256"] == digest(standalone)
    managed = root / ".qpx-expression" / (attachment["file_sha256"] + ".qmx")
    assert digest(managed) == attachment["file_sha256"]
    store.rename(root / "original-store-offline.zarr")
    standalone.rename(root / "standalone-offline.qmx")

    association = attachment["association_id"]
    links = []
    for first in (0, 2, 3):
        links += run(f"offline-page-{first}", "project-matrix-polygon-links", saved, 1, association, first, 2,
                     plugins=False)["links"]
    assert [(r["observation_id"], r["region"], r["instance"], r["object_id"], r["shape_sha256"]) for r in links] == [
        (r["observation"], r["region"], r["instance"], str(r["object"]), shape_digests[r["region"]]) for r in expected]
    assert [row["instance_kind"] for row in links] == [row.get("instance_kind", "integer") for row in expected]

    with closing(sqlite3.connect(managed.as_uri() + "?mode=ro", uri=True)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (9,)
        assert db.execute("SELECT name FROM sqlite_schema WHERE name='coordinates'").fetchone() is None
        values = [int.from_bytes(row[0], "little") for row in db.execute("SELECT value FROM counts ORDER BY observation,feature")]
        assert values == [count for row in expected for count in row["counts"]]
    projection = root / "offline-counts.csv"
    run("offline-counts", "project-matrix-export-csv", saved, 1, association, projection,
        "--feature", "gene-1", "--feature", "gene-2", plugins=False)
    with projection.open(encoding="utf8", newline="") as source:
        parsed = list(csv.reader(source))
    assert parsed[1:] == [[row["observation"], *map(str, row["counts"])] for row in expected], parsed
    changed = root / "changed-polygon.qpx"
    shutil.copyfile(saved, changed)
    with closing(sqlite3.connect(changed)) as db:
        db.execute("DELETE FROM object_properties WHERE image_id='1' AND object_id=?", (str(expected[0]["object"]),))
        db.commit()
    run("deleted-polygon-provenance", "project-matrix-polygon-links", changed, 1, association, 0, 2, plugins=False,
        refusal="Linked saved polygon is missing or its imported identity changed")
    if args.batch:
        check_polygon_cohorts(args.batch, root, saved, changed, association, expected)
    if shape_digests["inner"] == shape_digests["outer"]:
        renamed = root / "renamed-polygon-region.qpx"
        shutil.copyfile(saved, renamed)
        with closing(sqlite3.connect(renamed)) as db:
            object_id = str(expected[0]["object"])
            payload, = db.execute("SELECT payload FROM object_properties WHERE image_id='1' AND object_id=?",
                                  (object_id,)).fetchone()
            key = b"qpx.annotation-plugin.spatialdata_region" + (5).to_bytes(8, "little")
            assert payload.count(key + b"outer") == 1
            edited = payload[:-64].replace(key + b"outer", key + b"other")
            db.execute("UPDATE object_properties SET payload=? WHERE image_id='1' AND object_id=?",
                       (edited + sha256(edited).hexdigest().encode("ascii"), object_id))
            db.commit()
        run("renamed-polygon-region", "project-matrix-polygon-links", renamed, 1, association, 0, 2, plugins=False,
            refusal="Linked saved polygon is missing or its imported identity changed")
    with closing(sqlite3.connect(project.as_uri() + "?mode=ro", uri=True)) as before, closing(
            sqlite3.connect(saved.as_uri() + "?mode=ro", uri=True)) as after:
        for table in ("objects", "object_properties"):
            assert before.execute(f"SELECT * FROM {table} ORDER BY 1,2").fetchall() == after.execute(
                f"SELECT * FROM {table} ORDER BY 1,2").fetchall()
    assert digest(project) == project_hash
    print("SpatialData saved-project link, exact count and refusal checks passed")


if __name__ == "__main__":
    main()
