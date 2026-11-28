# SPDX-License-Identifier: AGPL-3.0-only
"""Verify reviewed dearraying on the linked CC BY 4.0 slide 200432.svs."""

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import subprocess


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def cores(path):
    lines = path.read_text(encoding="utf-8").splitlines()
    start = next(i for i, row in enumerate(lines) if row.startswith("Core name\t"))
    return list(csv.DictReader(lines[start:], delimiter="\t"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("bin", "slide", "reference", "output"):
        parser.add_argument(argument, type=lambda p: Path(p).resolve())
    args = parser.parse_args()
    ref = json.loads(args.reference.read_bytes())
    assert digest(args.slide) == ref["source_sha256"]
    args.output.mkdir()
    output = args.output
    checks = []

    def run(name, exe, *arguments, error=None):
        command = [args.bin / f"qupathxx_{exe}.exe", *map(str, arguments)]
        result = subprocess.run(command, capture_output=True, encoding="utf8", timeout=45)
        (output / f"{name}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (1 if error else 0), (name, result.returncode, result.stderr)
        if error:
            assert error in result.stderr, (name, result.stderr)
        checks.append(name)
        return json.loads(result.stdout) if result.stdout else None

    project = output / "original.qpxproj"
    run("link", "format_import", "project-create", args.slide, project, "--reader", "openslide")
    project_digest = digest(project)
    rows = ref["centers_preview_pixels"]
    max_w, max_h = ref["preview_bounds"]
    cw, ch = ref["core_dimensions_slide_pixels"]
    flags = ("--image", 1, "--rows", len(rows), "--columns", len(rows[0]),
             "--core-width", cw, "--core-height", ch, "--preview-width", max_w, "--preview-height", max_h,
             "--review")
    refused = output / "refused.qptma"
    run("whole-slide-refusal", "batch", "--detect-tma", project, refused, *flags,
        error="TMA candidate count exceeds requested grid")
    preview_w, preview_h = ref["preview_dimensions"]
    run("invalid-window", "batch", "--detect-tma", project, refused, *flags,
        "--preview-window", f"0,0,{preview_w},{preview_h + 1}", error="window lies outside the resolved thumbnail")
    window = ",".join(map(str, ref["preview_window"]))
    if "max_fit_error" in ref:
        run("default-fit-refusal", "batch", "--detect-tma", project, refused, *flags,
            "--preview-window", window, error="requested rows/columns are ambiguous")
        flags += ("--max-fit-error", ref["max_fit_error"])
    if "clipped_preview_window" in ref:
        clipped = ",".join(map(str, ref["clipped_preview_window"]))
        run("clipped-window-refusal", "batch", "--detect-tma", project, refused, *flags,
            "--preview-window", clipped, error="inferred core has insufficient valid support")
    assert not refused.exists()
    proposal = output / "panel.qptma"
    report = run("proposal", "batch", "--detect-tma", project, proposal, *flags, "--preview-window", window)
    assert report["preview_window"] == ref["preview_window"]
    records = cores(proposal)
    assert len(records) == len(rows) * len(rows[0])
    image_w, image_h = ref["slide_dimensions"]
    errors = []
    missing = []
    for i, row in enumerate(rows):
        for j, (x, y) in enumerate(row):
            core = records[i * len(row) + j]
            assert core["Core name"] == f"{chr(65 + i)}-{j + 1}"
            center_x = (float(core["X"]) + float(core["Width"]) / 2) * preview_w / image_w
            center_y = (float(core["Y"]) + float(core["Height"]) / 2) * preview_h / image_h
            errors.append(math.hypot(center_x - x, center_y - y))
            if core["Present"] == "false":
                missing.append([i + 1, j + 1])
    assert max(errors) <= ref["center_tolerance_preview_pixels"], max(errors)
    assert missing == ref["visibly_empty"], missing
    saved = output / "panel.qpxproj"
    run("apply", "batch", "--import-qptma", project, proposal, saved, "--image", 1,
        "--expect-review", report["review_sha256"])
    replay = output / "reopened.qptma"
    run("reopen", "batch", "--export-qptma", saved, replay, "--image", 1)
    assert cores(replay) == records
    assert digest(project) == project_digest and digest(args.slide) == ref["source_sha256"]
    print(json.dumps({"passed": True, "checks": checks, "observed_candidates": report["candidates"],
                      "total_slots": len(records), "missing": missing, "max_error_preview_pixels": max(errors),
                      "proposal_sha256": digest(proposal), "slide_sha256": ref["source_sha256"]}))


if __name__ == "__main__":
    main()
