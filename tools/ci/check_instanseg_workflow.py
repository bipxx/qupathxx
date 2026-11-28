"""Exercise the opt-in native label CLI with a pinned, separately staged model."""

import argparse
import hashlib
import json
import shutil
import subprocess
from pathlib import Path


def invoke(command, *, failure=None):
    result = subprocess.run(command, text=True, capture_output=True, timeout=90)
    if failure is None:
        if result.returncode:
            raise RuntimeError(f"{command}: {result.stderr}")
        return result.stdout
    if result.returncode != 1 or failure not in result.stderr or result.stdout:
        raise RuntimeError(f"Expected {failure!r}: {result}")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--labels", required=True, type=Path)
    parser.add_argument("--fixture", required=True, type=Path)
    parser.add_argument("--model", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir()
    labels = args.labels.resolve()
    fixture = args.fixture.resolve()
    weights = root / "instanseg.pt"
    shutil.copyfile(args.model.resolve(), weights)
    input_project, output_project = root / "input.qpx", root / "result.qpx"
    raster = root / "result.qpl"
    invoke([fixture, "seed", root])
    input_sha = sha256(input_project)
    tiff_sha = sha256(root / "nuclei.ome.tif")
    create = [labels, "--instanseg", input_project, output_project,
              "--image", "1", "--roi", "1", "--model", weights]
    report = json.loads(invoke(create))
    assert report["method"] == "instanseg" and report["published_objects"] == 4
    record = report["record"]
    verify = [labels, "--verify-labels", output_project, "--image", "1", "--record", record]
    replay = json.loads(invoke(verify))
    for key in ("record", "input_sha256", "raster_sha256", "method", "regions"):
        assert replay[key] == report[key], key
    invoke([labels, "--export-labels", output_project, raster,
            "--image", "1", "--record", record, "--format", "raster"])
    checked_record, checked_raster, foreground = invoke([fixture, "verify", root]).split()
    assert checked_record == record and checked_raster == report["raster_sha256"]
    assert int(foreground) > 0
    refused = root / "refused.qpx"
    invalid_roi = [labels, "--instanseg", input_project, refused,
                   "--image", "1", "--roi", "2", "--model", weights]
    invoke(invalid_roi, failure="pixel-aligned rectangle")
    wrong_weights = root / "wrong.pt"
    wrong_weights.write_bytes(b"not the admitted model")
    invalid_weights = [labels, "--instanseg", input_project, refused,
                       "--image", "1", "--roi", "1", "--model", wrong_weights]
    invoke(invalid_weights, failure="weights differ")
    assert not refused.exists()
    with weights.open("r+b") as handle:
        first = handle.read(1)
        assert first
        handle.seek(0)
        handle.write(bytes((first[0] ^ 1,)))
    try:
        invoke(verify, failure="weights differ")
    finally:
        with weights.open("r+b") as handle:
            handle.write(first)
    assert sha256(input_project) == input_sha and sha256(root / "nuclei.ome.tif") == tiff_sha
    print(json.dumps({"record": record, "input_sha256": report["input_sha256"],
                      "raster_sha256": checked_raster, "foreground_pixels": int(foreground),
                      "regions": report["regions"], "published_objects": report["published_objects"]}))


if __name__ == "__main__":
    main()
