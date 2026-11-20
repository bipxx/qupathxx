"""Native selection and replay over NGFF 0.5 series collections."""
import json
import os
from pathlib import Path
import shutil
import subprocess

import numpy as np
import pytest


PROVIDER = "org.qupathxx.ngff05-collection"
REGISTRY = "OME/zarr.json"
XML = "OME/METADATA.ome.xml"
SOURCE_KEYS = ("A/01/1", "C/07/0")


def write_group(path, ome):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({"zarr_format": 3, "node_type": "group",
                                "attributes": {"ome": {"version": "0.5", **ome}}}), encoding="utf-8")


def make_collection(root, producer, registered):
    paths = ["sections/later", "1"] if registered else ["0", "1"]
    write_group(root / "zarr.json", {"bioformats2raw.layout": 3})
    for key, path in zip(SOURCE_KEYS, paths, strict=True):
        shutil.copytree(producer / "plate.ome.zarr" / key, root / path)
    if registered:
        write_group(root / REGISTRY, {"series": paths})
        # Archive the original collection-level XML as an identity-bearing
        # member. Samples and calibration are read from the image groups.
        images = [f'<Image ID="Image:{n}"><Pixels ID="Pixels:{n}" DimensionOrder="XYZCT" '
                  f'Type="uint16" SizeX="12" SizeY="8" SizeZ="1" SizeC="1" SizeT="1">'
                  f'<Channel ID="Channel:{n}:0" SamplesPerPixel="1"/><MetadataOnly/></Pixels></Image>'
                  for n in range(len(paths))]
        (root / XML).write_text('<OME xmlns="http://www.openmicroscopy.org/Schemas/OME/2016-06">'
                                + "".join(images) + "</OME>", encoding="utf-8")


@pytest.fixture
def readers():
    settings = [os.environ.get(key) for key in ("QUPATHXX_TEST_TIFF_REGION", "QUPATHXX_TEST_FORMAT_IMPORT",
                                                "QUPATHXX_TEST_NGFF05_COLLECTION_MANIFEST",
                                                "QUPATHXX_TEST_NGFF05_HCS_FIXTURE")]
    if not all(settings):
        pytest.skip("The native CLI, collection module and OME producer images are required")
    region, importer, manifest, producer = map(Path, settings)
    return (region, "--reader-plugins", manifest), (importer, "--reader-plugins", manifest), producer


def run(*args):
    return subprocess.run(list(map(str, args)), capture_output=True, encoding="utf-8", timeout=45)


def opened(result):
    assert result.returncode == 0, result.stderr
    return json.loads(result.stdout)


def selection(index):
    return "--reader", PROVIDER, "--reader-options", json.dumps({"series": index})


def check_samples(output, producer, index):
    expected = np.load(producer / (SOURCE_KEYS[index].replace("/", "-") + ".npy"), allow_pickle=False)
    actual = np.load(output, allow_pickle=False)
    assert actual.dtype == np.dtype("<u2")
    np.testing.assert_array_equal(actual[..., 0], expected)


@pytest.mark.parametrize("registered", [True, False])
@pytest.mark.parametrize("index", [0, 1])
def test_collection_series_exact(tmp_path, readers, registered, index):
    region, _, producer = readers
    source = tmp_path / "collection.ome.zarr"
    make_collection(source, producer, registered)
    raw, bundle, extracted = (tmp_path / name for name in ("raw.npy", "raw.zip", "from-zip.npy"))
    opened(run(*region, *selection(index), "--raw", source, raw))
    check_samples(raw, producer, index)
    opened(run(*region, *selection(index), "--raw", source, bundle, "--bundle"))
    info = opened(run(region[0], "--extract-raw-bundle", bundle, extracted))
    assert info["calibration"] == {
        "base_pixel_width_um": 0.5, "base_pixel_height_um": 0.75, "level_downsample": 1,
    }
    assert extracted.read_bytes() == raw.read_bytes()


def test_collection_numbered_groups_ignore_root_array(tmp_path, readers):
    region, _, producer = readers
    source = tmp_path / "collection.ome.zarr"
    make_collection(source, producer, False)
    write_group(source / REGISTRY, {})
    shutil.copytree(source / "0/s0", source / "23")
    output = tmp_path / "raw.npy"
    opened(run(*region, *selection(1), "--raw", source, output))
    check_samples(output, producer, 1)


@pytest.mark.parametrize("member", [REGISTRY, XML, "sections/later/zarr.json"])
def test_collection_replay_guards_source(tmp_path, readers, member):
    region, importer, producer = readers
    source, project, output = (tmp_path / name for name in ("collection.ome.zarr", "saved.qpx", "saved.npy"))
    make_collection(source, producer, True)
    image = opened(run(*importer, "project-create", source, project, *selection(1)))["image_id"]
    opened(run(*region, "--raw-project", project, image, output))
    check_samples(output, producer, 1)
    changed = source / member
    changed.write_bytes(changed.read_bytes() + b"\n")
    refused = tmp_path / "refused.npy"
    result = run(*region, "--raw-project", project, image, refused)
    assert result.returncode == 2 and "source files changed" in result.stderr, result.stderr
    assert not refused.exists()


@pytest.mark.parametrize("variant,index,diagnostic", [
    ("duplicate", 0, "repeated collection series path"),
    ("escape", 0, "invalid or repeated collection series path"),
    ("missing", 0, "collection image group is missing"),
    ("nonstring", 0, "series paths must be strings"),
    ("gap", 0, "numbered groups must be consecutive"),
    ("plate", 0, "plates require the screening field provider"),
    ("unlisted", 2, "ordinal is outside the collection"),
    ("negative", -1, "nonnegative integer series ordinal"),
    ("float", 1.0, "nonnegative integer series ordinal"),
])
def test_collection_refuses_modern_layout_errors(tmp_path, readers, variant, index, diagnostic):
    region, _, producer = readers
    source = tmp_path / "collection.ome.zarr"
    make_collection(source, producer, variant != "gap")
    if variant in ("duplicate", "escape", "missing", "nonstring"):
        path = {"duplicate": "sections/later", "escape": "../outside",
                "missing": "unknown", "nonstring": 1}[variant]
        write_group(source / REGISTRY, {"series": ["sections/later", path]})
    elif variant == "gap":
        (source / "1").rename(source / "2")
    elif variant == "plate":
        write_group(source / "zarr.json", {"bioformats2raw.layout": 3, "plate": {}})
    elif variant == "unlisted":
        shutil.copytree(source / "1", source / "2")
    output = tmp_path / "refused.npy"
    result = run(*region, *selection(index), "--raw", source, output)
    assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
    assert not output.exists()
