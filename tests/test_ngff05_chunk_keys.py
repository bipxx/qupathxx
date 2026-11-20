"""Opt-in raw and saved-project tests for Zarr 3 chunk key encodings."""

import json
import os
import struct
import subprocess

import numpy as np
import pytest


@pytest.fixture
def ngff05_cli():
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    manifest = os.environ.get("QUPATHXX_TEST_NGFF05_MANIFEST")
    if not (region and manifest):
        pytest.skip("NGFF 0.5 provider manifest and native region CLI are required")
    return region, "--reader-plugins", manifest


def write_store(root, encoding, separator, sharded):
    array = root / "s0"
    array.mkdir(parents=True)
    (root / "zarr.json").write_text(json.dumps({"zarr_format": 3, "node_type": "group", "attributes": {
        "ome": {"version": "0.5", "multiscales": [{
            "axes": [{"name": name, "type": "space", "unit": "micrometer"} for name in ("y", "x")],
            "datasets": [{"path": "s0", "coordinateTransformations": [{"type": "scale", "scale": [2, 0.5]}]}],
        }]},
    }}), encoding="utf-8")
    bytes_codec = {"name": "bytes", "configuration": {"endian": "little"}}
    codecs = [bytes_codec]
    if sharded:
        codecs = [{"name": "sharding_indexed", "configuration": {
            "chunk_shape": [1, 2], "codecs": [bytes_codec], "index_codecs": [bytes_codec], "index_location": "end",
        }}]
    key = {"name": encoding}
    if separator is not None:
        key["configuration"] = {"separator": separator}
    (array / "zarr.json").write_text(json.dumps({"zarr_format": 3, "node_type": "array", "shape": [2, 3],
        "data_type": "uint16", "chunk_grid": {"name": "regular", "configuration": {"chunk_shape": [1, 4 if sharded else 2]}},
        "chunk_key_encoding": key, "fill_value": 7, "codecs": codecs, "dimension_names": ["y", "x"], "attributes": {},
    }), encoding="utf-8")

    def write_chunk(y, x, data):
        sep = separator if separator is not None else ("/" if encoding == "default" else ".")
        parts = ["c", str(y), str(x)] if encoding == "default" else [str(y), str(x)]
        path = array / sep.join(parts)
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(data)

    if sharded:
        missing = (1 << 64) - 1
        write_chunk(0, 0, struct.pack("<4H4Q", 31, 32, 33, 0, 0, 4, 4, 4))
        write_chunk(1, 0, struct.pack("<2H4Q", 65535, 0, missing, missing, 0, 4))
    else:
        write_chunk(0, 0, struct.pack("<2H", 31, 32))
        write_chunk(0, 1, struct.pack("<2H", 33, 0))
        write_chunk(1, 1, struct.pack("<2H", 65535, 0))


def run(*args):
    return subprocess.run(list(map(str, args)), capture_output=True, encoding="utf-8", timeout=30)


@pytest.mark.parametrize("sharded", [False, True])
@pytest.mark.parametrize(("encoding", "separator"), [
    ("default", "/"), ("default", "."), ("default", None), ("v2", "/"), ("v2", "."), ("v2", None),
])
def test_ngff05_reads_declared_keys(tmp_path, ngff05_cli, encoding, separator, sharded):
    source, raw = tmp_path / "image.ome.zarr", tmp_path / "raw.npy"
    write_store(source, encoding, separator, sharded)
    if encoding == "v2" and not sharded:
        # A missing v2 key uses the declared fill even when a default-encoded
        # object exists at the same logical coordinates.
        decoy = source / "s0" / "c" / "1" / "0"
        decoy.parent.mkdir(parents=True)
        decoy.write_bytes(struct.pack("<2H", 505, 506))
    result = run(*ngff05_cli, "--reader", "org.qupathxx.ngff05", "--raw", source, raw)
    assert result.returncode == 0, result.stderr
    expected = np.array([[31, 32, 33], [7, 7, 65535]], dtype="u2")
    np.testing.assert_array_equal(np.load(raw)[..., 0], expected)
    if (encoding, separator, sharded) == ("v2", None, False):
        bundle, extracted = tmp_path / "raw.zip", tmp_path / "opened.npy"
        result = run(*ngff05_cli, "--reader", "org.qupathxx.ngff05", "--raw", source, bundle, "--bundle")
        assert result.returncode == 0, result.stderr
        result = run(ngff05_cli[0], "--extract-raw-bundle", bundle, extracted)
        assert result.returncode == 0, result.stderr
        assert json.loads(result.stdout)["calibration"] == {
            "base_pixel_width_um": 0.5, "base_pixel_height_um": 2, "level_downsample": 1,
        }
        assert extracted.read_bytes() == raw.read_bytes()


@pytest.mark.parametrize("key", [
    {"name": "other"}, {"name": "v2", "configuration": {"separator": "-"}},
    {"name": "default", "configuration": {"typo": "/"}},
])
def test_ngff05_rejects_unsupported_chunk_keys(tmp_path, ngff05_cli, key):
    source, raw = tmp_path / "image.ome.zarr", tmp_path / "refused.npy"
    write_store(source, "default", "/", False)
    array = source / "s0" / "zarr.json"
    metadata = json.loads(array.read_bytes())
    metadata["chunk_key_encoding"] = key
    array.write_text(json.dumps(metadata), encoding="utf-8")
    result = run(*ngff05_cli, "--reader", "org.qupathxx.ngff05", "--raw", source, raw)
    assert result.returncode == 2 and "Zarr3 chunk key" in result.stderr, result.stderr
    assert not raw.exists()


def test_ngff05_reopens_project_with_v2_shard_keys(tmp_path, ngff05_cli):
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    if not importer:
        pytest.skip("native format import CLI is required")
    source, project, raw = (tmp_path / name for name in ("image.ome.zarr", "image.qpx", "raw.npy"))
    write_store(source, "v2", "/", True)
    result = run(importer, *ngff05_cli[1:], "project-create", source, project, "--reader", "org.qupathxx.ngff05")
    assert result.returncode == 0, result.stderr
    image = json.loads(result.stdout)["image_id"]
    result = run(*ngff05_cli, "--raw-project", project, image, raw)
    assert result.returncode == 0, result.stderr
    np.testing.assert_array_equal(np.load(raw)[..., 0], [[31, 32, 33], [7, 7, 65535]])

    shard = source / "s0" / "0" / "0"
    shard.write_bytes(shard.read_bytes() + b"\0")
    refused = tmp_path / "refused.npy"
    result = run(*ngff05_cli, "--raw-project", project, image, refused)
    assert result.returncode == 2 and "source files changed; review explicitly" in result.stderr, result.stderr
    assert not refused.exists()
