# SPDX-License-Identifier: AGPL-3.0-only
"""Generate synthetic reference images and label pyramids with ome-zarr-py."""

import argparse
import hashlib
import json
from importlib.metadata import version
from pathlib import Path

import numpy as np
import zarr
from ome_zarr.writer import write_image, write_labels
from zarr.codecs import BytesCodec


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="New fixture directory")
    args = parser.parse_args()
    versions = {name: version(name) for name in ("ome-zarr", "zarr", "numpy", "dask", "scikit-image")}
    if (versions["ome-zarr"], versions["zarr"]) != ("0.18.0", "3.1.6"):
        parser.error("Use ome-zarr 0.18.0 and zarr 3.1.6")

    coarse = np.array([
        [0, 7, 7, 0, 46001, 0],
        [0, 7, 0, 0, 46001, 0],
        [0, 0, 0, 0, 0, 0],
        [0, 0, 11, 11, 0, 0],
    ], dtype="<u2")
    labels = coarse.repeat(2, axis=0).repeat(2, axis=1)
    y, x = np.indices(labels.shape, dtype=np.uint16)
    reference = (y * 100 + x).astype("<u2")
    calibration = {"axes": "yx", "scale": {"y": 0.75, "x": 0.5},
                   "axes_units": {"y": "micrometer", "x": "micrometer"}, "scale_factors": (2,)}
    storage = {"chunks": (4, 6), "serializer": BytesCodec(endian="little"), "compressors": []}
    metadata = {
        "colors": [{"label-value": 46001, "rgba": [20, 80, 180, 192]}],
        "properties": [{"label-value": 46001, "synthetic-group": "blue", "ordinal": 17}],
    }

    args.output.mkdir(parents=True)
    store = args.output / "image.ome.zarr"
    write_image(reference, str(store), storage_options=storage, **calibration)
    group = zarr.open_group(store, mode="r+")
    write_labels(labels, group, name="explicit", scaler=None, storage_options=storage,
                 label_metadata={**metadata, "source": {"image": "../../"}}, **calibration)
    write_labels(labels, group, name="default", scaler=None, storage_options=storage,
                 label_metadata=metadata, **calibration)

    root = read_json(store / "zarr.json")
    assert root["zarr_format"] == 3 and root["attributes"]["ome"]["version"] == "0.5"
    label_index = read_json(store / "labels/zarr.json")["attributes"]["ome"]
    assert label_index["labels"] == ["explicit", "default"]
    group = zarr.open_group(store, mode="r", use_consolidated=False)
    reference_levels = root["attributes"]["ome"]["multiscales"][0]["datasets"]
    assert len(reference_levels) == 2
    np.testing.assert_array_equal(group[reference_levels[0]["path"]][:], reference)
    profiles = {}
    for name in label_index["labels"]:
        key = f"labels/{name}"
        ome = read_json(store / key / "zarr.json")["attributes"]["ome"]
        assert ome["version"] == "0.5"
        expected_metadata = {**metadata, "version": "0.5"}
        if name == "explicit":
            expected_metadata["source"] = {"image": "../../"}
        assert ome["image-label"] == expected_metadata
        datasets = ome["multiscales"][0]["datasets"]
        assert len(datasets) == len(reference_levels)
        for dataset, expected in zip(datasets, (labels, coarse), strict=True):
            path = f"{key}/{dataset['path']}"
            array = read_json(store / path / "zarr.json")
            assert array["data_type"] == "uint16" and array["fill_value"] == 0
            assert array["codecs"] == [{"name": "bytes", "configuration": {"endian": "little"}}]
            np.testing.assert_array_equal(group[path][:], expected)
        profiles[key] = ome

    for filename, expected in (("reference.npy", reference), ("labels.npy", labels),
                               ("labels-coarse.npy", coarse)):
        np.save(args.output / filename, expected, allow_pickle=False)
    receipt = {
        "versions": versions,
        "labels_index": label_index,
        "label_profiles": profiles,
        "store_member_sha256": {
            member.relative_to(store).as_posix(): hashlib.sha256(member.read_bytes()).hexdigest()
            for member in sorted(store.rglob("*")) if member.is_file()
        },
    }
    (args.output / "producer.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
