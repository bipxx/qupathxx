# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise an actual SpatialData-produced shape element through native import."""

import argparse
from contextlib import closing
from hashlib import file_digest
from importlib.metadata import version
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess

from check_imagej_roi import qro
import geopandas as gpd
import numpy as np
import pandas as pd
import pyarrow.parquet as pq
from shapely.affinity import affine_transform
from shapely.geometry import MultiPolygon, Polygon
from spatialdata import SpatialData
from spatialdata.models import Image2DModel, Labels2DModel, ShapesModel
from spatialdata.transformations import Affine, Identity, Scale, Translation
import tifffile


PROVIDER = "org.qupathxx.spatialdata-shapes"


def sha(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def qro_polygon(shape):
    parts = shape.geoms if isinstance(shape, MultiPolygon) else [shape]
    polygon = [(list(part.exterior.coords)[:-1], [list(hole.coords)[:-1] for hole in part.interiors]) for part in parts]
    return bytes.fromhex(qro(3 if len(parts) > 1 else 2, polygon))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "manifest", "legacy_manifest", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    root = args.output
    root.mkdir()
    prefix = [args.cli, "--format-plugins", args.manifest, "--format-plugins", args.legacy_manifest]
    checks = {}

    def run(label, *command, refusal=None):
        result = subprocess.run(list(map(str, [*prefix, *command])), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    geom = [Polygon([(-2, -1), (5, -1), (5, 4), (-2, 4)], holes=[[(0, 0), (1, 0), (1, 1), (0, 1)]]),
            MultiPolygon([Polygon([(7, 5), (10, 5), (10, 8), (7, 8)]),
                          Polygon([(12, 6), (13, 6), (13, 8), (12, 8)])])]
    ids = [9007199254740993, 9007199254740995]
    matrix = np.array([[0, 2, 28], [1, 0, 12], [0, 0, 1]])
    reverse = [1, 0, 2]
    frame = gpd.GeoDataFrame(geometry=geom, index=pd.Index(ids, dtype="uint64", name="region_id"))
    shapes = ShapesModel.parse(frame, transformations={
        "image": Affine(matrix, input_axes=("x", "y"), output_axes=("x", "y")),
        "reordered": Affine(matrix[reverse, :][:, reverse], input_axes=("y", "x"), output_axes=("y", "x")),
        "original": Identity(),
    })
    store = root / "regions.zarr"
    SpatialData(shapes={"rois": shapes}).write(store)
    element = store / "shapes" / "rois"
    parquet, metadata = element / "shapes.parquet", element / "zarr.json"
    original = json.loads(metadata.read_bytes())
    assert original["attributes"]["spatialdata_attrs"]["version"] == "0.3"
    written = gpd.read_parquet(parquet)
    assert written.index.tolist() == ids and written.crs is None
    assert [part.wkb for part in written.geometry] == [part.wkb for part in geom]

    image, base = root / "image.tif", root / "base.qpx"
    tifffile.imwrite(image, np.zeros((48, 72), np.uint8), photometric="minisblack")
    run("project", "project-create", image, base, "--reader", "tiff")
    known = {path: sha(path) for path in (parquet, metadata, image, base)}
    catalog = run("catalogue", "catalog")
    providers = {record["provider_id"]: record for record in catalog["providers"]}
    assert not catalog["diagnostics"] and providers[PROVIDER]["abi"] == 3
    options = {"geometry": "geometry", "id": "region_id"}

    def command(name, sidecar, output, source=parquet):
        return ("annotations-import", PROVIDER, base, 1, source, output,
                "--plugin-options-json", json.dumps({**options, "coordinate_system": name}),
                "--plugin-metadata-json", sidecar)

    expected = [qro_polygon(affine_transform(part, [0, 2, 1, 0, 28, 12])) for part in geom]
    for name in ("image", "reordered"):
        output = root / f"{name}.qpx"
        result = run(f"import-{name}", *command(name, metadata, output))
        assert [row["source_id"] for row in result["objects"]] == list(map(str, ids))
        receipt = result["receipt"]
        assert receipt["source_sha256"] == known[parquet]
        recorded = json.loads(receipt["options"])
        assert recorded["companion_sha256"] == known[metadata]
        assert recorded["coordinate_system"] == name
        with closing(sqlite3.connect(output.as_uri()+"?mode=ro", uri=True)) as db:
            assert [row[0] for row in db.execute("SELECT geometry FROM objects ORDER BY CAST(id AS INTEGER)")] == expected
            assert all(known[metadata].encode("ascii") in row[0] for row in db.execute("SELECT payload FROM object_properties"))

    refused = root / "refused.qpx"
    output = root / "automatic-companion.qpx"
    detected = run("automatic-companion", *command("image", metadata, output)[:-2])
    explicit = json.loads((root / "import-image.log").read_bytes())
    assert detected["receipt"] == explicit["receipt"]
    assert detected["preview_sha256"] == explicit["preview_sha256"]
    assert detected["objects"] == explicit["objects"]
    with closing(sqlite3.connect(output.as_uri()+"?mode=ro", uri=True)) as db:
        assert [row[0] for row in db.execute("SELECT geometry FROM objects ORDER BY CAST(id AS INTEGER)")] == expected

    companion = root / "companion-guard"
    companion.mkdir()
    paired_source, paired_metadata = companion / "shapes.parquet", companion / "zarr.json"
    shutil.copyfile(parquet, paired_source)
    automatic = command("image", paired_metadata, refused, paired_source)[:-2]
    run("automatic-companion-missing", *automatic, refusal="zarr.json")
    assert not refused.exists()
    os.link(paired_source, paired_metadata)
    run("automatic-companion-data-alias", *automatic, refusal="metadata and data must be separate files")
    assert not refused.exists()

    run("absent-system", *command("unregistered", metadata, refused), refusal="coordinate system is absent")
    run("nonsibling", *command("image", store / "zarr.json", refused), refusal="must be a sibling")
    altered = root / "altered"
    altered.mkdir()
    source = altered / "shapes.parquet"
    shutil.copyfile(parquet, source)
    sidecar = altered / "zarr.json"
    for label, edit, reason in (
        ("axes", lambda row: row["output"]["axes"][0].update(name="z"), "must name x and y"),
        ("singular", lambda row: row.update(affine=[[1, 0, 0], [1, 0, 0]]), "must be invertible"),
        ("geographic", lambda row: row["output"]["axes"][0].update(unit="degree"), "unit-valued space"),
    ):
        changed = json.loads(metadata.read_bytes())
        edit(changed["attributes"]["coordinateTransformations"][0])
        sidecar.write_text(json.dumps(changed), encoding="utf8")
        run(label, *command("image", sidecar, refused, source), refusal=reason)
    sidecar.write_text('{"node_type":"group","node_type":"array"}', encoding="utf8")
    run("duplicate-json", *command("image", sidecar, refused, source), refusal="duplicate JSON member")

    # The regular GeoParquet provider keeps its signed-source and CRS rules.
    run("ordinary-refuses-unregistered", "annotations-import", "org.qupathxx.geoparquet", base, 1, parquet, refused,
        "--plugin-options-json", json.dumps({**options, "coordinate_space": "image-pixels"}), refusal="Invalid GeoParquet XY bbox")
    plain = root / "plain.parquet"
    gpd.GeoDataFrame(geometry=[affine_transform(geom[0], [0, 2, 1, 0, 28, 12])], index=written.index[:1]).to_parquet(plain)
    normal = run("ordinary-replay", "annotations-import", "org.qupathxx.geoparquet", base, 1, plain, root / "plain.qpx",
                 "--plugin-options-json", json.dumps({**options, "coordinate_space": "image-pixels"}))
    assert normal["objects"][0]["source_id"] == str(ids[0])
    projected, projected_project = root / "projected.parquet", root / "projected.qpx"
    written.set_crs("EPSG:3857").to_parquet(projected)
    projected_options = {**options, "coordinate_space": "projected-xy", "source_crs": "EPSG:3857",
                         "source_to_pixels": [0, 2, 28, 1, 0, 12]}
    run("projected-replay", "annotations-import", "org.qupathxx.geoparquet", base, 1, projected, projected_project,
        "--plugin-options-json", json.dumps(projected_options))
    with closing(sqlite3.connect(projected_project.as_uri()+"?mode=ro", uri=True)) as db:
        assert [row[0] for row in db.execute("SELECT geometry FROM objects ORDER BY CAST(id AS INTEGER)")] == expected
    check_range_and_raster(root, base, geom, run)
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert all(sha(path) == digest for path, digest in known.items())
    print(json.dumps({"checks": checks, "producer": version("spatialdata"), "geopandas": version("geopandas"),
                      "module_sha256": providers[PROVIDER]["module_sha256"], "cli_sha256": sha(args.cli),
                      "shape_sha256": known[parquet], "shape_metadata_sha256": known[metadata]}, indent=2))


def check_range_and_raster(root, base, geom, run):
    image_affine = np.array([[2, 0, 4], [0, -4, 40], [0, 0, 1]])
    raster = Image2DModel.parse(np.zeros((1, 48, 72), np.uint8), dims=("c", "y", "x"),
                                transformations={"world": Affine(image_affine, ("x", "y"), ("x", "y"))})
    negative = -(2**63)
    indices = {"default": pd.RangeIndex(2), "descending": pd.RangeIndex(negative+7, negative+1, -3)}
    elements = {}
    for name, index in indices.items():
        frame = gpd.GeoDataFrame(geometry=geom, index=index)
        elements[name] = ShapesModel.parse(frame, transformations={
            "world": Translation([6, 8], axes=("x", "y")),
            "scaled": Scale([2, 4], axes=("x", "y")),
        })
    identity = Polygon([(-0., 2.), (4., 2.), (4., 7.), (-0., 7.)])
    elements["identity"] = ShapesModel.parse(gpd.GeoDataFrame(geometry=[identity]), transformations={"world": Identity()})
    store = root / "raster.zarr"
    scaled_raster = Image2DModel.parse(np.zeros((1, 48, 72), np.uint8), dims=("c", "y", "x"),
                                       transformations={"world": Scale([2, 4], axes=("x", "y"))})
    labels = Labels2DModel.parse(np.zeros((48, 72), np.uint32), dims=("y", "x"),
                                transformations={"world": Affine(image_affine, ("x", "y"), ("x", "y"))})
    SpatialData(shapes=elements, images={"sample": raster, "scaled": scaled_raster}, labels={"cells": labels}).write(store)

    # Read the actual producer's raster affine and supply its known XY map.
    record = json.loads((store / "images/sample/zarr.json").read_bytes())
    transform, = record["attributes"]["ome"]["multiscales"][0]["coordinateTransformations"]
    source_axes = [axis["name"] for axis in transform["input"]["axes"]]
    target_axes = [axis["name"] for axis in transform["output"]["axes"]]
    matrix = transform["affine"]
    registered = [matrix[target_axes.index(axis)][col]
                  for axis in ("x", "y") for col in (source_axes.index("x"), source_axes.index("y"), -1)]
    assert registered == [2, 0, 4, 0, -4, 40]
    expected = [qro_polygon(affine_transform(part, [.5, 0, 0, -.25, 1, 8])) for part in geom]

    def command(folder, output, system="world", image=registered, raster=None, project=base):
        options = {"geometry": "geometry", "coordinate_system": system}
        if image is not None:
            options["image_to_coordinate_system"] = image
        result = ("annotations-import", PROVIDER, project, 1, folder / "shapes.parquet", output,
                  "--plugin-options-json", json.dumps(options), "--plugin-metadata-json", folder / "zarr.json")
        return result if raster is None else (*result, "--spatialdata-image-metadata", raster)

    for name, index in indices.items():
        folder = store / "shapes" / name
        source = folder / "shapes.parquet"
        assert gpd.read_parquet(source).index.tolist() == index.tolist()
        output = root / f"range-{name}.qpx"
        result = run(f"range-{name}", *command(folder, output))
        assert [row["source_id"] for row in result["objects"]] == list(map(str, index.tolist()))
        assert json.loads(result["receipt"]["options"])["image_to_coordinate_system"] == registered
        with closing(sqlite3.connect(output.as_uri()+"?mode=ro", uri=True)) as db:
            assert [row[0] for row in db.execute("SELECT geometry FROM objects ORDER BY CAST(id AS INTEGER)")] == expected
            assert all(b"pandas-range" in row[0] for row in db.execute("SELECT payload FROM object_properties"))

    identity_output = root / "identity.qpx"
    run("identity-bits", *command(store / "shapes/identity", identity_output, image=[1, 0, 0, 0, 1, 0]))
    with closing(sqlite3.connect(identity_output.as_uri()+"?mode=ro", uri=True)) as db:
        assert db.execute("SELECT geometry FROM objects").fetchone()[0] == qro_polygon(identity)

    grouped = root / "multiple-groups"
    grouped.mkdir()
    descending = store / "shapes/descending"
    shutil.copyfile(descending / "zarr.json", grouped / "zarr.json")
    pq.write_table(pq.read_table(descending / "shapes.parquet"), grouped / "shapes.parquet", row_group_size=1)
    grouped_result = run("range-multiple-groups", *command(grouped, root / "grouped.qpx"))
    assert [row["source_id"] for row in grouped_result["objects"]] == list(map(str, indices["descending"].tolist()))

    folder = store / "shapes/default"
    scale_out = root / "shape-scale.qpx"
    run("shape-scale", *command(folder, scale_out, "scaled", [2, 0, -16, 0, 4, -32]))
    with closing(sqlite3.connect(scale_out.as_uri()+"?mode=ro", uri=True)) as db:
        scaled = [qro_polygon(affine_transform(part, [1, 0, 0, 1, 8, 8])) for part in geom]
        assert [row[0] for row in db.execute("SELECT geometry FROM objects ORDER BY CAST(id AS INTEGER)")] == scaled

    refused = root / "range-refused.qpx"
    run("singular-image-affine", *command(folder, refused, image=[1, 0, 0, 1, 0, 0]), refusal="must be invertible")
    invalid = root / "invalid-index"
    invalid.mkdir()
    shutil.copyfile(folder / "zarr.json", invalid / "zarr.json")
    table = pq.read_table(folder / "shapes.parquet")
    footer = dict(table.schema.metadata)
    for label, key, value, message in (
        ("zero-step", "step", 0, "invalid step"),
        ("wrong-length", "stop", 42, "length differs from the Parquet row count"),
        ("inexact-integer", "start", 0.5, "signed 64-bit integers"),
    ):
        pandas = json.loads(footer[b"pandas"])
        pandas["index_columns"][0][key] = value
        pq.write_table(table.replace_schema_metadata({**footer, b"pandas": json.dumps(pandas).encode("ascii")}),
                       invalid / "shapes.parquet")
        run(label, *command(invalid, refused), refusal=message)
    pq.write_table(table.replace_schema_metadata({k: v for k, v in footer.items() if k != b"pandas"}),
                   invalid / "shapes.parquet")
    run("missing-range", *command(invalid, refused), refusal="Missing or oversized SpatialData pandas index metadata")
    for label, columns, message in (
        ("empty-index", [], "exactly one declared pandas index"),
        ("multiple-indices", ["one", "two"], "exactly one declared pandas index"),
        ("invalid-index-kind", [42], "Expected JSON object"),
        ("missing-index-column", ["missing"], "Selected Parquet column is missing"),
    ):
        pandas = json.loads(footer[b"pandas"])
        pandas["index_columns"] = columns
        pq.write_table(table.replace_schema_metadata({**footer, b"pandas": json.dumps(pandas).encode("ascii")}),
                       invalid / "shapes.parquet")
        run(label, *command(invalid, refused), refusal=message)
    assert not refused.exists()
    check_raster_metadata(root, store, folder, geom, expected, command, run)


def check_raster_metadata(root, store, shapes, geom, expected, command, run):
    affine_group = store / "images/sample/zarr.json"
    scale_group = store / "images/scaled/zarr.json"
    label_group = store / "labels/cells/zarr.json"
    scaled = [qro_polygon(affine_transform(part, [.5, 0, 0, .25, 3, 2])) for part in geom]
    for label, group, wanted in (("affine", affine_group, expected), ("scale", scale_group, scaled),
                                 ("label", label_group, expected)):
        array = group.parent / "s0/zarr.json"
        before = (sha(group), sha(array))
        output = root / f"paired-{label}.qpx"
        result = run(f"raster-metadata-{label}", *command(shapes, output, image=None, raster=group))
        recorded = json.loads(result["receipt"]["options"])["image_raster"]
        assert (recorded["group_sha256"], recorded["level_zero_sha256"]) == before
        assert [row["source_id"] for row in result["objects"]] == ["0", "1"]
        with closing(sqlite3.connect(output.as_uri()+"?mode=ro", uri=True)) as db:
            assert [row[0] for row in db.execute("SELECT geometry FROM objects ORDER BY CAST(id AS INTEGER)")] == wanted
            assert all(all(digest.encode("ascii") in row[0] for digest in before)
                       for row in db.execute("SELECT payload FROM object_properties"))
        assert (sha(group), sha(array)) == before

    refused = root / "raster-refused.qpx"
    run("raster-metadata-conflict", *command(shapes, refused, raster=affine_group),
        refusal="Select the SpatialData raster metadata or an explicit image affine")
    run("raster-missing-transform", *command(shapes, refused, system="scaled", image=None, raster=affine_group),
        refusal="coordinate system is absent")
    outside = root / "elsewhere/images/sample/zarr.json"
    outside.parent.mkdir(parents=True)
    shutil.copyfile(affine_group, outside)
    run("raster-cross-store", *command(shapes, refused, image=None, raster=outside), refusal="same local store")

    invalid_label = store / "labels/invalid/zarr.json"
    invalid_array = invalid_label.parent / "s0/zarr.json"
    invalid_array.parent.mkdir(parents=True)
    shutil.copyfile(label_group, invalid_label)
    label_array = json.loads((label_group.parent / "s0/zarr.json").read_bytes())
    assert label_array["dimension_names"] == ["y", "x"]
    invalid_array.write_text(json.dumps({**label_array, "dimension_names": ["x", "y"]}), encoding="utf8")
    run("label-axis-mismatch", *command(shapes, refused, image=None, raster=invalid_label), refusal="matching YX")
    invalid_array.write_text(json.dumps({**label_array, "shape": [48, 71]}), encoding="utf8")
    run("label-dimensions", *command(shapes, refused, image=None, raster=invalid_label), refusal="dimensions differ")
    shutil.copyfile(affine_group, invalid_label)
    run("label-family-mismatch", *command(shapes, refused, image=None, raster=invalid_label), refusal="element family")

    changed_group = store / "images/test/zarr.json"
    changed_array = changed_group.parent / "s0/zarr.json"
    changed_array.parent.mkdir(parents=True)
    shutil.copyfile(affine_group, changed_group)
    array = json.loads((affine_group.parent / "s0/zarr.json").read_bytes())
    wrong_size = {**array, "shape": [1, 48, 71]}
    changed_array.write_text(json.dumps(wrong_size), encoding="utf8")
    run("raster-dimensions", *command(shapes, refused, image=None, raster=changed_group), refusal="dimensions differ")
    changed_array.write_text(json.dumps({**array, "dimension_names": ["c", "x", "y"]}), encoding="utf8")
    run("raster-axis-mismatch", *command(shapes, refused, image=None, raster=changed_group), refusal="matching CYX")
    changed_array.write_text(json.dumps(array), encoding="utf8")

    original_group = json.loads(affine_group.read_bytes())
    scene = original_group["attributes"]["ome"]["multiscales"][0]
    scene["datasets"][0]["coordinateTransformations"][1]["translation"] = [0, 1, 0]
    changed_group.write_text(json.dumps(original_group), encoding="utf8")
    run("raster-shifted-base", *command(shapes, refused, image=None, raster=changed_group), refusal="must be in raster pixel coordinates")
    scene["datasets"][0]["coordinateTransformations"][1]["translation"] = [0, 0, 0]
    transform, = scene["coordinateTransformations"]
    in_names = [axis["name"] for axis in transform["input"]["axes"]]
    out_names = [axis["name"] for axis in transform["output"]["axes"]]
    transform["affine"][out_names.index("x")][in_names.index("c")] = 1
    changed_group.write_text(json.dumps(original_group), encoding="utf8")
    run("raster-channel-coupling", *command(shapes, refused, image=None, raster=changed_group), refusal="must preserve channels")
    assert not refused.exists()


if __name__ == "__main__":
    main()
