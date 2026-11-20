# SPDX-License-Identifier: AGPL-3.0-only
"""Verify RGB crop sample order, exact bit depth and metadata with two readers."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import zlib

from check_png_writer import chunks, sha
import numpy as np
from PIL import Image
import tifffile


WRITER = "org.qupathxx.png-rgb-writer"
READER = "org.qupathxx.png"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin", "writer_manifest", "reader_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    root = args.output / "保存"
    root.mkdir(parents=True)
    cli = args.bin / "qupathxx_region.exe"
    project_cli = args.bin / "qupathxx_format_import.exe"
    writer = (cli, "--format-plugins", args.writer_manifest)
    reader = ("--reader-plugins", args.reader_manifest)
    checks = {}

    def run(label, *command, expected=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout+result.stderr, encoding="utf8")
        assert result.returncode == (2 if expected else 0), (label, result.returncode, result.stderr)
        if expected:
            assert expected in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalogue = run("catalogue", project_cli, "--format-plugins", args.writer_manifest, "catalog")
    provider, = catalogue["providers"]
    assert provider["provider_id"] == WRITER and provider["domain"] == "image-write" and not catalogue["diagnostics"]
    source = root / "source.ome.tif"
    y, x = np.indices((205, 330))
    planes = np.stack(((x+123*y) % 65536, (2*x+443*y+433) % 65536, (663*x+11*y+8194) % 65536))
    data = np.zeros((2, 2, 3, 205, 330), dtype=np.uint16)
    data[1, 1] = planes
    tifffile.imwrite(source, data, ome=True, photometric="minisblack",
                     metadata={"axes": "TZCYX", "Channel": {"Name": ["Red", "Green", "Blue"]},
                               "PhysicalSizeX": .325, "PhysicalSizeY": .75})
    project = root / "source.qpx"
    run("project", project_cli, "project-create", source, project, "--reader", "tiff")
    originals = {p: sha(p) for p in (project, source)}
    output = root / "rgb16.png"
    crop = ("--z", 1, "--time", 1, "--channels", 3, "--x", 3, "--y", 4, "--width", 321, "--height", 201)
    saved = ("--raw-project", project, 1)
    report = run("rgb16", *writer, *saved, output, *crop, "--writer", WRITER)
    assert report["output_bytes"] == output.stat().st_size
    assert report["writer_implementation_sha256"] == provider["implementation_sha256"]
    expected = np.moveaxis(data[1, 1, :, 4:205, 3:324], 0, -1)
    records = list(chunks(output))
    assert records[0] == (b"IHDR", struct.pack(">IIBBBBB", 321, 201, 16, 2, 0, 0, 0))
    assert records[-1] == (b"IEND", b"")
    assert records[1] == (b"pHYs", struct.pack(">IIB", round(1e6/.325), round(1e6/.75), 1))
    assert {kind for kind, _ in records} == {b"IHDR", b"pHYs", b"iTXt", b"IDAT", b"IEND"}
    idat = [payload for kind, payload in records if kind == b"IDAT"]
    assert len(idat) > 5
    assert zlib.decompress(b"".join(idat)) == b"".join(b"\0" + row.tobytes() for row in expected.astype(">u2"))
    with Image.open(output) as image:
        assert image.mode == "RGB"
        assert float(image.text["QuPathxx pitch X um"]) == .325
        assert float(image.text["QuPathxx pitch Y um"]) == .75
        provenance = json.loads(image.text["QuPathxx raw crop"])
    assert provenance["crop"] == {"x": 3, "y": 4, "width": 321, "height": 201}
    assert provenance["source_z"] == provenance["source_time"] == 1
    assert provenance["first_channel"] == 0
    assert provenance["project"]["project_sha256"] == originals[project]
    assert provenance["writer_sha256"] == report["writer_implementation_sha256"]
    native = root / "native.npy"
    run("native-readback", cli, *reader, "--reader", READER, "--raw", output, native, "--channels", 3)
    native_pixels = np.load(native)
    assert native_pixels.dtype == expected.dtype
    np.testing.assert_array_equal(native_pixels, expected)

    rgb8_source, rgb8_result = root / "rgb8-source.png", root / "rgb8.png"
    rgb8 = np.arange(2*16003*3, dtype=np.uint8).reshape(2, 16003, 3)
    Image.fromarray(rgb8).save(rgb8_source)
    run("rgb8", *writer, *reader, "--reader", READER, "--raw", rgb8_source, rgb8_result,
        "--channels", 3, "--writer", WRITER)
    with Image.open(rgb8_result) as image:
        assert image.mode == "RGB" and "dpi" not in image.info
        np.testing.assert_array_equal(np.asarray(image), rgb8)

    refused = root / "refused.png"
    for case, names in (("fluorescence", ["DAPI", "FITC", "TRITC"]), ("reordered", ["Blue", "Red", "Green"])):
        img = root / f"{case}.ome.tif"
        tifffile.imwrite(img, data[1, 1, :, :2, :3], ome=True, photometric="minisblack",
                         metadata={"axes": "CYX", "Channel": {"Name": names}})
        run(case, *writer, "--raw", img, refused, "--channels", 3, "--writer", WRITER,
            expected="requires ordered Red, Green and Blue")
    signed = root / "signed.ome.tif"
    tifffile.imwrite(signed, data[1, 1, :, :2, :3].astype(np.int16), ome=True, photometric="minisblack",
                     metadata={"axes": "CYX", "Channel": {"Name": ["Red", "Green", "Blue"]}})
    run("signed", *writer, "--raw", signed, refused, "--channels", 3, "--writer", WRITER,
        expected="requires UInt8 or UInt16")
    run("wrong-count", *writer, *saved, refused, "--channels", 2, "--writer", WRITER,
        expected="requires exactly three channels")
    run("invalid-crop", *writer, *saved, refused, "--x", -1, "--width", 4, "--height", 4,
        "--channels", 3, "--writer", WRITER, expected="requires a complete valid crop")
    digest = sha(output)
    run("existing", *writer, *saved, output, *crop, "--writer", WRITER, expected="nothing was replaced")
    run("protect-source", *writer, *saved, source, *crop, "--writer", WRITER, expected="output must not replace")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(output) == digest and {p: sha(p) for p in originals} == originals
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "pillow_version": Image.__version__}))


if __name__ == "__main__":
    main()
