# SPDX-License-Identifier: AGPL-3.0-only
"""Check the native linked-row callback against a SpatialData producer fixture."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess

from anndata import settings
from anndata.io import write_elem
import numpy as np
import pandas as pd
import zarr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("probe", "manifest", "fixture", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    source = args.fixture / "linked.zarr/tables/expr"
    expected = [{key: row[key] for key in ("observation", "region", "instance")}
                for row in json.loads((args.fixture / "expected.json").read_bytes())]

    def run(label, table, mode="linked", refusal=None):
        result = subprocess.run(list(map(str, (args.probe, "--observation-links", args.manifest, table, mode))),
                                capture_output=True, encoding="utf8", timeout=60)
        (args.output / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (1 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
            assert not result.stdout
            return None
        return json.loads(result.stdout)

    def clone(label):
        table = args.output / f"{label}.zarr"
        shutil.copytree(source, table)
        return table, zarr.open_group(table, mode="r+")

    assert run("producer", source) == expected
    run("ordinary", source, "ordinary", refusal="must be explicitly selected at open")

    for label, dtype, ids in (("unsigned", "uint64", [0, 2**64 - 1, 2**63]),
                              ("signed", "int64", [-2**63, 2**63 - 1, -1])):
        table, group = clone(label)
        write_elem(group["obs"], "instance", np.array(ids, dtype=dtype))
        assert run(label, table) == [dict(row, instance=str(instance))
                                     for row, instance in zip(expected, ids, strict=True)]
        table, group = clone(f"categorical-{label}")
        write_elem(group["obs"], "instance", pd.Categorical(np.array(ids, dtype=dtype), ordered=True))
        assert run(f"categorical-{label}", table) == [dict(row, instance=str(instance))
                                                    for row, instance in zip(expected, ids, strict=True)]

    codes = group["obs/instance/codes"]
    first_code = int(codes[0])
    for label, code, reason in (("missing-instance-code", -1, "missing or negative"),
                                ("negative-instance-code", -2, "missing or negative"),
                                ("outside-instance-code", 3, "outside its categories")):
        codes[0] = code
        run(label, table, refusal=reason)
    codes[0] = first_code

    text_ids = ["001", "1", "β"]
    for label, column in (("string-instances", np.array(text_ids, dtype=object)),
                          ("categorical-string-instances", pd.Categorical(text_ids)),
                          ("nullable-string-instances", pd.array(text_ids, dtype="string"))):
        table, group = clone(label)
        with settings.override(allow_write_nullable_strings=True):
            write_elem(group["obs"], "instance", column)
        assert run(label, table) == [dict(row, instance=instance)
                                     for row, instance in zip(expected, text_ids, strict=True)]
    group["obs/instance/mask"][0] = True
    run("missing-string-instance", table, refusal="required string identifier is missing")

    table, group = clone("single-region")
    group.attrs["region"] = "outer"
    write_elem(group["uns/spatialdata_attrs"], "region", "outer")
    write_elem(group["obs/region"], "categories", np.array(["outer"], dtype=object))
    write_elem(group["obs/region"], "codes", np.zeros(3, dtype="int8"))
    assert run("single-region", table) == [dict(row, region="outer") for row in expected]

    for label, code, reason in (("missing-category", -1, "negative"),
                                ("outside-category", 2, "outside its categories")):
        table, group = clone(label)
        group["obs/region/codes"][1] = code
        run(label, table, refusal=reason)

    table, group = clone("inconsistent-declarations")
    write_elem(group["uns/spatialdata_attrs"], "instance_key", "other")
    run("inconsistent-declarations", table, refusal="different linked keys or regions in uns")

    table, group = clone("undeclared-category")
    group["obs/region/categories"][0] = "other"
    run("undeclared-category", table, refusal="names an undeclared region")

    table, group = clone("short-axis")
    write_elem(group["obs"], "instance", np.array([9, 11], dtype="uint64"))
    run("short-axis", table, refusal="linked column lengths differ")

    table, group = clone("fractional-instance")
    write_elem(group["obs"], "instance", np.array([1.5, 2., 3.]))
    run("fractional-instance", table, refusal="require one-dimensional integer arrays")
    print("20 native SpatialData link checks passed")


if __name__ == "__main__":
    main()
