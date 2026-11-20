# SPDX-License-Identifier: AGPL-3.0-only
"""Replay the paired SpatialData matrix through the native AnnData provider."""

import argparse
from contextlib import closing
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess

from anndata import read_zarr, settings
from anndata.io import write_elem
import numpy as np
import pandas as pd
from scipy import sparse
import zarr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "manifest", "fixture", "legacy_manifest", "legacy_fixtures", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    table = args.fixture / "linked.zarr/tables/expr"
    project = args.fixture / "with-inner.qpx"
    expected = json.loads((args.fixture / "expected.json").read_bytes())
    positions = args.output / "decoder-test-positions.tsv"
    positions.write_text("observation_id\tx_px\ty_px\n" + "".join(
        f"{row['observation']}\t{index}\t0\n" for index, row in enumerate(expected)), encoding="utf8")
    options = dict(matrix="X", observation_ids="obs/_index", feature_ids="var/_index",
                   domain="counts", value_domain="raw-counts")

    def index(label, source, metadata="zarr.json", coordinates=positions, selected=options,
              manifest=args.manifest, refusal=None):
        qmx = args.output / f"{label}.qmx"
        command = [args.cli, "--format-plugins", manifest, "matrix-project-store-index", "org.qupathxx.anndata-zarr",
                   source, metadata, coordinates, project, 1, qmx, "--plugin-options-json", json.dumps(selected)]
        completed = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=90)
        log = completed.stdout + completed.stderr
        (args.output / f"{label}.log").write_text(log, encoding="utf8")
        assert completed.returncode == (2 if refusal else 0), (label, log)
        if refusal:
            assert refusal in log and not qmx.exists(), (label, log)
            return None
        assert qmx.is_file()
        return qmx

    def catalog_and_values(qmx):
        with closing(sqlite3.connect(qmx.as_uri() + "?mode=ro", uri=True)) as db:
            return ([row[0] for row in db.execute("SELECT id FROM observations ORDER BY idx")],
                    list(db.execute("SELECT id, name, type FROM features ORDER BY idx")),
                    {(row, column): int.from_bytes(value, "little") for row, column, value in db.execute(
                        "SELECT observation, feature, value FROM counts")})

    expected_ids = [row["observation"] for row in expected]
    expected_counts = {(row, column): value for row, item in enumerate(expected)
                       for column, value in enumerate(item["counts"])}
    reference = catalog_and_values(index("producer-default", table))
    assert reference[0] == expected_ids and [row[0] for row in reference[1]] == ["gene-1", "gene-2"]
    assert reference[2] == expected_counts

    resumed = read_zarr(table)
    consolidated = args.output / "producer-consolidated.zarr"
    with settings.override(zarr_write_format=3, allow_write_nullable_strings=True):
        resumed.write_zarr(consolidated)
    root_metadata = consolidated / "zarr.json"
    original_root = root_metadata.read_bytes()
    assert json.loads(original_root)["consolidated_metadata"]["kind"] == "inline"
    consolidated_result = catalog_and_values(index("consolidated-default", consolidated))
    assert consolidated_result == reference

    for label, mutate, reason in (
        ("root-stale-dtype", lambda group: group["metadata"]["X"].update(data_type="int64"),
         "disagrees with physical member"),
        ("root-missing-selected", lambda group: group["metadata"].pop("obs/_index/mask"),
         "absent from Zarr3 inline consolidated metadata"),
        ("root-invalid-envelope", lambda group: group.update(must_understand=True),
         "Unsupported Zarr3 inline consolidated metadata envelope"),
    ):
        metadata = json.loads(original_root)
        mutate(metadata["consolidated_metadata"])
        root_metadata.write_text(json.dumps(metadata), encoding="utf8")
        index(label, consolidated, refusal=reason)
    root_metadata.write_bytes(original_root)
    physical = consolidated / "X/zarr.json"
    held = args.output / "held-matrix-metadata.json"
    physical.rename(held)
    index("missing-physical-metadata", consolidated, refusal="Cannot lease ordinary Zarr member")
    held.rename(physical)

    zarr.consolidate_metadata(consolidated / "obs")
    assert catalog_and_values(index("consolidated-nested", consolidated)) == consolidated_result
    nested_path = consolidated / "obs/zarr.json"
    nested = json.loads(nested_path.read_bytes())
    nested["consolidated_metadata"]["metadata"]["_index/mask"]["fill_value"] = True
    nested_path.write_text(json.dumps(nested), encoding="utf8")
    index("nested-stale-fill", consolidated, refusal="disagrees with physical member")

    resumed.var["feature_name"] = pd.array(["Marker β", pd.NA], dtype="string")
    nullable_options = dict(options, feature_names="var/feature_name")
    for version, primary in ((2, ".zattrs"), (3, "zarr.json")):
        labelled = args.output / f"producer-categorical-v{version}.zarr"
        with settings.override(zarr_write_format=version, allow_write_nullable_strings=True):
            resumed.copy().write_zarr(labelled)
        label_group = zarr.open_group(labelled, mode="r+")["var/feature_name"]
        assert label_group.attrs["encoding-type"] == "categorical"
        observations, features, values = catalog_and_values(index(f"categorical-labels-v{version}", labelled,
                                                                 primary, selected=nullable_options))
        assert observations == expected_ids and values == expected_counts
        assert features == [("gene-1", "Marker β", "feature"), ("gene-2", "gene-2", "feature")]
        if version == 2:
            metadata = labelled / ".zmetadata"
            original = metadata.read_bytes()
            changed = json.loads(original)
            changed["metadata"]["var/.zgroup"]["zarr_format"] = 3
            metadata.write_text(json.dumps(changed), encoding="utf8")
            index("categorical-stale-v2-group", labelled, primary, selected=nullable_options,
                  refusal="Selected consolidated metadata disagrees with physical member")
            metadata.write_bytes(original)
        label_group["codes"][0] = 1
        index(f"categorical-overflow-v{version}", labelled, primary, selected=nullable_options,
              refusal="categorical label code is outside its categories")
        label_group["codes"][0] = -2
        index(f"categorical-negative-v{version}", labelled, primary, selected=nullable_options,
              refusal="categorical label code is below -1")

        source = args.output / f"resaved-v{version}.zarr"
        group = zarr.open_group(source, mode="w", zarr_format=version)
        with settings.override(allow_write_nullable_strings=True):
            write_elem(group, "expr", resumed)
        data = group["expr"]
        assert data["obs/_index"].attrs["encoding-type"] == "nullable-string-array"
        assert data["var/_index"].attrs["encoding-type"] == "nullable-string-array"
        assert data["var/feature_name"].attrs["encoding-type"] == "nullable-string-array"
        observations, features, values = catalog_and_values(index(f"nullable-v{version}", source / "expr", primary,
                                                                 selected=nullable_options))
        assert observations == expected_ids and values == expected_counts
        assert features == [("gene-1", "Marker β", "feature"), ("gene-2", "gene-2", "feature")]
        with settings.override(allow_write_nullable_strings=True):
            write_elem(data["var"], "feature_name", pd.array([pd.NA, pd.NA], dtype="string"))
        observations, features, values = catalog_and_values(index(f"all-labels-missing-v{version}", source / "expr", primary,
                                                                 selected=nullable_options))
        assert observations == expected_ids and features == reference[1] and values == expected_counts
        data["obs/_index/mask"][1] = True
        index(f"missing-id-v{version}", source / "expr", primary, selected=nullable_options,
              refusal="required string identifier is missing")
        data["obs/_index/mask"][1] = False
        write_elem(data["var/_index"], "mask", np.array([False], dtype="bool"))
        index(f"wrong-shape-v{version}", source / "expr", primary, selected=nullable_options,
              refusal="mask must be boolean with matching shape")

    source = args.output / "resaved-v2.zarr/expr"
    data = zarr.open_group(source, mode="r+")
    write_elem(data["var/_index"], "mask", np.zeros(2, dtype="bool"))
    mask = source / "obs/_index/mask"
    metadata = mask / ".zarray"
    desc = json.loads(metadata.read_bytes())
    desc.update(compressor=None, chunks=[3])
    metadata.write_text(json.dumps(desc), encoding="utf8")
    (mask / "0").write_bytes(bytes([0, 2, 0]))
    index("invalid-mask-byte", source, ".zattrs", selected=nullable_options,
          refusal="boolean mask byte must be 0 or 1")

    multi = args.output / "multiple-inner-chunks.zarr"
    shutil.copytree(table, multi)
    group = zarr.open_group(multi, mode="r+")
    counts = np.array([row["counts"] for row in expected], dtype="uint64")
    # A padded edge shard and an entirely fill-valued inner chunk must replay.
    group.create_array("X", data=counts, chunks=(1, 1), shards=(2, 2), overwrite=True,
                       attributes={"encoding-type": "array", "encoding-version": "0.2.0"})
    assert catalog_and_values(index("multiple-inner-chunks", multi)) == reference

    for name, constructor in (("csr", sparse.csr_matrix), ("csc", sparse.csc_matrix)):
        source = args.output / f"{name}.zarr"
        shutil.copytree(table, source)
        group = zarr.open_group(source, mode="r+")
        del group["X"]
        write_elem(group, "X", constructor(counts))
        observations, features, values = catalog_and_values(index(name, source))
        assert (observations, features) == reference[:2]
        assert values == {coordinate: value for coordinate, value in expected_counts.items() if value}

    corrupt = args.output / "corrupt-shard.zarr"
    shutil.copytree(table, corrupt)
    shard = corrupt / "X/c/0/0"
    original = shard.read_bytes()
    checksum = bytearray(original)
    checksum[-1] ^= 1
    shard.write_bytes(checksum)
    index("corrupt-index", corrupt, refusal="Invalid Zarr3 shard index ranges or CRC32C")
    payload = bytearray(original)
    payload[0] ^= 1
    shard.write_bytes(payload)
    index("corrupt-payload", corrupt, refusal="Zstandard")

    # Compare the old and new provider through the same CLI and independent SQL readback.
    report = json.loads((args.legacy_fixtures / "producer-report.json").read_bytes())["fixtures"]
    for name in ("tiny-counts", "default-blosc", "moderate-csr"):
        source = args.legacy_fixtures / f"{name}.zarr"
        coordinates = args.legacy_fixtures / f"{name}.positions.tsv"
        selected = report[name]["options"]
        baseline = index(f"legacy-{name}", source, ".zattrs", coordinates, selected, args.legacy_manifest)
        actual = index(f"retained-{name}", source, ".zattrs", coordinates, selected)
        assert catalog_and_values(actual) == catalog_and_values(baseline)
    print("Native Zarr 3 dense, CSR, CSC and integrity checks passed with Zarr 2 replay")


if __name__ == "__main__":
    main()
