# SPDX-License-Identifier: AGPL-3.0-only
"""Write a sparse synthetic NGFF 0.5 plate using the pinned OME writer."""
import argparse
import hashlib
import json
from importlib.metadata import version
from pathlib import Path

import numpy as np
import zarr
from ome_zarr.writer import write_image, write_plate_metadata, write_well_metadata
from zarr.codecs import BytesCodec


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    versions = {package: version(package) for package in ("ome-zarr", "zarr", "numpy", "dask", "scikit-image")}
    if (versions["ome-zarr"], versions["zarr"]) != ("0.18.0", "3.1.6"):
        parser.error("Use ome-zarr 0.18.0 and zarr 3.1.6")

    output = args.output
    output.mkdir(parents=True)
    store = output / "plate.ome.zarr"
    group = zarr.open_group(store, mode="w", zarr_format=3)
    write_plate_metadata(group, rows=["A", "C"], columns=["01", "07"], wells=["A/01", "C/07"],
                         acquisitions=[{"id": 3, "name": "First"}, {"id": 9, "name": "Second"}],
                         name="Synthetic plate", field_count=2)
    fields = {"A/01": [("0", 3, 300), ("1", 9, 900)], "C/07": [("0", 9, 2200)]}
    y, x = np.indices((8, 12), dtype=np.uint16)
    expected = {}
    for well, views in fields.items():
        write_well_metadata(group.require_group(well), [{"path": field, "acquisition": acquisition}
                                                         for field, acquisition, _ in views])
        for field, _, offset in views:
            key = f"{well}/{field}"
            pixels = y * 100 + x + offset
            write_image(pixels, group.require_group(key), axes="yx", scale={"y": 0.75, "x": 0.5},
                        axes_units={"y": "micrometer", "x": "micrometer"}, scale_factors=(2,),
                        storage_options={"chunks": (4, 6), "serializer": BytesCodec(endian="little"),
                                         "compressors": []})
            expected[key] = pixels

    observed = zarr.open_group(store, mode="r", use_consolidated=False)
    ome = observed.attrs["ome"]
    assert ome["version"] == ome["plate"]["version"] == "0.5"
    assert [well["path"] for well in ome["plate"]["wells"]] == list(fields)
    files = {}
    for key, pixels in expected.items():
        item = observed[key]
        dataset = item.attrs["ome"]["multiscales"][0]["datasets"][0]["path"]
        np.testing.assert_array_equal(item[dataset][:], pixels)
        filename = key.replace("/", "-") + ".npy"
        np.save(output / filename, pixels, allow_pickle=False)
        files[key] = filename
    receipt = {"versions": versions, "plate": ome["plate"], "expected_fields": files,
               "store_member_sha256": {path.relative_to(store).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
                                       for path in sorted(store.rglob("*")) if path.is_file()}}
    (output / "producer.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
