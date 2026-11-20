# SPDX-License-Identifier: AGPL-3.0-only
"""Verify native label CLI delivery against the synthetic NGFF 0.5 fixture."""

import argparse
import csv
import json
import os
from pathlib import Path
import subprocess

from stage_ngff_labels import encoded, file_sha, load


def validate(runtime, fixture, project, work):
    runtime, fixture, project, work = (path.resolve() for path in (runtime, fixture, project, work))
    work.mkdir(parents=True)
    store = fixture / "image.ome.zarr"
    image_manifest = runtime / "ngff05-reader-plugins.json"
    label_manifest = runtime / "ngff05-label-reader-plugins.json"
    workflow_manifest = runtime / "ngff05-label-workflow-plugins.json"
    manifests = [image_manifest, label_manifest, workflow_manifest]
    assert load(workflow_manifest) == {
        "schema": "qpx.reader-plugins/1",
        "plugins": load(image_manifest)["plugins"] + load(label_manifest)["plugins"],
    }
    exe = runtime / "qupathxx_labels.exe"
    output = work / "import.qpx"
    receipt_path = work / "results.json"
    expected_members = load(fixture / "producer.json")["store_member_sha256"]
    project_sha = file_sha(project)
    members = lambda: {p.relative_to(store).as_posix(): file_sha(p)
                       for p in store.rglob("*") if p.is_file()}
    if members() != expected_members:
        raise ValueError("Synthetic store differs from the pinned producer receipt")
    runtime_hashes = {name: file_sha(runtime / name) for name in
                      ("qupathxx_labels.exe", "qpx_ngff05_labels_plugin.dll", "qpx_ngff05_plugin.dll",
                       "libopenslide-1.dll", "geos.dll", "geos_c.dll")}
    result = {"passed": False, "runtime_sha256": runtime_hashes,
              "manifest_sha256": {path.name: file_sha(path) for path in manifests},
              "producer_sha256": file_sha(fixture / "producer.json"), "commands": {}}
    windows = Path(os.environ["SystemRoot"])
    env = {**os.environ, "PATH": os.pathsep.join(map(str, (windows / "System32", windows)))}

    def run(name, *args, expected=0, selected=workflow_manifest):
        command = [str(part) for part in (exe, "--reader-plugins", selected, *args)]
        proc = subprocess.run(command, cwd=work, env=env, capture_output=True, encoding="utf-8", timeout=90)
        result["commands"][name] = {"argv": command, "returncode": proc.returncode,
                                    "stdout": proc.stdout, "stderr": proc.stderr}
        receipt_path.write_bytes(encoded(result))
        if proc.returncode != expected:
            raise RuntimeError(f"{name}: expected exit {expected}, got {proc.returncode}: {proc.stderr}")
        return json.loads(proc.stdout) if expected == 0 else proc.stderr

    image = ("--image", 1)
    area = ("--roi", 1, "--channels", 1)
    target = run("target", "--label-input", project, *image, *area)
    imported = run("import", "--import-ngff-label-mask", project, output, *image, *area,
                   "--mask-directory", store, "--label-group", "labels/explicit", "--reference-group", ".",
                   "--origin", "authored", "--author", "Fresh process validation",
                   "--input-sha256", target["input_sha256"])
    assert imported["regions"] == imported["published_objects"] == 3
    record = ("--record", imported["record"])
    run("replay", "--verify-labels", output, *image, *record)
    table, archive = work / "results.csv", work / "results.qplm"
    run("csv", "--export-labels", output, table, *image, *record, "--format", "csv")
    run("archive", "--export-labels", output, archive, *image, *record, "--format", "raster")
    with table.open(encoding="utf-8", newline="") as stream:
        rows = list(csv.reader(stream))
    assert len(rows) == 4 and "46001" in rows[-1] and "158.5" in rows[-1], rows
    refused = run("missing-label-provider", "--verify-labels", output, *image, *record,
                  expected=1, selected=image_manifest)
    assert "configured org.qupathxx.ngff05-labels" in refused, refused
    assert file_sha(project) == project_sha and members() == expected_members
    result.update(passed=True, record=imported["record"],
                  output_sha256={path.name: file_sha(path) for path in (output, table, archive)})
    receipt_path.write_bytes(encoded(result))
    print("Native label import, replay, CSV/QPLM1 export and missing-provider refusal passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("runtime", "fixture", "project", "work"):
        parser.add_argument(f"--{arg}", type=Path, required=True)
    args = parser.parse_args()
    validate(args.runtime, args.fixture, args.project, args.work)
