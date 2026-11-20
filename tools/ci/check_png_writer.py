# SPDX-License-Identifier: AGPL-3.0-only
"""Verify the native scientific grayscale PNG crop against two readers."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import zlib

import numpy as np
from PIL import Image
import tifffile


WRITER = "org.qupathxx.png-gray-writer"
READER = "org.qupathxx.png"


def sha(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def chunks(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    offset = 8
    while offset < len(data):
        size, kind = struct.unpack_from(">I4s", data, offset)
        payload = data[offset+8:offset+8+size]
        crc, = struct.unpack_from(">I", data, offset+8+size)
        assert zlib.crc32(kind+payload) == crc
        yield kind, payload
        offset += 12+size
    assert offset == len(data)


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
    reader = (cli, "--reader-plugins", args.reader_manifest, "--reader", READER)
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
    data = np.arange(2*2*2*205*330, dtype=np.uint16).reshape(2, 2, 2, 205, 330)
    pitches = (.325, .75)
    label = 'μ signal'
    tifffile.imwrite(source, data, ome=True, photometric="minisblack",
                     metadata={"axes": "TZCYX", "Channel": {"Name": ["skip", label]},
                               "PhysicalSizeX": pitches[0], "PhysicalSizeY": pitches[1]})
    project = root / "source.qpx"
    run("project", project_cli, "project-create", source, project, "--reader", "tiff")
    originals = {p: sha(p) for p in (project, source)}
    output = root / "crop.png"
    crop = ("--z", 1, "--time", 1, "--channel", 1, "--channels", 1,
            "--x", 3, "--y", 4, "--width", 321, "--height", 201)
    saved = ("--raw-project", project, 1)
    export = run("uint16", *writer, *saved, output, *crop, "--writer", WRITER)
    assert export["output_bytes"] == output.stat().st_size
    assert export["writer_implementation_sha256"] == provider["implementation_sha256"]
    expected = data[1, 1, 1, 4:205, 3:324]
    records = list(chunks(output))
    assert records[0] == (b"IHDR", struct.pack(">IIBBBBB", 321, 201, 16, 0, 0, 0, 0))
    assert records[-1] == (b"IEND", b"")
    pixels_per_metre = [round(1e6 / pitch) for pitch in pitches]
    assert records[1] == (b"pHYs", struct.pack(">IIB", *pixels_per_metre, 1))
    idat = [payload for kind, payload in records if kind == b"IDAT"]
    assert len(idat) > 4
    unpacked = zlib.decompress(b"".join(idat))
    assert unpacked == b"".join(b"\0" + row.tobytes() for row in expected.astype(">u2"))
    with Image.open(output) as image:
        np.testing.assert_array_equal(np.asarray(image), expected)
        assert image.text["QuPathxx channel"] == label
        assert tuple(float(image.text[f"QuPathxx pitch {axis} um"]) for axis in "XY") == pitches
        provenance = json.loads(image.text["QuPathxx raw crop"])
    assert provenance["crop"] == {"x": 3, "y": 4, "width": 321, "height": 201}
    assert provenance["source_z"] == provenance["source_time"] == provenance["first_channel"] == 1
    assert provenance["project"]["project_sha256"] == originals[project]
    assert provenance["writer_sha256"] == export["writer_implementation_sha256"]
    native = root / "native.npy"
    run("native-readback", *reader, "--raw", output, native)
    native_pixels = np.load(native)
    assert native_pixels.dtype == expected.dtype
    np.testing.assert_array_equal(native_pixels.reshape(expected.shape), expected)

    wide_src, wide_png = root / "wide.tif", root / "wide.png"
    wide = np.arange(2*40003, dtype=np.uint8).reshape(2, 40003)
    tifffile.imwrite(wide_src, wide, photometric="minisblack")
    run("uint8", *writer, "--raw", wide_src, wide_png, "--writer", WRITER)
    with Image.open(wide_png) as image:
        np.testing.assert_array_equal(np.asarray(image), wide)
        assert "dpi" not in image.info and all("pitch" not in name for name in image.text)

    partial, partial_png = root / "partial.ome.tif", root / "partial.png"
    tifffile.imwrite(partial, np.array([[17, 32]], dtype=np.uint8), ome=True,
                     photometric="minisblack", metadata={"axes": "YX", "PhysicalSizeX": .325})
    run("one-axis-calibration", *writer, "--raw", partial, partial_png, "--writer", WRITER)
    with Image.open(partial_png) as image:
        assert "dpi" not in image.info
        assert float(image.text["QuPathxx pitch X um"]) == .325
        assert "QuPathxx pitch Y um" not in image.text

    signed = root / "signed.tif"
    tifffile.imwrite(signed, np.array([[-1, 2]], dtype=np.int16), photometric="minisblack")
    refused = root / "refused.png"
    run("unsupported-dtype", *writer, "--raw", signed, refused, "--writer", WRITER,
        expected="requires UInt8 or UInt16")
    run("multichannel", *writer, *saved, refused, "--channels", 2, "--writer", WRITER,
        expected="requires exactly one channel")
    run("invalid-crop", *writer, *saved, refused, "--x", -1, "--width", 4, "--height", 4,
        "--writer", WRITER, expected="requires a complete valid crop")
    run("missing-provider", cli, *saved, refused, *crop, "--writer", WRITER, expected="provider is not admitted")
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
