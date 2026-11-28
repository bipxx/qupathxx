# SPDX-License-Identifier: AGPL-3.0-only
"""Replay exact ICC-tagged PNG inputs and independently check the display transform."""

import argparse
from hashlib import file_digest, sha256
from io import BytesIO
import json
from pathlib import Path
import struct
import subprocess
import zlib

import numpy as np
from PIL import Image, ImageCms


READER = "org.qupathxx.png-icc"
WRITER = "org.qupathxx.png-icc-writer"
PHYSICAL = struct.pack(">IIB", 4000000, 2000000, 1)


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


def sized_profile(profile, size):
    sized = bytearray(profile.ljust(size, b"\0"))
    struct.pack_into(">I", sized, 0, len(sized))
    return bytes(sized)


def write_png(path, samples, metadata):
    height, width, channels = samples.shape
    header = struct.pack(">IIBBBBB", width, height, 8 * samples.itemsize, {3: 2, 4: 6}[channels], 0, 0, 0)
    raster = b"".join(b"\0" + row.tobytes() for row in samples.astype(samples.dtype.newbyteorder(">")))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + metadata +
                     chunk(b"IDAT", zlib.compress(raster)) + chunk(b"IEND", b""))


def read_display(path):
    return path.read_bytes().split(b"ENDHDR\n", 1)[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("bin_dir", "manifest", "legacy_manifest", "output"):
        parser.add_argument(name, type=lambda path: Path(path).resolve())
    for name in ("writer-manifest", "legacy-writer-manifest", "gray-alpha-writer-manifest", "gray-writer-manifest"):
        parser.add_argument(f"--{name}", type=lambda path: Path(path).resolve())
    args = parser.parse_args()
    if args.gray_writer_manifest and not args.writer_manifest:
        parser.error("--gray-writer-manifest also requires --writer-manifest for the TIFF export checks")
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
        return json.loads(result.stdout) if result.stdout.startswith("{") else {}

    srgb = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB"))
    profile = linear_rgb_profile(srgb)
    tagged = icc_chunk(profile)
    rgb8 = np.array([[[3, 18, 33], [45, 62, 81], [101, 123, 145], [192, 223, 248]]], dtype=np.uint8)
    rgba8 = np.concatenate((rgb8, np.array([[[80], [0], [172], [255]]], dtype=np.uint8)), axis=2)
    rgba16 = (rgba8.astype(np.uint16)*257 + np.array([[[3, 69, 11, 0]]], dtype=np.uint16)).astype(np.uint16)
    rgb16 = rgba16[:, :, :3]
    cases = {"rgb8": rgb8, "rgba8": rgba8, "rgb16": rgb16, "rgba16": rgba16}
    profiles = {label: sized_profile(profile, 68000) if label == "rgba16" else profile for label in cases}
    for label, data in cases.items():
        source, raw, display = (root / f"{label}.{suffix}" for suffix in ("png", "npy", "pam"))
        write_png(source, data, icc_chunk(profiles[label]) + chunk(b"pHYs", PHYSICAL))
        run(f"{label}-raw", *direct, "--raw", source, raw, "--channels", data.shape[2])
        actual_raw = np.load(raw)
        assert actual_raw.dtype == data.dtype and actual_raw.tobytes() == data.tobytes()
        run(f"{label}-display", *direct, source, 0, 0, 0, data.shape[1], data.shape[0], display)
        pixels = np.frombuffer(read_display(display), dtype=np.uint8).reshape(1, 4, 4)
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
    oversized = sized_profile(profile, 1024 * 1024 + 4)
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
    receipt = {"checks": checks, "module_sha256": provider["module"]["sha256"], "pillow": Image.__version__}
    if args.writer_manifest:
        receipt["writer_module_sha256"] = check_export(args, run, direct, project, cases, profiles)
    if args.gray_writer_manifest:
        check_tiff_export(args, run, region, host, direct, cases, profiles)
    print(json.dumps(receipt, indent=2))


def check_export(args, run, direct, project, cases, profiles):
    from check_png_writer import chunks

    region = args.bin_dir / "qupathxx_region.exe"
    root = args.output
    write = (region, "--reader-plugins", args.manifest, "--format-plugins", args.writer_manifest)
    available = run("writer-capability", *write, "--formats")["image_writers"]
    writer, = available
    assert writer["provider_id"] == WRITER and writer["export_file"] and writer["export_icc_profile"]
    if args.gray_alpha_writer_manifest:
        combined = (*write, "--format-plugins", args.gray_alpha_writer_manifest)
        providers = {row["provider_id"]: row for row in
                     run("writer-coadmission", *combined, "--formats")["image_writers"]}
        gray_alpha = providers["org.qupathxx.png-ga-writer"]
        assert providers[WRITER] == writer and gray_alpha["export_file"]
        assert not gray_alpha.get("export_icc_profile", False)
    crop = ("--x", 1, "--width", 2)
    saved = ("--raw-project", project, 1)
    for label, data in cases.items():
        source, dest = root / f"{label}.png", root / f"crop-{label}.png"
        route = saved if label == "rgba16" else ("--reader", READER, "--raw", source)
        report = run(f"{label}-export", *write, *route, dest, *crop, "--channels", data.shape[2], "--writer", WRITER)
        assert report["output_bytes"] == dest.stat().st_size
        records = list(chunks(dest))
        assert records[1][0] == b"iCCP" and sum(kind == b"iCCP" for kind, _ in records) == 1
        assert (b"pHYs", PHYSICAL) in records and all(kind != b"sRGB" for kind, _ in records)
        assert zlib.decompress(records[1][1].split(b"\0\0", 1)[1]) == profiles[label]
        expected = data[:, 1:3, :]
        scanline = b"\0" + expected.astype(data.dtype.newbyteorder(">")).tobytes()
        assert zlib.decompress(b"".join(payload for kind, payload in records if kind == b"IDAT")) == scanline
        with Image.open(dest) as image:
            assert image.info["icc_profile"] == profiles[label]
            provenance = json.loads(image.text["QuPathxx raw crop"])
            assert provenance["icc_profile_sha256"] == sha256(profiles[label]).hexdigest()
            assert provenance["crop"] == {"x": 1, "y": 0, "width": 2, "height": 1}
            if label == "rgba16":
                assert provenance["project"]["project_sha256"] == sha256(project.read_bytes()).hexdigest()
        out_raw, out_display = root / f"crop-{label}.npy", root / f"crop-{label}.pam"
        run(f"{label}-reopen", *direct, "--raw", dest, out_raw, "--channels", data.shape[2])
        assert np.load(out_raw).tobytes() == expected.tobytes()
        run(f"{label}-preview", *direct, dest, 0, 0, 0, 2, 1, out_display)
        assert read_display(out_display) == read_display(root / f"{label}.pam")[4:12]

    refused = root / "refused.png"
    no_profile = ("--reader", "org.qupathxx.png", "--raw", root / "no-profile.png")
    run("writer-missing-profile", region, "--reader-plugins", args.legacy_manifest,
        "--format-plugins", args.writer_manifest, *no_profile, refused, "--channels", 3, "--writer", WRITER,
        refusal="requires an admitted source ICC profile")
    run("writer-subset", *write, *saved, refused, *crop, "--channels", 3, "--writer", WRITER,
        refusal="requires every RGB or straight RGBA source channel")
    run("writer-budget", *write, *saved, refused, *crop, "--channels", 4, "--writer", WRITER,
        "--writer-max-bytes", 256, refusal="exceeds the output byte limit")
    if args.legacy_writer_manifest:
        run("writer-refuses-profile-loss", region, "--reader-plugins", args.manifest,
            "--format-plugins", args.legacy_writer_manifest, *saved, refused, *crop, "--channels", 4,
            "--writer", "org.qupathxx.png-rgba-writer", refusal="would discard the source ICC profile")
    if args.gray_alpha_writer_manifest:
        run("gray-alpha-refuses-profile-loss", *combined, *saved, refused, *crop, "--channels", 2,
            "--writer", "org.qupathxx.png-ga-writer", refusal="would discard the source ICC profile")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))
    entry, = json.loads(args.writer_manifest.read_bytes())["plugins"]
    module = args.writer_manifest.parent / entry["module"]["path"]
    assert sha256(module.read_bytes()).hexdigest() == entry["module"]["sha256"]
    return entry["module"]["sha256"]


def check_tiff_export(args, run, region, host, direct, cases, profiles):
    import tifffile

    from check_png_writer import chunks

    root = args.output
    write = (region, "--format-plugins", args.writer_manifest)
    for label, data in cases.items():
        source, dest = root / f"tiff-{label}.tif", root / f"tiff-{label}-crop.png"
        channels = data.shape[2]
        tifffile.imwrite(source, data, photometric="rgb", iccprofile=profiles[label],
                         extrasamples=("UNASSALPHA",) if channels == 4 else None,
                         resolution=(40000, 20000), resolutionunit="CENTIMETER")
        route = ("--reader", "tiff", "--raw", source)
        if label == "rgba16":
            project = root / "tiff-source.qpxproj"
            run("tiff-project", host, "project-create", source, project, "--reader", "tiff")
            route = ("--raw-project", project, 1)
        run(f"tiff-{label}-export", *write, *route, dest, "--x", 1, "--width", 2,
            "--channels", channels, "--writer", WRITER)
        expected = data[:, 1:3]
        records = list(chunks(dest))
        assert (b"pHYs", PHYSICAL) in records
        with Image.open(dest) as decoded:
            assert decoded.info["icc_profile"] == profiles[label]
            provenance = json.loads(decoded.text["QuPathxx raw crop"])
            assert provenance["icc_profile_sha256"] == sha256(profiles[label]).hexdigest()
            if label == "rgba16":
                assert provenance["project"]["project_sha256"] == sha256(project.read_bytes()).hexdigest()
        scanline = b"\0" + expected.astype(data.dtype.newbyteorder(">")).tobytes()
        assert zlib.decompress(b"".join(payload for kind, payload in records if kind == b"IDAT")) == scanline
        reopened = root / f"tiff-{label}-reopened.npy"
        run(f"tiff-{label}-reopen", *direct, "--raw", dest, reopened, "--channels", channels)
        actual = np.load(reopened)
        assert actual.dtype == expected.dtype and actual.tobytes() == expected.tobytes()

    refused = root / "tiff-refused.png"
    for alpha in ("ASSOCALPHA", "UNSPECIFIED"):
        source = root / f"tiff-{alpha.lower()}.tif"
        tifffile.imwrite(source, cases["rgba8"], photometric="rgb", extrasamples=(alpha,), iccprofile=profiles["rgba8"])
        run(f"tiff-{alpha.lower()}-refusal", *write, "--raw", source, refused, "--channels", 4, "--writer", WRITER,
            refusal="requires an admitted source ICC profile")
    run("tiff-gray-writer-refuses-profile-loss", region, "--format-plugins", args.gray_writer_manifest,
        "--raw", root / "tiff-rgb16.tif", refused, "--channel", 0, "--writer", "org.qupathxx.png-gray-writer",
        refusal="would discard the source ICC profile")
    assert not refused.exists() and not list(root.glob("*.qpx-tmp-*"))


if __name__ == "__main__":
    main()
