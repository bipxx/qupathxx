# SPDX-License-Identifier: AGPL-3.0-only
"""Generate a SpatialData linked table and verify its polygon import prerequisites."""

import argparse
from contextlib import closing
from hashlib import file_digest
import json
from pathlib import Path
import sqlite3
import subprocess

from anndata import AnnData
import geopandas as gpd
import numpy as np
import pandas as pd
from shapely.geometry import box
from spatialdata import SpatialData, read_zarr
from spatialdata.models import ShapesModel, TableModel
from spatialdata.transformations import Identity
import tifffile
import zarr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "manifest", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--identical-shapes", action="store_true")
    parser.add_argument("--categorical-instances", action="store_true")
    parser.add_argument("--string-instances", action="store_true")
    parser.add_argument("--auto-shape-index", action="store_true")
    parser.add_argument("--verify-region-provenance", action="store_true")
    args = parser.parse_args()
    root = args.output
    root.mkdir()

    def run(label, *command):
        result = subprocess.run(list(map(str, (args.cli, "--format-plugins", args.manifest, *command))),
                                capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        result.check_returncode()
        return json.loads(result.stdout) if result.stdout.startswith("{") else None

    # Two regions reuse the same source ID. The first region also contains two
    # adjacent UInt64 values that alias if converted to binary64.
    shared_id, adjacent_id = ("001", "1") if args.string_instances else (2**53, 2**53 + 1)
    instance_dtype = object if args.string_instances else "uint64"
    shapes = {
        "outer": [(shared_id, box(1, 2, 9, 10)), (adjacent_id, box(12, 2, 20, 10))],
        "inner": [(shared_id, box(23, 2, 27, 7))],
    }
    if args.identical_shapes:
        shapes["inner"] = shapes["outer"]
    index_name = None if args.auto_shape_index and args.string_instances else "shape_id"
    spatial_shapes = {
        name: ShapesModel.parse(
            gpd.GeoDataFrame(geometry=[geom for _, geom in rows],
                             index=pd.Index([source_id for source_id, _ in rows], dtype=instance_dtype, name=index_name)),
            transformations={"image": Identity()},
        ) for name, rows in shapes.items()
    }
    row_ids = pd.Index(["cell-b", "cell-c", "cell-a"], dtype=object)
    region_names = ["outer", "inner", "outer"]
    instance_ids = [adjacent_id, shared_id, shared_id]
    obs = pd.DataFrame({"region": pd.Categorical(region_names, categories=["inner", "outer"]),
                        "instance": np.array(instance_ids, dtype=instance_dtype)}, index=row_ids)
    if args.categorical_instances:
        obs["instance"] = pd.Categorical(obs["instance"], categories=np.array([shared_id, adjacent_id], dtype=instance_dtype), ordered=True)
    counts = np.array([[1, 0], [3, 5], [7, 2**53 + 3]], dtype="uint64")
    var = pd.DataFrame(index=pd.Index(["gene-1", "gene-2"], dtype=object))
    table = TableModel.parse(AnnData(counts, obs=obs, var=var), region=["outer", "inner"],
                             region_key="region", instance_key="instance")
    store = root / "linked.zarr"
    SpatialData(shapes=spatial_shapes, tables={"expr": table}).write(store)
    if args.identical_shapes:
        for member in ("shapes.parquet", "zarr.json"):
            assert (store / "shapes/inner" / member).read_bytes() == (store / "shapes/outer" / member).read_bytes()

    reopened = read_zarr(store)
    actual = reopened.tables["expr"]
    assert actual.obs_names.tolist() == row_ids.tolist()
    assert actual.obs["region"].tolist() == region_names
    assert actual.obs["region"].cat.categories.tolist() == ["inner", "outer"]
    assert actual.obs["instance"].tolist() == instance_ids
    if args.categorical_instances:
        if not args.string_instances:
            assert actual.obs["instance"].cat.categories.dtype == np.dtype("uint64")
        physical = json.loads((store / "tables/expr/obs/instance/zarr.json").read_bytes())
        assert physical["attributes"]["encoding-type"] == "categorical"
    elif not args.string_instances:
        assert actual.obs["instance"].dtype == np.dtype("uint64")
    assert actual.var_names.tolist() == var.index.tolist()
    assert actual.X.dtype == counts.dtype
    np.testing.assert_array_equal(actual.X, counts)
    element = zarr.open_group(store / "tables" / "expr", mode="r")
    attrs = element.attrs.asdict()
    assert element.metadata.zarr_format == 3 and attrs["version"] == "0.2"
    assert attrs["spatialdata-encoding-type"] == "ngff:regions_table"
    assert (attrs["region"], attrs["region_key"], attrs["instance_key"]) == (["outer", "inner"], "region", "instance")

    image = root / "image.tif"
    tifffile.imwrite(image, np.zeros((16, 32), dtype="uint8"), photometric="minisblack")
    project = root / "base.qpx"
    run("project-create", "project-create", image, project, "--reader", "tiff")
    objects = {}
    source_digests = {}
    for name, rows in shapes.items():
        assert reopened.shapes[name].index.tolist() == [source_id for source_id, _ in rows]
        assert reopened.shapes[name].geometry.to_wkb().tolist() == [geom.wkb for _, geom in rows]
        directory = store / "shapes" / name
        with (directory / "shapes.parquet").open("rb") as source:
            source_digests[name] = file_digest(source, "sha256").hexdigest()
        saved = root / f"with-{name}.qpx"
        options = {"geometry": "geometry", "coordinate_system": "image"}
        if not args.auto_shape_index:
            options["id"] = index_name
        imported = run(f"import-{name}", "annotations-import", "org.qupathxx.spatialdata-shapes", project, 1,
                       directory / "shapes.parquet", saved, "--plugin-metadata-json", directory / "zarr.json",
                       "--plugin-options-json", json.dumps(options))
        assert [item["source_id"] for item in imported["objects"]] == [str(source_id) for source_id, _ in rows]
        for item in imported["objects"]:
            objects[(name, item["source_id"])] = item["object_id"]
        project = saved
    assert len(set(objects.values())) == sum(map(len, shapes.values()))
    with closing(sqlite3.connect(project.as_uri() + "?mode=ro", uri=True)) as db:
        saved_properties = dict(db.execute("SELECT object_id, payload FROM object_properties WHERE image_id = '1'"))
    for (region, instance), object_id in objects.items():
        properties = saved_properties[str(object_id)]
        assert str(instance).encode("ascii") in properties
        assert source_digests[region].encode("ascii") in properties
        if args.verify_region_provenance:
            encoded = region.encode("utf8")
            assert b"qpx.annotation-plugin.spatialdata_region" + len(encoded).to_bytes(8, "little") + encoded in properties

    expected = [{"observation": obs_id, "region": region, "instance": str(instance),
                 "object": objects[(region, str(instance))], "counts": list(map(int, row)),
                 "instance_kind": "string" if args.string_instances else "integer"}
                for obs_id, region, instance, row in zip(row_ids, region_names, instance_ids, counts, strict=True)]
    (root / "expected.json").write_text(json.dumps(expected, indent=2) + "\n", encoding="utf8")
    print("SpatialData producer readback and native polygon import passed")


if __name__ == "__main__":
    main()
