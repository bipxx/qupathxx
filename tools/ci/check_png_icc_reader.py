# SPDX-License-Identifier: AGPL-3.0-only
"""Replay exact ICC-tagged PNG inputs and independently check the display transform."""

import argparse
from hashlib import file_digest
from io import BytesIO
import json
from pathlib import Path
import struct
import subprocess
import zlib

import numpy as np
from PIL import Image, ImageCms


READER = "org.qupathxx.png-icc"


def linear_rgb_profile(srgb):
    # Keep the primaries and white point of the generated sRGB profile. Set the
    # three parametric tone curves to ICC function type zero with exponent 1.
    data = bytearray(srgb.tobytes())
    count, = struct.unpack_from(">I", data, 128)
    for index in range(count):
        entry = 132 + 12 * index
        tag, offset, size = struct.unpack_from(">4sII", data, entry)
        if tag in (b"rTRC", b"gTRC", b"bTRC"):
            assert data[offset:offset + 4] == b"para" and size >= 16
            struct.pack_into(">I", data, entry + 8, 16)
            struct.pack_into(">4sIII", data, offset, b"para", 0, 0, 65536)
    return bytes(data)


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def icc_chunk(profile):
    return chunk(b"iCCP", b"Authored RGB\0\0" + zlib.compress(profile))


def write_png(path, samples, metadata):
    height, width, channels = samples.shape
    header = struct.pack(">IIBBBBB", width, height, 8 * samples.itemsize, {3: 2, 4: 6}[channels], 0, 0, 0)
    raster = b"".join(b"\0" + row.tobytes() for row in samples.astype(samples.dtype.newbyteorder(">")))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + metadata +
                     chunk(b"IDAT", zlib.compress(raster)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "manifest", "legacy_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    args.output.mkdir()
    root = args.output
    region = args.bin_dir / "qupathxx_region.exe"
    host = args.bin_dir / "qupathxx_format_import.exe"
    read = ("--reader-plugins", args.manifest)
    direct = (region, *read, "--reader", READER)
    checks = {}

    def run(label, *command, refusal=None):
        result = subprocess.run(list(map(str, command)), capture_output=True, encoding="utf8", timeout=60)
        (root / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == (2 if refusal else 0), (label, result.stdout, result.stderr)
        if refusal:
            assert refusal in result.stderr, (label, result.stderr)
        checks[label] = result.returncode

    srgb = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB"))
    profile = linear_rgb_profile(srgb)
    tagged = icc_chunk(profile)
    rgb8 = np.array([[[3, 18, 33], [45, 62, 81], [101, 123, 145], [192, 223, 248]]], dtype=np.uint8)
    rgba8 = np.concatenate((rgb8, np.array([[[0], [80], [172], [255]]], dtype=np.uint8)), axis=2)
    rgba16 = (rgba8.astype(np.uint16)*257 + np.array([[[3, 69, 11, 0]]], dtype=np.uint16)).astype(np.uint16)
    rgb16 = rgba16[:, :, :3]
    for label, data in (("rgb8", rgb8), ("rgba8", rgba8), ("rgb16", rgb16), ("rgba16", rgba16)):
        source, raw, display = (root / f"{label}.{suffix}" for suffix in ("png", "npy", "pam"))
        write_png(source, data, tagged)
        run(f"{label}-raw", *direct, "--raw", source, raw, "--channels", data.shape[2])
        actual_raw = np.load(raw)
        assert actual_raw.dtype == data.dtype and actual_raw.tobytes() == data.tobytes()
        run(f"{label}-display", *direct, source, 0, 0, 0, data.shape[1], data.shape[0], display)
        pixels = np.frombuffer(display.read_bytes().split(b"ENDHDR\n", 1)[1], dtype=np.uint8).reshape(1, 4, 4)
        if data.dtype == np.uint8:
            oracle = ImageCms.profileToProfile(Image.fromarray(data[:, :, :3]), BytesIO(profile), srgb, outputMode="RGB")
            expected = np.asarray(oracle)
        else:
            linear = data[:, :, :3] / 65535
            expected = np.rint(255*np.where(linear <= .0031308, 12.92*linear, 1.055*linear**(1/2.4)-.055))
        assert np.max(np.abs(pixels[:, :, :3].astype(int) - expected.astype(int))) <= 1
        assert not np.array_equal(pixels[:, :, :3], data[:, :, :3] // (256 if data.itemsize == 2 else 1))
        opacity = np.rint(data[:, :, 3] * (255 / np.iinfo(data.dtype).max)) if data.shape[2] == 4 else 255
        assert np.all(pixels[:, :, 3] == opacity)

    source = root / "rgba16.png"
    project, reopened = root / "source.qpx", root / "reopened.npy"
    run("project", host, *read, "project-create", source, project, "--reader", READER)
    run("project-reopen", region, *read, "--raw-project", project, 1, reopened, "--channels", 4)
    assert np.load(reopened).tobytes() == rgba16.tobytes()

    failed = root / "refused.npy"
    run("legacy-refusal", region, "--reader-plugins", args.legacy_manifest, "--reader", "org.qupathxx.png",
        "--raw", source, failed, "--channels", 4, refusal="ICC color profiles are not supported")
    oversized = bytearray(profile.ljust(1024 * 1024 + 4, b"\0"))
    struct.pack_into(">I", oversized, 0, len(oversized))
    for label, metadata, refusal in (
        ("no-profile", b"", "requires one embedded RGB ICC profile"),
        ("broken-profile", chunk(b"iCCP", b"Broken\0\0" + bytes(100)), "iCCP"),
        ("over-limit", icc_chunk(oversized), "ICC profile exceeds 1 MiB"),
        ("conflicting-profile", tagged + chunk(b"sRGB", b"\0"), "requires one embedded RGB ICC profile"),
        ("transparency-key", tagged + chunk(b"tRNS", struct.pack(">HHH", 3, 18, 33)), "without tRNS"),
    ):
        source = root / f"{label}.png"
        write_png(source, rgb8, metadata)
        run(label, *direct, "--raw", source, failed, "--channels", 3, refusal=refusal)
    assert not failed.exists()
    provider, = json.loads(args.manifest.read_bytes())["plugins"]
    assert provider["provider_id"] == READER
    with (args.manifest.parent / provider["module"]["path"]).open("rb") as module:
        assert provider["module"]["sha256"] == file_digest(module, "sha256").hexdigest()
    print(json.dumps({"checks": checks, "module_sha256": provider["module"]["sha256"],
                      "pillow": Image.__version__}, indent=2))


if __name__ == "__main__":
    main()
