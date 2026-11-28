# SPDX-License-Identifier: AGPL-3.0-only
"""Verify the native scientific grayscale PNG crop against two readers."""

import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import struct
import sqlite3
import subprocess
import zlib

import numpy as np
from PIL import Image
import tifffile


WRITER = "org.qupathxx.png-gray-writer"
READER = "org.qupathxx.png"
INDEXED_WRITER = "org.qupathxx.png-indexed-writer"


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
    parser.add_argument("--indexed-manifest", type=lambda path: Path(path).resolve())
    parser.add_argument("--legacy-reader", type=lambda path: Path(path).resolve())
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
    indexed = root / "indexed-source.png"
    indices = (np.indices((8, 12)).sum(axis=0) % 4).astype(np.uint8)
    palette = np.zeros((256, 3), dtype=np.uint8)
    palette[:4] = [[250, 250, 250], [15, 80, 225], [40, 200, 30], [230, 18, 80]]
    with Image.frombytes("P", (12, 8), indices.tobytes()) as image:
        image.putpalette(palette.ravel().tolist())
        image.save(indexed)
    run("indexed-png-refuse", cli, "--reader-plugins", args.reader_manifest,
        "--format-plugins", args.writer_manifest, "--reader", READER, "--raw", indexed, refused,
        "--width", 6, "--height", 4, "--writer", WRITER, expected="cannot preserve the indexed source palette")
    indexed_raw = root / "indexed-raw.npy"
    run("indexed-png-raw", *reader, "--raw", indexed, indexed_raw, "--width", 6, "--height", 4)
    np.testing.assert_array_equal(np.load(indexed_raw)[..., 0], indices[:4, :6], strict=True)
    indexed_project = root / "indexed-source.qpx"
    run("indexed-png-link", project_cli, "--reader-plugins", args.reader_manifest, "project-create", indexed,
        indexed_project, "--reader", READER)
    indexed_display = root / "indexed-display.pam"
    run("indexed-png-display", cli, "--reader-plugins", args.reader_manifest, "--project-region", indexed_project,
        1, 0, 0, 0, 6, 4, indexed_display)
    rgba = np.concatenate((palette[indices[:4, :6]], np.full((4, 6, 1), 255, dtype=np.uint8)), axis=2)
    assert indexed_display.read_bytes().split(b"ENDHDR\n", 1)[1] == rgba.tobytes()
    if args.indexed_manifest:
        check_indexed_roundtrip(run, root, cli, project_cli, args)
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(output) == digest and {p: sha(p) for p in originals} == originals
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "pillow_version": Image.__version__}))


def check_indexed_roundtrip(run, root, cli, project_cli, args):
    writer = ("--format-plugins", args.indexed_manifest)
    read = ("--reader-plugins", args.reader_manifest)
    catalog = run("indexed-roundtrip-catalog", project_cli, *writer, "catalog")
    admitted, = catalog["providers"]
    assert admitted["provider_id"] == INDEXED_WRITER and not catalog["diagnostics"]
    assert admitted["module_sha256"] == sha(args.indexed_manifest.with_name("qpx_png_indexed_writer.dll"))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    refused = root / "indexed-legacy-refused.png"
    for depth, width, count in ((1, 13, 2), (2, 8205, 4), (4, 19, 9), (8, 33013, 17)):
        label = f"indexed-{depth}bit"
        height = 4
        indices = ((np.indices((height, width)).sum(axis=0) +
                    np.arange(height)[:, None]) % count).astype(np.uint8)
        palette = bytes((i * 37 + 11) % 256 for i in range(count * 3))
        alpha = b"" if depth == 8 else bytes((i * 71) % 256 for i in range(count - 1))
        per_byte = 8 // depth
        padded = np.pad(indices, ((0, 0), (0, (-width) % per_byte)))
        shift = np.arange(per_byte - 1, -1, -1, dtype=np.uint8) * depth
        packed = np.bitwise_or.reduce(padded.reshape(height, -1, per_byte) << shift, axis=2)
        source = root / f"{label}.png"
        payload = b"".join(b"\0" + row.tobytes() for row in packed)
        ihdr = struct.pack(">IIBBBBB", width, height, depth, 3, 0, 0, 0)
        phys = struct.pack(">IIB", 4000000, 2000000, 1)
        source.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"pHYs", phys) +
                           chunk(b"PLTE", palette) + (chunk(b"tRNS", alpha) if alpha else b"") +
                           chunk(b"IDAT", zlib.compress(payload)) + chunk(b"IEND", b""))
        project = root / f"{label}.qpx"
        run(f"{label}-link", project_cli, *read, "project-create", source, project, "--reader", READER)
        with closing(sqlite3.connect(project)) as db, db:
            db.execute("UPDATE images SET cal_x=0.8, cal_y=1.6 WHERE id=1")
        crop = ("--x", 1, "--y", 1, "--width", width - 2, "--height", 2)
        expected = indices[1:3, 1:-1]
        with Image.open(source) as image:
            rgba = np.asarray(image.convert("RGBA"))[1:3, 1:-1].copy()
        for mode, route, ppm in (
            ("direct", ("--reader", READER, "--raw", source), (4000000, 2000000)),
            ("saved", ("--raw-project", project, 1), (1250000, 625000)),
        ):
            out = root / f"{label}-{mode}.png"
            run(f"{label}-{mode}", cli, *read, *writer, *route, out, *crop, "--writer", INDEXED_WRITER)
            records = list(chunks(out))
            assert records[0] == (b"IHDR", struct.pack(">IIBBBBB", width - 2, 2, depth, 3, 0, 0, 0))
            assert [value for kind, value in records if kind == b"PLTE"] == [palette]
            assert [value for kind, value in records if kind == b"tRNS"] == ([alpha] if alpha else [])
            assert (b"pHYs", struct.pack(">IIB", *ppm, 1)) in records
            with Image.open(out) as image:
                assert image.mode == "P"
                np.testing.assert_array_equal(np.asarray(image), expected, strict=True)
                np.testing.assert_array_equal(np.asarray(image.convert("RGBA")), rgba, strict=True)
            native = root / f"{label}-{mode}.npy"
            run(f"{label}-{mode}-reopen", cli, *read, "--reader", READER, "--raw", out, native)
            np.testing.assert_array_equal(np.load(native)[..., 0], expected, strict=True)
        if args.legacy_reader and depth == 1:
            run("indexed-legacy-reader", cli, "--reader-plugins", args.legacy_reader, *writer,
                "--reader", READER, "--raw", source, refused, *crop, "--writer", INDEXED_WRITER,
                expected="requires an indexed source from the native PNG reader with palette export")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


if __name__ == "__main__":
    main()
