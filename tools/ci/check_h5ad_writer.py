# SPDX-License-Identifier: AGPL-3.0-only
"""Verify native H5AD writer fixtures through independent h5py and AnnData."""
import argparse
import hashlib
import json
from importlib.metadata import version
from pathlib import Path

import anndata
import h5py
import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    args = parser.parse_args()
    sha = {}
    for name in ("counts", "real", "empty"):
        path = args.fixtures / f"{name}.h5ad"
        adata = anndata.read_h5ad(path)
        assert adata.shape == (300, 4100) and adata.X.format == "csr"
        assert list(adata.obs_names) == [f"obs-{i}" for i in range(300)]
        assert list(adata.var_names) == [f"feature-{i}" for i in range(4100)]
        assert adata.obs["observation_name"].iloc[0] == "μ observation"
        assert adata.var["feature_name"].iloc[0] == "β feature"
        assert list(adata.var["feature_type"]) == ["Probe", "Gene"] * 2050
        positions = np.column_stack((np.arange(300) + 0.25, -np.arange(300) - 0.5))
        np.testing.assert_array_equal(adata.obsm["spatial"], positions)
        assert json.loads(adata.uns["qpx_coordinate_frame"]) == {
            "id": "authored", "unit": "pixel", "c": 0, "z": 0, "t": 0
        }
        with h5py.File(path) as raw:
            assert raw.attrs["encoding-type"] == "anndata"
            assert raw["X"].attrs["encoding-type"] == "csr_matrix"
            assert raw["X"].attrs["encoding-version"] == "0.1.0"
            values, indices, offsets = (raw[f"X/{key}"][:] for key in ("data", "indices", "indptr"))
        assert adata.X.dtype == values.dtype
        np.testing.assert_array_equal(adata.X.indices, indices)
        np.testing.assert_array_equal(adata.X.indptr, offsets)
        if name == "counts":
            assert values.dtype == np.dtype("<u8")
            expected = [0, 2**64 - 1] + [9007199254740993 + i for i in range(2, 4098)] + [15, 2]
            np.testing.assert_array_equal(values, np.array(expected, dtype="<u8"))
            np.testing.assert_array_equal(indices, [*range(4098), 0, 4099])
            np.testing.assert_array_equal(offsets, [0] + [4098] * 299 + [4100])
        elif name == "real":
            assert values.dtype == np.dtype("<f8")
            np.testing.assert_array_equal(values.view("<u8"),
                                          np.array([-0.0, 1.0000000000000002, -7.5], dtype="<f8").view("<u8"))
            np.testing.assert_array_equal(indices, [2, 3, 4099])
            np.testing.assert_array_equal(offsets, [0, 0] + [2] * 297 + [3, 3])
            assert adata.uns["qpx_matrix_domain"] == "normalized-intensity"
        else:
            assert values.dtype == np.dtype("<u8") and len(values) == len(indices) == 0
            np.testing.assert_array_equal(offsets, np.zeros(301, dtype="<i8"))
        np.testing.assert_array_equal(adata.X.data.view("<u8"), values.view("<u8"))
        sha[path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
    print(json.dumps({"passed": True, "versions": {name: version(name) for name in ("h5py", "anndata")},
                      "files_sha256": sha}, indent=2))


if __name__ == "__main__":
    main()
