"""Opt-in native whole-slide project CLI regressions."""

from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import zipfile

import pytest


def run(cli, *args):
    return subprocess.run([cli, *map(str, args)], capture_output=True, encoding="utf-8", timeout=30)


def report(cli, *args):
    result = run(cli, *args)
    assert result.returncode == 0, result.stderr
    return json.loads(result.stdout)


def fixture_info(key):
    manifest = Path(__file__).with_name("fixtures") / "manifest.json"
    return json.loads(manifest.read_text(encoding="utf-8"))[key]


def test_qupath_openslide_bounds_migration(tmp_path):
    archive = os.environ.get("QUPATHXX_TEST_MIRAX_ARCHIVE")
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    if not (archive and importer and region):
        pytest.skip("MIRAX archive and both native CLI paths are required")

    assert hashlib.sha256(Path(archive).read_bytes()).hexdigest() == fixture_info("mirax_w01")["sha256"]
    original, relocated = tmp_path / "original", tmp_path / "relocated"
    with zipfile.ZipFile(archive) as source:
        for directory in (original, relocated):
            source.extractall(directory)
    slide = original / "CMU-1-Saved-1_16.mrxs"
    moved_slide = relocated / slide.name
    contract = fixture_info("qupath_openslide_bounds")
    fixture = Path(__file__).resolve().parents[1] / contract["path"]
    for name, expected in contract["files"].items():
        assert hashlib.sha256((fixture / name).read_bytes()).hexdigest() == expected, name
    manifest = fixture / "project/project.qpproj"
    references = json.loads((fixture / "reference.json").read_bytes())
    crops = json.loads((fixture / "crops.json").read_bytes())
    upstream = json.loads(manifest.read_bytes())["images"]
    overrides = ("--source", 1, slide, "--source", 2, slide)
    preview = report(importer, "qupath-project-preview", manifest, *overrides)
    assert not preview["issues"]
    bounded, full = preview["images"]
    assert bounded["available"] and bounded["reader"].startswith("openslide-bounds-v1:")
    assert full["available"] and full["reader"].startswith("openslide-full-v1:")
    for entry, ref in zip(preview["images"], references, strict=True):
        assert entry["source_id"] == ref["entry"] and entry["source_object_ids"] == [ref["annotation_id"]]
    image = bounded["native_id"]
    migrated = tmp_path / "migrated.qpxproj"
    report(importer, "qupath-project-import", manifest, migrated, *overrides,
           "--expect-review", preview["review_sha256"])

    def pixels(project, image_id, request, path):
        run_result = run(region, "--project-region", project, image_id, *request, path)
        assert run_result.returncode == 0, run_result.stderr
        rgba = path.read_bytes().split(b"ENDHDR\n", 1)[1]
        assert len(rgba) == 4 * request[-2] * request[-1]
        return rgba

    baseline = report(importer, "project-review-source", migrated, image, slide)
    before = tmp_path / "before.qpxproj"
    report(importer, "project-adopt-source", migrated, image, slide, baseline["review_sha256"], before)
    after = tmp_path / "after.qpxproj"
    review = report(importer, "project-review-source", before, image, moved_slide)
    assert review["scope"] == "compound_files" and len(review["companions"]) == 21
    adopt = ("project-adopt-source", before, image, moved_slide, review["review_sha256"], after)
    assert review["requires_acceptance"]
    rejected = run(importer, *adopt)
    assert rejected.returncode == 2 and "explicit accept_changed" in rejected.stderr and not after.exists()
    report(importer, *adopt, "--accept-changed")

    for project in (before, after):
        with closing(sqlite3.connect(project.as_uri() + "?mode=ro", uri=True)) as db:
            row = db.execute("SELECT width,height,cal_x,cal_y,reader FROM images WHERE id=?",
                             (str(image),)).fetchone()
            ref = references[0]
            assert row == (ref["width"], ref["height"], *ref["pitch"], bounded["reader"])
            levels = db.execute("SELECT width,height,downsample FROM levels WHERE image_id=? ORDER BY ordinal",
                                (str(image),)).fetchall()
        expected_levels = upstream[0]["serverBuilder"]["metadata"]["levels"]
        assert levels == [(r["width"], r["height"], r["downsample"]) for r in expected_levels]

        for i, crop in enumerate(crops):
            rgba = pixels(project, image, crop["region"], tmp_path / f"{project.stem}-{i}.pam")
            assert set(rgba[3::4]) == {255}
            rgb = b"".join(rgba[j:j + 3] for j in range(0, len(rgba), 4))
            assert len(set(rgb)) == crop["unique_values"]
            assert hashlib.sha256(rgb).hexdigest() == crop["rgb_sha256"]

        geo = tmp_path / f"{project.stem}.geojson"
        result = run(importer, "geojson-export", project, image, geo)
        assert result.returncode == 0, result.stderr
        annotation, = json.loads(geo.read_bytes())["features"]
        assert str(annotation["id"]) == str(bounded["imported_object_ids"][0])
        assert annotation["geometry"]["qupathxx"]["bounds"] == ref["bounds"]
        assert annotation["properties"]["measurements"]["Reviewed area"] == ref["area"]

    edge = pixels(after, image, (-2, 0, 0, 4, 1), tmp_path / "edge.pam")
    assert edge == b"\0" * 8 + b"\xff" * 8
    full_id = full["native_id"]
    full_review = report(importer, "project-review-source", after, full_id, moved_slide)
    final = tmp_path / "both-relinked.qpxproj"
    report(importer, "project-adopt-source", after, full_id, moved_slide, full_review["review_sha256"], final)
    x, y, width, height = references[1]["crop"]
    full_region = (x, y, 0, width, height)
    for project in (migrated, final):
        full_pixels = pixels(project, full_id, full_region, tmp_path / f"{project.stem}-full.pam")
        assert set(full_pixels[3::4]) == {255}
        rgb = b"".join(full_pixels[j:j + 3] for j in range(0, len(full_pixels), 4))
        assert hashlib.sha256(rgb).hexdigest() == references[1]["rgb_sha256"]
        tissue = pixels(project, full_id, (x + 620, y + 5593, 0, width, height),
                        tmp_path / f"{project.stem}-full-tissue.pam")
        assert tissue == (tmp_path / "before-0.pam").read_bytes().split(b"ENDHDR\n", 1)[1]
        with closing(sqlite3.connect(project.as_uri() + "?mode=ro", uri=True)) as db:
            row = db.execute("SELECT width,height,cal_x,cal_y,reader FROM images WHERE id=?",
                             (str(full_id),)).fetchone()
        assert row == (references[1]["width"], references[1]["height"], *references[1]["pitch"], full["reader"])

    full_edge = pixels(final, full_id, (-2, 0, 0, 4, 1), tmp_path / "full-edge.pam")
    assert full_edge == b"\0" * 8 + b"\xff" * 8
    native = tmp_path / "native-full.qpxproj"
    native_id = report(importer, "project-create", slide, native)["image_id"]
    assert pixels(native, native_id, (404, 694, 0, 2, 1), tmp_path / "native-full.pam") == b"\0" * 8
    bad_project = tmp_path / "different-bounds.qpxproj"
    shutil.copyfile(after, bad_project)
    with closing(sqlite3.connect(bad_project)) as db, db:
        db.execute("UPDATE images SET reader=? WHERE id=?", ("openslide-bounds-v1:" + "0" * 64, str(image)))
    bad_crop = tmp_path / "different-bounds.pam"
    rejected = run(region, "--project-region", bad_project, image, 0, 0, 0, 4, 1, bad_crop)
    assert rejected.returncode == 1 and "differ from the saved view" in rejected.stderr and not bad_crop.exists()


def test_mirax_project_companion_replacement(tmp_path):
    archive = os.environ.get("QUPATHXX_TEST_MIRAX_ARCHIVE")
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    if not (archive and importer and region):
        pytest.skip("MIRAX archive and both native CLI paths are required")

    fixture = fixture_info("mirax_w01")
    assert Path(archive).stat().st_size == fixture["bytes"]
    assert hashlib.sha256(Path(archive).read_bytes()).hexdigest() == fixture["sha256"]
    with zipfile.ZipFile(archive) as source:
        source.extractall(tmp_path)

    slide = tmp_path / "CMU-1-Saved-1_16.mrxs"
    companions = slide.with_suffix("")
    (companions / "unrelated.txt").write_text("Not named by the slide metadata.", encoding="utf-8")
    project, adopted, recovered = (tmp_path / name for name in ("source.qpx", "adopted.qpx", "recovered.qpx"))
    image_id = report(importer, "project-create", slide, project)["image_id"]
    review = report(importer, "project-review-source", project, image_id, slide)
    assert review["scope"] == "compound_files"
    assert review["coverage"] == "compound_primary_only"
    expected = {companions / f"Data{i:04}.dat" for i in range(19)}
    expected.update({companions / "Index.dat", companions / "Slidedat.ini"})
    assert {Path(member["path"]) for member in review["companions"]} == expected
    assert len(review["companions"]) == len(expected)
    report(importer, "project-adopt-source", project, image_id, slide, review["review_sha256"], adopted)
    original_project = adopted.read_bytes()

    crop = (2570, 7673, 0, 128, 96)
    before = tmp_path / "before.pam"
    report(region, "--project-region", adopted, image_id, *crop, before, "--receipt")
    pixels = before.read_bytes().split(b"ENDHDR\n", 1)[1]
    assert len(pixels) == 128 * 96 * 4 and set(pixels[3::4]) == {255}
    assert len(set(pixels[::4])) > 1

    tile = companions / "Data0000.dat"
    old_tile = tile.rename(tmp_path / "old-tile.dat")
    shutil.copyfile(old_tile, tile)

    refused = tmp_path / "refused.pam"
    result = run(region, "--project-region", adopted, image_id, *crop, refused, "--receipt")
    assert result.returncode == 1 and "differs from saved source verification" in result.stderr, result.stderr
    assert not refused.exists()
    changed = report(importer, "project-review-source", adopted, image_id, slide)
    assert changed["primary_sha256"] == review["primary_sha256"]
    assert changed["comparison"] == "changed_dependencies"
    assert changed["requires_acceptance"] is True
    adopt = ("project-adopt-source", adopted, image_id, slide, changed["review_sha256"], recovered)
    result = run(importer, *adopt)
    assert result.returncode == 2 and "explicit accept_changed" in result.stderr, result.stderr
    assert not recovered.exists()
    report(importer, *adopt, "--accept-changed")
    after = tmp_path / "after.pam"
    report(region, "--project-region", recovered, image_id, *crop, after, "--receipt")
    assert after.read_bytes() == before.read_bytes()
    assert adopted.read_bytes() == original_project

    tile.rename(tmp_path / "replacement-tile.dat")
    missing = tmp_path / "missing.qpx"
    result = run(importer, "project-create", slide, missing)
    assert result.returncode == 2 and "missing or not a regular file" in result.stderr, result.stderr
    assert not missing.exists()


def test_openslide_primary_file_relocation(tmp_path):
    fixture_path = os.environ.get("QUPATHXX_TEST_HURON_TIFF")
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    if not (fixture_path and importer and region):
        pytest.skip("Huron TIFF fixture and both native CLI paths are required")

    fixture = fixture_info("huron_w01")
    assert Path(fixture_path).stat().st_size == fixture["bytes"]
    source = tmp_path / "original.tif"
    shutil.copyfile(fixture_path, source)
    original, verified, destination = (tmp_path / name for name in ("original.qpx", "verified.qpx", "moved.qpx"))
    image_id = report(importer, "project-create", source, original)["image_id"]
    first = report(importer, "project-review-source", original, image_id, source)
    assert first["primary_sha256"] == fixture["sha256"]
    report(importer, "project-adopt-source", original, image_id, source, first["review_sha256"], verified)
    original_project = verified.read_bytes()
    same_source = report(importer, "project-review-source", verified, image_id, source)
    assert same_source["comparison"] == "matching_bytes" and not same_source["requires_acceptance"]

    crop = (252, 252, 0, 128, 96)
    before = tmp_path / "before.pam"
    report(region, "--project-region", verified, image_id, *crop, before, "--receipt")
    pixels = before.read_bytes().split(b"ENDHDR\n", 1)[1]
    assert set(pixels[3::4]) == {255} and len(set(pixels[::4])) > 1

    moved = tmp_path / "moved.tif"
    shutil.copyfile(source, moved)
    source.rename(tmp_path / "original-offline.tif")
    changed = report(importer, "project-review-source", verified, image_id, moved)
    assert changed["coverage"] == "primary_file" and changed["companions"] == []
    assert changed["primary_sha256"] == same_source["primary_sha256"]
    assert changed["primary"]["identity"] != same_source["primary"]["identity"]
    assert changed["comparison"] == "changed_observed_source" and changed["requires_acceptance"]
    adopt = ("project-adopt-source", verified, image_id, moved, changed["review_sha256"], destination)
    refused = run(importer, *adopt)
    assert refused.returncode == 2 and "explicit accept_changed" in refused.stderr, refused.stderr
    assert not destination.exists()
    report(importer, *adopt, "--accept-changed")

    after = tmp_path / "after.pam"
    receipt = report(region, "--project-region", destination, image_id, *crop, after, "--receipt")
    assert Path(receipt["reader_source"]["primary"]["path"]) == moved
    assert after.read_bytes() == before.read_bytes()
    assert verified.read_bytes() == original_project


def test_vms_project_jpeg_companions(tmp_path):
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    if not (importer and region):
        pytest.skip("Both native CLI paths are required")
    image = pytest.importorskip("PIL.Image")
    for name, width, height, phase in (("left.jpg", 128, 96, 0), ("right.jpg", 128, 96, 32),
                                        ("map.jpg", 64, 24, 96), ("macro.jpg", 32, 24, 128)):
        samples = bytes((2 * x + 3 * y + 41 * c + phase) % 256
                        for y in range(height) for x in range(width) for c in range(3))
        image.frombytes("RGB", (width, height), samples).save(
            tmp_path / name, quality=95, subsampling=0, restart_marker_blocks=4)
    source = tmp_path / "authored.vms"
    source.write_text("[Virtual Microscope Specimen]\nNoLayers=1\nNoJpegColumns=2\nNoJpegRows=1\n"
                      "ImageFile=left.jpg\nImageFile(0,1,0)=right.jpg\nImageFile(1,0,0)=ignored.jpg\n"
                      "MapFile=map.jpg\nMacroImage=macro.jpg\nPhysicalWidth=128000\nPhysicalHeight=72000\n",
                      encoding="ascii")
    created, verified, recovered = (tmp_path / name for name in ("source.qpx", "verified.qpx", "recovered.qpx"))
    project = report(importer, "project-create", source, created)
    assert (project["reader"], project["width"], project["height"]) == ("openslide", 256, 96)
    image_id = project["image_id"]
    review = report(importer, "project-review-source", created, image_id, source)
    assert review["scope"] == "compound_files" and review["coverage"] == "compound_primary_only"
    assert [Path(member["path"]).name for member in review["companions"]] == [
        "left.jpg", "macro.jpg", "map.jpg", "right.jpg"]
    report(importer, "project-adopt-source", created, image_id, source, review["review_sha256"], verified)
    before = verified.read_bytes()

    crops = ((112, 12, 0, 32, 24), (64, 16, 2, 16, 12))
    for i, crop in enumerate(crops):
        output = tmp_path / f"before-{i}.pam"
        report(region, "--project-region", verified, image_id, *crop, output, "--receipt")
        pixels = output.read_bytes().split(b"ENDHDR\n", 1)[1]
        assert set(pixels[3::4]) == {255} and len(set(pixels[::4])) > 1

    tile = tmp_path / "right.jpg"
    old_tile = tile.rename(tmp_path / "old-tile.jpg")
    shutil.copyfile(old_tile, tile)
    refused = tmp_path / "refused.pam"
    result = run(region, "--project-region", verified, image_id, *crops[0], refused, "--receipt")
    assert result.returncode == 1 and "differs from saved source verification" in result.stderr, result.stderr
    assert not refused.exists()
    changed = report(importer, "project-review-source", verified, image_id, source)
    assert changed["primary_sha256"] == review["primary_sha256"]
    assert changed["comparison"] == "changed_dependencies" and changed["requires_acceptance"]
    report(importer, "project-adopt-source", verified, image_id, source, changed["review_sha256"],
           recovered, "--accept-changed")
    for i, crop in enumerate(crops):
        output = tmp_path / f"after-{i}.pam"
        report(region, "--project-region", recovered, image_id, *crop, output, "--receipt")
        assert output.read_bytes() == (tmp_path / f"before-{i}.pam").read_bytes()
    assert verified.read_bytes() == before

    renamed = source.with_suffix(".vmu")
    shutil.copyfile(source, renamed)
    renamed_project = tmp_path / "renamed.qpx"
    renamed_id = report(importer, "project-create", renamed, renamed_project)["image_id"]
    renamed_review = report(importer, "project-review-source", renamed_project, renamed_id, renamed)
    assert renamed_review["coverage"] == "primary_file" and renamed_review["companions"] == []


def test_vmu_project_ngr_companions(tmp_path):
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    if not (importer and region):
        pytest.skip("Both native CLI paths are required")

    def codes(x, y, phase):
        return tuple((17 * x + 29 * y + 71 * c + phase) % 4096 for c in range(3))

    def ngr(name, width, height, column_width, phase):
        data = bytearray(struct.pack("<2s2x3I8xI", b"GN", width, height, column_width, 28))
        for column in range(0, width, column_width):
            for y in range(height):
                for x in range(column, column + column_width):
                    data.extend(struct.pack("<3H", *codes(x, y, phase)))
        (tmp_path / name).write_bytes(data)

    def check_crop(project, crop, phase, name):
        x, y, level, width, height = crop
        output = tmp_path / name
        report(region, "--project-region", project, image_id, *crop, output, "--receipt")
        pixels = output.read_bytes().split(b"ENDHDR\n", 1)[1]
        scale = 2 ** level
        expected = bytes(value for row in range(y // scale, y // scale + height)
                         for col in range(x // scale, x // scale + width)
                         for value in (*(sample >> 4 for sample in codes(col, row, phase)), 255))
        assert pixels == expected

    ngr("slide.ngr", 32, 96, 8, 0)
    ngr("map.ngr", 16, 48, 4, 1024)
    source = tmp_path / "authored.vmu"
    source.write_text("[Uncompressed Virtual Microscope Specimen]\nNoLayers=1\nBitsPerPixel=36\n"
                      "PixelOrder=RGB\nImageFile(0)=slide.ngr\nMapFile=map.ngr\n"
                      "PhysicalWidth=16000\nPhysicalHeight=72000\n", encoding="ascii")
    created, verified, recovered = (tmp_path / name for name in ("source.qpx", "verified.qpx", "recovered.qpx"))
    project = report(importer, "project-create", source, created)
    assert (project["reader"], project["width"], project["height"]) == ("openslide", 32, 96)
    image_id = project["image_id"]
    review = report(importer, "project-review-source", created, image_id, source)
    assert review["scope"] == "compound_files" and review["coverage"] == "compound_primary_only"
    assert [Path(member["path"]).name for member in review["companions"]] == ["map.ngr", "slide.ngr"]
    report(importer, "project-adopt-source", created, image_id, source, review["review_sha256"], verified)
    original = verified.read_bytes()
    slide_crop = (6, 61, 0, 12, 7)
    map_crop = (4, 6, 1, 11, 9)
    check_crop(verified, slide_crop, 0, "slide-before.pam")
    check_crop(verified, map_crop, 1024, "map-before.pam")

    ngr("map.ngr", 16, 48, 4, 2048)
    output = tmp_path / "refused.pam"
    result = run(region, "--project-region", verified, image_id, *map_crop, output, "--receipt")
    assert result.returncode == 1 and "differs from saved source verification" in result.stderr, result.stderr
    assert not output.exists()
    changed = report(importer, "project-review-source", verified, image_id, source)
    assert changed["primary_sha256"] == review["primary_sha256"]
    assert changed["comparison"] == "changed_dependencies" and changed["requires_acceptance"]
    report(importer, "project-adopt-source", verified, image_id, source, changed["review_sha256"],
           recovered, "--accept-changed")
    check_crop(recovered, slide_crop, 0, "slide-after.pam")
    check_crop(recovered, map_crop, 2048, "map-after.pam")
    assert verified.read_bytes() == original


@pytest.fixture
def dicom_project_cli(tmp_path):
    fixture = os.environ.get("QUPATHXX_TEST_DICOM_WSI_SERIES")
    manifest = os.environ.get("QUPATHXX_TEST_DICOM_WSI_MANIFEST")
    importer = os.environ.get("QUPATHXX_TEST_FORMAT_IMPORT")
    region = os.environ.get("QUPATHXX_TEST_TIFF_REGION")
    if not (fixture and manifest and importer and region):
        pytest.skip("DICOM WSI source, provider manifest and both native CLI paths are required")

    source = tmp_path / "series"
    source.mkdir()
    for member in ("a_part2.dcm", "other_series.dcm", "z_part1.dcm"):
        shutil.copyfile(Path(fixture) / member, source / member)
    return importer, region, ("--reader-plugins", manifest), source / "z_part1.dcm"


def test_configured_dicom_provider_is_used_automatically(tmp_path, dicom_project_cli):
    importer, region, plugin, primary = dicom_project_cli
    provider = "org.qupathxx.dicom-wsi"
    fallback = tmp_path / "without-plugin.qpx"
    assert report(importer, "project-create", primary, fallback)["reader"] == "openslide"
    explicit = tmp_path / "explicit-openslide.qpx"
    assert report(importer, *plugin, "project-create", primary, explicit, "--reader", "openslide")["reader"] == "openslide"

    project = tmp_path / "automatic.qpx"
    created = report(importer, *plugin, "project-create", primary, project)
    assert created["reader"] == provider
    image_id = created["image_id"]
    verified = report(importer, *plugin, "project-review-source", project, image_id, primary)
    assert verified["scope"] == "compound_files"
    assert [Path(member["path"]).name for member in verified["companions"]] == ["a_part2.dcm"]

    crop = (13, 4, 0, 12, 6)
    automatic, direct, old = (tmp_path / name for name in ("automatic.pam", "direct.pam", "old.pam"))
    saved_receipt = report(region, *plugin, "--project-region", project, image_id, *crop, automatic, "--receipt")
    result = run(region, *plugin, primary, *crop, direct)
    assert result.returncode == 0, result.stderr
    old_receipt = report(region, *plugin, "--project-region", fallback, 1, *crop, old, "--receipt")
    assert (saved_receipt["reader"], old_receipt["reader"]) == (provider, "openslide")
    assert automatic.read_bytes() == direct.read_bytes() == old.read_bytes()

    original = project.read_bytes()
    companion = primary.with_name("a_part2.dcm")
    moved = companion.rename(tmp_path / "old-companion.dcm")
    shutil.copyfile(moved, companion)
    refused = tmp_path / "refused.pam"
    result = run(region, *plugin, "--project-region", project, image_id, *crop, refused, "--receipt")
    assert result.returncode == 1 and "source files changed" in result.stderr, result.stderr
    assert not refused.exists()
    changed = report(importer, *plugin, "project-review-source", project, image_id, primary)
    assert changed["primary_sha256"] == verified["primary_sha256"]
    assert changed["comparison"] == "changed_dependencies" and changed["requires_acceptance"]
    adopted = tmp_path / "adopted.qpx"
    report(importer, *plugin, "project-adopt-source", project, image_id, primary,
           changed["review_sha256"], adopted, "--accept-changed")
    recovered = tmp_path / "recovered.pam"
    report(region, *plugin, "--project-region", adopted, image_id, *crop, recovered, "--receipt")
    assert recovered.read_bytes() == automatic.read_bytes()
    assert project.read_bytes() == original


def write_qupath_dicom(source, primary):
    source.write_text(json.dumps({
        "version": "0.7.0",
        "images": [{"entryID": 1, "imageName": "DICOM WSI", "serverBuilder": {
            "builderType": "uri", "providerClassName": "qupath.lib.images.servers.bioformats.BioFormatsServerBuilder",
            "uri": primary.as_uri(), "args": ["--series", "0"],
            "metadata": {"width": 27, "height": 16, "sizeZ": 1, "sizeT": 1,
                         "pixelCalibration": {"pixelWidth": {"value": 0.42, "unit": "µm"},
                                              "pixelHeight": {"value": 0.63, "unit": "µm"}}},
        }}],
    }), encoding="utf-8")


def test_qupath_migration_automatically_guards_dicom_companions(tmp_path, dicom_project_cli):
    importer, region, plugin, primary = dicom_project_cli
    source = tmp_path / "study.qpproj"
    write_qupath_dicom(source, primary)
    original = source.read_bytes()
    assert report(importer, "qupath-project-preview", source)["images"][0]["reader"] == "openslide"
    args = (*plugin, "qupath-project-preview", source)
    preview = report(importer, *args)
    assert preview["issues"] == [] and preview["images"][0]["reader"] == "org.qupathxx.dicom-wsi"
    explicit = report(importer, *args, "--source-reader", 1, "org.qupathxx.dicom-wsi")
    assert explicit["review_sha256"] == preview["review_sha256"]

    other = primary.with_name("other_series.dcm")
    shutil.copyfile(other.rename(tmp_path / "old-other-series.dcm"), other)
    assert report(importer, *args)["review_sha256"] == preview["review_sha256"]
    companion = primary.with_name("a_part2.dcm")
    shutil.copyfile(companion.rename(tmp_path / "old-companion.dcm"), companion)
    saved = tmp_path / "migrated.qpx"
    import_args = (*plugin, "qupath-project-import", source, saved, "--expect-review")
    stale = run(importer, *import_args, preview["review_sha256"])
    assert stale.returncode == 2 and "review changed" in stale.stderr, stale.stderr
    assert not saved.exists()
    refreshed = report(importer, *args)
    assert refreshed["observed_inputs_sha256"] != preview["observed_inputs_sha256"]
    report(importer, *import_args, refreshed["review_sha256"])
    link = report(importer, *plugin, "project-review-source", saved, 1, primary)
    assert link["scope"] == "compound_files"
    assert [Path(member["path"]).name for member in link["companions"]] == ["a_part2.dcm"]

    output, reference = tmp_path / "reopened.pam", tmp_path / "direct.pam"
    crop = (13, 4, 0, 12, 6)
    report(region, *plugin, "--project-region", saved, 1, *crop, output, "--receipt")
    direct = run(region, primary, *crop, reference)
    assert direct.returncode == 0, direct.stderr
    assert output.read_bytes() == reference.read_bytes()
    assert source.read_bytes() == original


def test_legacy_dicom_link_can_be_upgraded_in_place_in_a_saved_copy(tmp_path, dicom_project_cli):
    importer, region, plugin, primary = dicom_project_cli
    source = tmp_path / "study.qpproj"
    write_qupath_dicom(source, primary)
    legacy = tmp_path / "legacy.qpx"
    report(importer, "qupath-project-import", source, legacy)
    annotations = tmp_path / "annotation.geojson"
    annotations.write_text(json.dumps({"type": "FeatureCollection", "features": [{
        "type": "Feature", "geometry": {"type": "Point", "coordinates": [14, 7]},
        "properties": {"objectType": "annotation", "name": "Retained point"},
    }]}), encoding="utf-8")
    original = tmp_path / "with-annotation.qpx"
    report(importer, "geojson-import", legacy, 1, annotations, original, "--assume-pixels")
    retained_bytes = original.read_bytes()

    flags = (*plugin, "project-review-source", original, 1, primary)
    ordinary = report(importer, *flags)
    review = report(importer, *flags, "--upgrade-dicom-wsi")
    assert review["comparison"] == "changed_implementation" and review["requires_acceptance"]
    assert review["scope"] == "compound_files" and ordinary["scope"] == "primary_file"
    assert review["primary_sha256"] == ordinary["primary_sha256"]
    assert [Path(member["path"]).name for member in review["companions"]] == ["a_part2.dcm"]

    updated = tmp_path / "upgraded.qpx"
    adopt = (*plugin, "project-adopt-source", original, 1, primary, review["review_sha256"], updated)
    wrong_mode = run(importer, *adopt, "--accept-changed")
    assert wrong_mode.returncode == 2 and "review changed" in wrong_mode.stderr, wrong_mode.stderr
    unaccepted = run(importer, *adopt, "--upgrade-dicom-wsi")
    assert unaccepted.returncode == 2 and "explicit accept_changed" in unaccepted.stderr, unaccepted.stderr
    assert not updated.exists()
    report(importer, *adopt, "--upgrade-dicom-wsi", "--accept-changed")

    before_crop, after_crop = tmp_path / "before.pam", tmp_path / "after.pam"
    crop = (13, 4, 0, 12, 6)
    report(region, "--project-region", original, 1, *crop, before_crop, "--receipt")
    reopened = report(region, *plugin, "--project-region", updated, 1, *crop, after_crop, "--receipt")
    assert reopened["reader"] == "org.qupathxx.dicom-wsi"
    assert before_crop.read_bytes() == after_crop.read_bytes()
    with (closing(sqlite3.connect(original.as_uri() + "?mode=ro", uri=True)) as previous,
          closing(sqlite3.connect(updated.as_uri() + "?mode=ro", uri=True)) as upgraded):
        image = "SELECT id,server_x,server_y,cal_x,cal_y FROM images"
        assert previous.execute(image).fetchall() == upgraded.execute(image).fetchall()
        assert upgraded.execute("SELECT cal_x,cal_y FROM images").fetchone() == (0.42, 0.63)
        assert previous.execute("SELECT * FROM objects").fetchall() == upgraded.execute("SELECT * FROM objects").fetchall()

    companion = primary.with_name("a_part2.dcm")
    shutil.copyfile(companion.rename(tmp_path / "old-companion.dcm"), companion)
    refused = tmp_path / "refused.pam"
    stale = run(region, *plugin, "--project-region", updated, 1, *crop, refused, "--receipt")
    assert stale.returncode == 1 and "source files changed" in stale.stderr, stale.stderr
    assert not refused.exists()
    assert original.read_bytes() == retained_bytes
