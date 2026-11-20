"""Native replay checks for explicitly selected producer-written screening fields."""
import json
import os
from pathlib import Path
import shutil
import subprocess

import numpy as np
import pytest


PROVIDER = "org.qupathxx.ngff05-hcs"
FIELD = {"well": "A/01", "field": "1"}


@pytest.fixture
def screening(tmp_path):
    settings = [os.environ.get(name) for name in ("QUPATHXX_TEST_TIFF_REGION", "QUPATHXX_TEST_FORMAT_IMPORT",
                                                  "QUPATHXX_TEST_NGFF05_HCS_MANIFEST", "QUPATHXX_TEST_NGFF05_HCS_FIXTURE")]
    if not all(settings):
        pytest.skip("Native region/import tools, NGFF screening module and pinned producer fixture are required")
    region, importer, manifest, fixture = map(Path, settings)
    store = tmp_path / "plate.ome.zarr"
    shutil.copytree(fixture / "plate.ome.zarr", store)
    return (region, "--reader-plugins", manifest), (importer, "--reader-plugins", manifest), store, fixture


def run(*args):
    return subprocess.run(list(map(str, args)), capture_output=True, encoding="utf-8", timeout=45)


def opened(result):
    assert result.returncode == 0, result.stderr
    return json.loads(result.stdout)


def reader_options(selected):
    return "--reader", PROVIDER, "--reader-options", json.dumps(selected)


@pytest.mark.parametrize("well,field", [("A/01", "0"), ("A/01", "1"), ("C/07", "0")])
def test_plate_fields_exact(screening, tmp_path, well, field):
    region, _, store, fixture = screening
    selection = reader_options({"well": well, "field": field})
    output = tmp_path / "field.npy"
    opened(run(*region, *selection, "--raw", store, output))
    expected = fixture / f"{well.replace('/', '-')}-{field}.npy"
    actual = np.load(output, allow_pickle=False)
    assert actual.dtype == np.dtype("<u2")
    np.testing.assert_array_equal(actual[..., 0], np.load(expected, allow_pickle=False))
    bundle, extracted = tmp_path / "field.zip", tmp_path / "extracted.npy"
    opened(run(*region, *selection, "--raw", store, bundle, "--bundle"))
    report = opened(run(region[0], "--extract-raw-bundle", bundle, extracted))
    assert report["calibration"] == {
        "base_pixel_width_um": 0.5, "base_pixel_height_um": 0.75, "level_downsample": 1,
    }
    assert extracted.read_bytes() == output.read_bytes()


@pytest.mark.parametrize("relative", ["zarr.json", "A/01/zarr.json", "C/07/zarr.json"])
def test_plate_saved_selection_guards_the_whole_store(screening, tmp_path, relative):
    region, importer, store, fixture = screening
    project = tmp_path / "plate.qpx"
    report = opened(run(*importer, "project-create", store, project, *reader_options(FIELD)))
    image = report["image_id"]
    output = tmp_path / "replay.npy"
    opened(run(*region, "--raw-project", project, image, output))
    np.testing.assert_array_equal(np.load(output, allow_pickle=False)[..., 0],
                                  np.load(fixture / "A-01-1.npy", allow_pickle=False))

    path = store / relative
    path.write_bytes(path.read_bytes() + b"\n")
    refused = tmp_path / "refused.npy"
    result = run(*region, "--raw-project", project, image, refused)
    assert result.returncode == 2 and "source files changed" in result.stderr, result.stderr
    assert not refused.exists()


@pytest.mark.parametrize("selected,diagnostic", [
    ({"well": "A/01", "field": "../0"}, "alphanumeric"),
    ({"well": "A/01", "field": 1}, "well and field strings"),
    ({"well": "A/07", "field": "0"}, "well is not declared"),
    ({"well": "A/01", "field": "8"}, "field is not declared"),
])
def test_plate_refuses_invalid_selections(screening, tmp_path, selected, diagnostic):
    region, _, store, _ = screening
    output = tmp_path / "refused.npy"
    if selected["field"] == "8":
        # Even a viable image directory cannot become an implicit member.
        shutil.copytree(store / "A/01/1", store / "A/01/8")
    result = run(*region, *reader_options(selected), "--raw", store, output)
    assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
    assert not output.exists()


@pytest.mark.parametrize("variant,diagnostic", [
    ("bad-row", "path and row or column index disagree"),
    ("duplicate-field", "repeated screening field name"),
    ("unknown-acquisition", "unknown acquisition"),
    ("missing-acquisition", "missing its acquisition"),
])
def test_plate_rejects_inconsistent_metadata(screening, tmp_path, variant, diagnostic):
    region, _, store, _ = screening
    if variant == "bad-row":
        path = store / "zarr.json"
        info = json.loads(path.read_bytes())
        info["attributes"]["ome"]["plate"]["wells"][0]["rowIndex"] = 1
    else:
        path = store / "A/01/zarr.json"
        info = json.loads(path.read_bytes())
        fields = info["attributes"]["ome"]["well"]["images"]
        if variant == "duplicate-field":
            fields.append(fields[1])
        elif variant == "unknown-acquisition":
            fields[1]["acquisition"] = 4096
        else:
            fields[1].pop("acquisition")
    path.write_text(json.dumps(info), encoding="utf-8")
    output = tmp_path / "refused.npy"
    result = run(*region, *reader_options(FIELD), "--raw", store, output)
    assert result.returncode == 2 and diagnostic in result.stderr, result.stderr
    assert not output.exists()
