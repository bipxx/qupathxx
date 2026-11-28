# SPDX-License-Identifier: AGPL-3.0-only
"""Compare a native OpenSlide project replay with a QuPath 0.7.0 reference."""

import argparse
from contextlib import closing
from hashlib import file_digest, sha256
import json
from pathlib import Path
import sqlite3
import subprocess


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "slide", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()

    fixtures = Path(__file__).resolve().parents[2] / "tests/fixtures"
    contract = json.loads((fixtures / "manifest.json").read_bytes())["qupath_openslide_project"]
    fixture = fixtures.parent.parent / contract["path"]
    assert digest(args.slide) == contract["source_sha256"]
    for name, expected in contract["files"].items():
        assert digest(fixture / name) == expected, name

    args.output.mkdir(parents=True)
    host = args.bin / "qupathxx_format_import.exe"
    region = args.bin / "qupathxx_region.exe"
    original = fixture / "project/project.qpproj"
    references = json.loads((fixture / "reference.json").read_bytes())
    overrides = [part for ref in references for part in ("--source", ref["entry"], args.slide)]

    def run(name, *command, expected_code=0):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (args.output / f"{name}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == expected_code, (name, result.returncode, result.stderr)
        return result

    preview = json.loads(run("preview", host, "qupath-project-preview", original, *overrides).stdout)
    assert not preview["issues"], preview
    native = args.output / "imported.qpxproj"
    stale = args.output / "stale.qpxproj"
    failed = run("stale-review", host, "qupath-project-import", original, stale, *overrides,
                 "--expect-review", "0" * 64, expected_code=2)
    assert "review" in failed.stderr and not stale.exists()
    saved = json.loads(run("import", host, "qupath-project-import", original, native, *overrides,
                           "--expect-review", preview["review_sha256"]).stdout)
    assert saved["state"] == "saved" and saved["images"] == preview["images"] and not saved["issues"]

    for image, ref in zip(saved["images"], references, strict=True):
        assert image["available"] and image["reader"].startswith("openslide-full-v1:") and image["objects"] == 1
        assert image["source_id"] == ref["entry"] and image["source_object_ids"] == [ref["annotation_id"]]
        native_id = image["native_id"]
        with closing(sqlite3.connect(native.as_uri() + "?mode=ro", uri=True)) as db:
            row = db.execute("SELECT width,height,cal_x,cal_y FROM images WHERE id=?", (str(native_id),)).fetchone()
        assert row == (ref["width"], ref["height"], *ref["pitch"]), row

        x, y, width, height = ref["crop"]
        crop = args.output / f"crop-{native_id}.pam"
        run(crop.stem, region, "--project-region", native, native_id, x, y, 0, width, height, crop)
        header, rgba = crop.read_bytes().split(b"ENDHDR\n", 1)
        assert header.splitlines() == [b"P7", f"WIDTH {width}".encode(), f"HEIGHT {height}".encode(),
                                       b"DEPTH 4", b"MAXVAL 255", b"TUPLTYPE RGB_ALPHA"]
        assert len(rgba) == width * height * 4 and set(rgba[3::4]) == {255}
        rgb = b"".join(rgba[i:i + 3] for i in range(0, len(rgba), 4))
        assert len(set(rgba[::4])) > 1 and sha256(rgb).hexdigest() == ref["rgb_sha256"]

        geojson = args.output / f"annotation-{native_id}.geojson"
        run(geojson.stem, host, "geojson-export", native, native_id, geojson)
        feature, = json.loads(geojson.read_bytes())["features"]
        assert str(feature["id"]) == str(image["imported_object_ids"][0])
        assert feature["properties"]["name"] == ref["name"]
        assert feature["properties"]["measurements"]["Reviewed area"] == ref["area"]
        assert feature["geometry"]["qupathxx"]["bounds"] == ref["bounds"]

    icc = args.output / "icc.qpproj"
    source_project = json.loads(original.read_bytes())
    source_project["images"] = source_project["images"][:1]
    source_project["images"][0]["serverBuilder"]["args"] = ["--icc-profile"]
    icc.write_text(json.dumps(source_project), encoding="utf8")
    rejected = json.loads(run("icc-preview", host, "qupath-project-preview", icc, *overrides[:3]).stdout)
    issue, = rejected["issues"]
    assert issue["code"] == "unsupported_builder" and "unsupported image server arguments" in issue["message"]
    assert not rejected["images"][0]["available"]
    for name, expected in contract["files"].items():
        assert digest(fixture / name) == expected, name
    print(f"Passed: {len(references)} exact OpenSlide project replays, stale review and ICC refusal")


if __name__ == "__main__":
    main()
