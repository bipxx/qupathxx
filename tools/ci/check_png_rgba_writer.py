# SPDX-License-Identifier: AGPL-3.0-only
"""Check exact straight-alpha PNG crops through independent and native reads."""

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


READER = "org.qupathxx.png"


def raster(samples):
    return b"".join(b"\0" + row.tobytes() for row in samples.astype(samples.dtype.newbyteorder(">")))


def write_alpha16(path, samples, color_type):
    height, width, _ = samples.shape
    records = ((b"IHDR", struct.pack(">IIBBBBB", width, height, 16, color_type, 0, 0, 0)),
               (b"pHYs", struct.pack(">IIB", 4000000, 2000000, 1)),
               (b"IDAT", zlib.compress(raster(samples))), (b"IEND", b""))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + b"".join(
        struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        for kind, body in records))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gray-alpha", action="store_true")
    for name in ("bin", "writer_manifest", "reader_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    writer = "org.qupathxx.png-ga-writer" if args.gray_alpha else "org.qupathxx.png-rgba-writer"
    color_type = 4 if args.gray_alpha else 6
    names = ["Gray", "Alpha"] if args.gray_alpha else ["Red", "Green", "Blue", "Alpha"]
    channels = len(names)
    root = args.output / "保存"
    root.mkdir(parents=True)
    cli, project_cli = (args.bin / name for name in ("qupathxx_region.exe", "qupathxx_format_import.exe"))
    read = ("--reader-plugins", args.reader_manifest)
    write = (cli, *read, "--format-plugins", args.writer_manifest)
    checks = {}

    def run(label, *command, expected=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if expected else 0), (label, result.returncode, result.stderr)
        if expected:
            assert expected in result.stderr, (label, result.stderr)
        checks[label] = result.returncode
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    catalog = run("catalogue", project_cli, "--format-plugins", args.writer_manifest, "catalog")
    provider, = catalog["providers"]
    assert not catalog["diagnostics"] and provider["provider_id"] == writer and provider["domain"] == "image-write"
    source = root / "source16.png"
    y, x = np.indices((207, 330))
    planes = [x + 123*y + 1, 2*x + 443*y + 433, 663*x + 11*y + 8194]
    alpha = np.where(x % 3 == 0, 0, np.where(x % 3 == 1, 65535, 1001 + y))
    samples = np.stack((*planes[:channels-1], alpha), axis=-1).astype("<u2")
    write_alpha16(source, samples, color_type)
    project = root / "source.qpx"
    run("project", project_cli, *read, "project-create", source, project, "--reader", READER)
    originals = {path: sha(path) for path in (source, project)}
    out16 = root / "crop16.png"
    saved = ("--raw-project", project, 1)
    crop = ("--x", 3, "--y", 4, "--width", 321, "--height", 201, "--channels", channels)
    report = run("alpha16", *write, *saved, out16, *crop, "--writer", writer)
    expected = samples[4:205, 3:324]
    assert np.all(expected[:, 0, -1] == 0) and np.all(expected[:, 0, 0] != 0)
    records = list(chunks(out16))
    assert records[0] == (b"IHDR", struct.pack(">IIBBBBB", 321, 201, 16, color_type, 0, 0, 0))
    assert records[1] == (b"pHYs", struct.pack(">IIB", 4000000, 2000000, 1))
    assert records[-1] == (b"IEND", b"")
    assert {kind for kind, _ in records} == {b"IHDR", b"pHYs", b"iTXt", b"IDAT", b"IEND"}
    idat = [payload for kind, payload in records if kind == b"IDAT"]
    assert len(idat) > 5 and zlib.decompress(b"".join(idat)) == raster(expected)
    assert report["output_bytes"] == out16.stat().st_size
    assert report["writer_implementation_sha256"] == provider["implementation_sha256"]
    with Image.open(out16) as image:
        if not args.gray_alpha:
            assert image.mode == "RGBA"
        assert float(image.text["QuPathxx pitch X um"]) == .25
        assert float(image.text["QuPathxx pitch Y um"]) == .5
        provenance = json.loads(image.text["QuPathxx raw crop"])
    assert provenance["reader"] == READER and provenance["crop"] == {"x": 3, "y": 4, "width": 321, "height": 201}
    assert provenance["project"]["project_sha256"] == originals[project]
    assert provenance["writer_sha256"] == report["writer_implementation_sha256"]

    native = root / "native.npy"
    run("native-readback", cli, *read, "--reader", READER, "--raw", out16, native, "--channels", channels)
    native_pixels = np.load(native)
    assert native_pixels.dtype == expected.dtype
    np.testing.assert_array_equal(native_pixels, expected)

    source8, out8 = root / "source8.png", root / "crop8.png"
    alpha8 = np.arange(2*16003*channels, dtype=np.uint8).reshape(2, 16003, channels)
    alpha8[0, :3, -1] = [0, 128, 255]
    Image.fromarray(alpha8).save(source8)
    run("alpha8", *write, "--reader", READER, "--raw", source8, out8, "--channels", channels, "--writer", writer)
    with Image.open(out8) as image:
        assert image.mode == ("LA" if args.gray_alpha else "RGBA") and "dpi" not in image.info
        np.testing.assert_array_equal(np.asarray(image), alpha8)

    refused = root / "refused.png"
    ambiguous = root / "named-channels.ome.tif"
    tifffile.imwrite(ambiguous, np.moveaxis(samples[:3, :4], -1, 0), ome=True, photometric="minisblack",
                     metadata={"axes": "CYX", "Channel": {"Name": names}})
    run("ambiguous-alpha", *write, "--raw", ambiguous, refused, "--channels", channels, "--writer", writer,
        expected="requires straight-alpha samples from the native PNG reader")
    run("wrong-count", *write, *saved, refused, "--channels", channels-1, "--writer", writer,
        expected="requires exactly two channels" if args.gray_alpha else "requires exactly four channels")
    run("invalid-crop", *write, *saved, refused, "--x", -1, "--width", 4, "--height", 4,
        "--channels", channels, "--writer", writer, expected="requires a complete valid crop")
    digest = sha(out16)
    run("existing", *write, *saved, out16, *crop, "--writer", writer, expected="nothing was replaced")
    run("protect-source", *write, *saved, source, *crop, "--writer", writer, expected="output must not replace")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    assert sha(out16) == digest and {path: sha(path) for path in originals} == originals
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    assert sha(args.writer_manifest.parent / entry["module"]["path"]) == entry["module"]["sha256"]
    print(json.dumps({"passed": True, "checks": checks, "region_sha256": sha(cli),
                      "catalog_host_sha256": sha(project_cli), "module_sha256": entry["module"]["sha256"],
                      "reader_manifest_sha256": sha(args.reader_manifest), "pillow_version": Image.__version__}))


if __name__ == "__main__":
    main()
