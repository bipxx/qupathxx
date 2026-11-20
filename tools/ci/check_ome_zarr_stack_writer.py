# SPDX-License-Identifier: AGPL-3.0-only
"""Check exact TCZYX crop order, calibration and saved-project reopen."""

import argparse
import json
from pathlib import Path
import subprocess

from check_ome_zarr_writer import sha
import numpy as np
import tifffile
import zarr


WRITER = "org.qupathxx.ome-zarr-stack-writer"
READER = "org.qupathxx.ngff05"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "writer_manifest", "reader_manifest", "directory_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    cli, project_cli = (args.bin / name for name in ("qupathxx_region.exe", "qupathxx_format_import.exe"))
    read = ("--reader-plugins", args.reader_manifest)
    manifest = ("--format-plugins", args.writer_manifest)
    write = (cli, *manifest)
    checks = {}

    def run(label, *command, expected=None):
        proc = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / (label + ".log")).write_text(proc.stdout + proc.stderr, encoding="utf8")
        assert proc.returncode == (2 if expected else 0), (label, proc.returncode, proc.stderr)
        if expected:
            assert expected in proc.stderr, (label, proc.stderr)
        checks[label] = proc.returncode
        return json.loads(proc.stdout) if proc.stdout else None

    catalog = run("catalogue", project_cli, *manifest, "catalog")
    provider, = catalog["providers"]
    assert not catalog["diagnostics"] and provider["provider_id"] == WRITER and provider["abi"] == 3

    source = root / "source.ome.tif"
    names = ["Unused", "DNA μ", "Antibody β"]
    shape = (4, 4, 3, 108, 132)
    data = np.arange(np.prod(shape), dtype="<u2").reshape(shape)
    tifffile.imwrite(source, data, ome=True, photometric="minisblack", metadata={
        "axes": "TZCYX", "Channel": {"Name": names}, "PhysicalSizeX": .325, "PhysicalSizeY": .75,
        "PhysicalSizeZ": 1.25, "PhysicalSizeZUnit": "µm", "TimeIncrement": 2.5, "TimeIncrementUnit": "s",
    })
    project = root / "source.qpx"
    run("project", project_cli, "project-create", source, project, "--reader", "tiff")
    original = {path: sha(path) for path in (source, project)}
    out = root / "stack.ome.zarr"
    saved = ("--raw-project", project, 1)
    crop = ("--z", 1, "--z-count", 3, "--time", 1, "--time-count", 2,
            "--channel", 1, "--channels", 2, "--x", 3, "--y", 4, "--width", 101, "--height", 91)
    report = run("export", *write, *saved, out, *crop, "--writer", WRITER)
    group = zarr.open_group(out, mode="r")
    array = group["0"]
    expected = data[1:3, 1:4, 1:3, 4:95, 3:104].transpose(0, 2, 1, 3, 4)
    assert array.shape == expected.shape and array.chunks == (1, 1, 1, 81, 101)
    assert array.metadata.dimension_names == ("t", "c", "z", "y", "x")
    np.testing.assert_array_equal(array[:], expected)
    attrs = group.attrs.asdict()
    assert attrs["qpx_channel_names"] == names[1:]
    scale, = attrs["ome"]["multiscales"]
    assert [axis["unit"] for axis in scale["axes"] if "unit" in axis] == ["second", "micrometer", "micrometer", "micrometer"]
    assert scale["datasets"][0]["coordinateTransformations"] == [{"type": "scale", "scale": [2.5, 1, 1.25, .75, .325]}]
    provenance = json.loads(attrs["qpx_raw_region"])
    assert provenance["source_z"] == provenance["source_time"] == provenance["first_channel"] == 1
    assert provenance["source_z_count"] == report["z_count"] == 3
    assert provenance["source_time_count"] == report["time_count"] == 2
    assert provenance["source_z_origin_um"] == 1.25 and provenance["source_time_origin_seconds"] == 2.5
    assert provenance["project"]["project_sha256"] == original[project]
    assert report["valid_pixels"] == expected.shape[0] * expected.shape[2] * 91 * 101
    members = {path: sha(path) for path in out.rglob("*") if path.is_file()}
    assert len(members) == 26 and report["output_bytes"] == sum(p.stat().st_size for p in members)

    linked = root / "linked.qpx"
    run("link-stack", project_cli, *read, "project-create", out, linked, "--reader", READER)
    for time, z in ((0, 0), (1, 2)):
        native = root / f"native-{time}-{z}.npy"
        run(f"native-{time}-{z}", cli, *read, "--raw-project", linked, 1, native,
            "--time", time, "--z", z, "--channels", 2)
        np.testing.assert_array_equal(np.load(native), np.moveaxis(expected[time, :, z], 0, -1))

    refused = root / "refused.ome.zarr"
    run("range", *write, *saved, refused, "--z", 3, "--z-count", 2, "--writer", WRITER,
        expected="range exceeds the source axes")
    run("time-range", *write, *saved, refused, "--time", 3, "--time-count", 2, "--writer", WRITER,
        expected="range exceeds the source axes")
    run("legacy-writer", cli, "--format-plugins", args.directory_manifest, *saved, refused, "--z-count", 2,
        "--writer", "org.qupathxx.ome-zarr-directory-writer", expected="supports one Z/time plane")
    run("no-writer", cli, *saved, refused, "--z-count", 2, expected="counts require an image stack writer")
    run("existing", *write, *saved, out, *crop, "--writer", WRITER, expected="nothing was replaced")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert {path: sha(path) for path in members} == members and {path: sha(path) for path in original} == original
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "zarr_version": zarr.__version__}))


if __name__ == "__main__":
    main()
