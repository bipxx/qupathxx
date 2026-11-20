# SPDX-License-Identifier: AGPL-3.0-only
"""Test TIFF label writer ABI and saved-project export with independent tifffile."""

import argparse
import ctypes as c
from hashlib import file_digest
from importlib.metadata import version
import io
import json
from pathlib import Path
import subprocess

import numpy as np
import tifffile


class String(c.Structure):
    _fields_ = [("data", c.c_char_p), ("size", c.c_uint64)]


class Error(c.Structure):
    _fields_ = [("data", c.c_void_p), ("capacity", c.c_uint64), ("size", c.c_uint64)]


Cancel = c.CFUNCTYPE(c.c_int32, c.c_void_p)
Samples = c.CFUNCTYPE(c.c_uint32, c.c_void_p, c.c_uint64, c.c_uint64, c.POINTER(c.c_uint64))
Sink = c.CFUNCTYPE(c.c_uint32, c.c_void_p, c.c_void_p, c.c_uint64)


class Cancellation(c.Structure):
    _fields_ = [("poll", Cancel), ("context", c.c_void_p)]


class Request(c.Structure):
    _fields_ = [
        ("struct_size", c.c_uint32), ("bits", c.c_uint32), ("signed", c.c_uint32), ("reserved", c.c_uint32),
        ("width", c.c_uint64), ("height", c.c_uint64), ("limit", c.c_uint64),
        ("pitch_x", c.c_double), ("pitch_y", c.c_double), ("description", String),
        ("cancel", Cancellation), ("context", c.c_void_p), ("samples", Samples), ("sink", Sink),
    ]


class Api(c.Structure):
    _fields_ = [("struct_size", c.c_uint32), ("abi", c.c_uint32), ("describe", c.c_void_p),
                ("encode", c.CFUNCTYPE(c.c_uint32, c.POINTER(Request), c.POINTER(Error)))]


def sha(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def check_tiff(data, expected, description, calibration):
    with tifffile.TiffFile(data) as image:
        page, = image.pages
        assert image.byteorder == "<" and not image.is_bigtiff
        assert page.dtype == expected.dtype and page.compression == 1
        assert page.tags["Orientation"].value == 1 and page.tags["SamplesPerPixel"].value == 1
        np.testing.assert_array_equal(page.asarray(), expected)
        assert json.loads(page.description) == description
        if calibration:
            assert page.tags["ResolutionUnit"].value == 3
            for axis, pitch in zip("XY", calibration):
                numerator, denominator = page.tags[f"{axis}Resolution"].value
                np.testing.assert_allclose(10000 * denominator / numerator, pitch, rtol=1e-8)
        else:
            assert "XResolution" not in page.tags and "YResolution" not in page.tags


def check_abi(module, output):
    dll = c.CDLL(str(module))
    entry = dll.qpx_label_writer_entry_v1
    entry.argtypes = [c.c_uint32, c.POINTER(Api), c.POINTER(Error)]
    entry.restype = c.c_uint32
    api = Api(c.sizeof(Api))
    message = c.create_string_buffer(1024)
    error = Error(c.addressof(message), c.sizeof(message), 0)
    assert entry(2, c.byref(api), c.byref(error)) == 2
    assert entry(1, c.byref(api), c.byref(error)) == 0 and api.abi == 1 and api.describe

    def emit(label, dtype, rows, *, expect=0, limit=512 * 1024**2, stop=False, refuse=False, override=None,
             calibrated=True):
        a = np.array(rows, dtype=dtype).reshape(3, -1)
        flat = a.reshape(-1)
        pages, wire = [], bytearray()
        desc = b'{"source":"authored label check"}' if calibrated else b"{}"
        calibration = (0.5, 0.75) if calibrated else None

        @Samples
        def samples(_, first, count, dest):
            if first != sum(pages) or count > 8192 or count > len(flat) - first:
                return 3
            pages.append(count)
            for i in range(count):
                dest[i] = int(flat[first + i])
            if override is not None:
                dest[0] = override
            return 0

        @Sink
        def sink(_, data, count):
            if refuse and pages:
                return 4
            wire.extend(c.string_at(data, count))
            return 0

        poll = Cancel(lambda _: int(stop))
        request = Request(c.sizeof(Request), a.itemsize * 8, int(a.dtype.kind == "i"), 0, a.shape[1],
                          a.shape[0], limit, *(calibration or (0, 0)), String(desc, len(desc)),
                          Cancellation(poll, None), None, samples, sink)
        status = api.encode(c.byref(request), c.byref(error))
        assert status == expect, (label, status, message.raw[:error.size])
        if status == 0:
            assert sum(pages) == len(flat) and len(pages) > 1
            check_tiff(io.BytesIO(wire), a, json.loads(desc), calibration)
            (output / (label + ".tif")).write_bytes(wire)
        elif stop or limit < 200:
            assert not wire and not pages
        return len(wire)

    tests = {
        "u32": ("<u4", [0, 2**32 - 1, 7] * 3000),
        "i32": ("<i4", [-2**31, 0, 2**31 - 1] * 3000),
        "u64": ("<u8", [2**64 - 1, 0, 2**53 + 1] * 3000),
        "i64": ("<i8", [0, 2**63 - 1, -2**63] * 3000),
    }
    for name, (dtype, rows) in tests.items():
        emit(name, dtype, rows, calibrated=name != "u32")
    dtype, rows = tests["u32"]
    emit("short", dtype, rows, expect=3, limit=24)
    emit("cancelled", dtype, rows, expect=1, stop=True)
    emit("sink-refused", dtype, rows, expect=4, refuse=True)
    emit("unsigned-overflow", dtype, rows, expect=3, override=2**32)
    dtype, rows = tests["i32"]
    emit("signed-overflow", dtype, rows, expect=3, override=2**31)
    return 10


def check_project(bin_dir, writer, reader, fixtures, output, region=None):
    labels, batch, formats = (bin_dir / f"qupathxx_{name}.exe" for name in ("labels", "batch", "format_import"))
    region = region or bin_dir / "qupathxx_region.exe"
    records = {}

    def run(label, *args, status=0):
        result = subprocess.run(list(map(str, args)), capture_output=True, encoding="utf8")
        (output / f"{label}.log").write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == status, (label, result.returncode, result.stdout, result.stderr)
        records[label] = status
        return json.loads(result.stdout) if not status and result.stdout.strip().startswith("{") else None

    catalog = run("catalog", formats, "--format-plugins", writer, "catalog")
    provider, = catalog["providers"]
    assert provider["domain"] == "label-write" and not catalog["diagnostics"]
    project = fixtures / "cli.qpx"
    originals = {path: sha(path) for path in (project, fixtures / "source.ome.tif")}
    record, = run("list", labels, "--reader-plugins", reader, "--list-labels", project, "--image", 1)["records"]
    base = ["--format-plugins", writer, "--reader-plugins", reader, "--export-labels"]
    options = ["--image", 1, "--record", record, "--format", "tiff"]
    folder = output / "保存"
    folder.mkdir()
    target = folder / "labels.tif"
    report = run("labels-export", labels, *base, project, target, *options)
    assert report["writer_implementation_sha256"] == provider["implementation_sha256"]
    assert report["bytes"] == target.stat().st_size
    values = np.array([[2**64 - 1, 0], [1, 2**64 - 1]], dtype="<u8")
    with tifffile.TiffFile(target) as exported:
        description = json.loads(exported.pages[0].description)
    assert description["schema"] == "qpx.label-raster/1" and description["record_sha256"] == record
    assert description["input_sha256"] == report["input_sha256"]
    assert description["raster_sha256"] == report["raster_sha256"]
    assert description["crop"] == {"x": 0, "y": 0, "width": 2, "height": 2}
    assert description["plane"]["z"] == 1 and description["background"] == 0
    assert "9007199254740993" in description["source_description_json"]
    check_tiff(target, values, description, (0.5, 0.75))
    raw = folder / "readback.npy"
    run("native-tiff", region, "--reader", "tiff", "--raw", target, raw)
    np.testing.assert_array_equal(np.load(raw).reshape(2, 2), values)
    second = folder / "batch.tif"
    run("batch-export", batch, *base, project, second, *options)
    assert sha(second) == sha(target)
    archived = folder / "archive.qplm"
    run("legacy-archive", labels, *base, project, archived, "--image", 1, "--record", record, "--format", "raster")
    assert sha(archived) == sha(fixtures / "native.qplm")
    run("existing-refused", labels, *base, project, target, *options, status=1)
    run("project-protected", labels, *base, project, project, *options, status=1)
    protected_store = fixtures / "workflow.zarr" / "export-refused.tif"
    run("store-protected", labels, *base, project, protected_store, *options, status=1)
    assert not protected_store.exists()
    no_writer = folder / "missing-writer.tif"
    run("missing-writer", labels, "--reader-plugins", reader, "--export-labels", project, no_writer, *options, status=1)
    assert not no_writer.exists() and not list(folder.glob("*.qpx-tmp-*"))
    assert {path: sha(path) for path in originals} == originals

    template = fixtures / "input.qpx"
    prefix = ["--reader-plugins", reader]
    input_info = run("signed-input", labels, *prefix, "--label-input", template,
                     "--image", 1, "--roi", 1, "--channels", 3, "--z", 1)
    signed_project, signed_tiff = folder / "signed.qpx", folder / "signed.tif"
    signed = run("signed-capture", labels, *prefix, "--import-ngff-label-mask", template, signed_project,
                 "--image", 1, "--roi", 1, "--mask-directory", fixtures / "i8-default", "--label-group", "labels/cells",
                 "--reference-group", ".", "--origin", "authored", "--author", "Independent native author",
                 "--input-sha256", input_info["input_sha256"], "--reference-z", 1, "--z", 1, "--channels", 3)
    run("signed-export", labels, *base, signed_project, signed_tiff,
        "--image", 1, "--record", signed["record"], "--format", "tiff")
    signed_values = np.array([[-2**63, 0], [2**53 + 1, -2**63]], dtype="<i8")
    with tifffile.TiffFile(signed_tiff) as exported:
        signed_description = json.loads(exported.pages[0].description)
    assert signed_description["record_sha256"] == signed["record"] and signed_description["plane"]["z"] == 1
    check_tiff(signed_tiff, signed_values, signed_description, (0.5, 0.75))
    signed_raw = folder / "signed-readback.npy"
    run("native-signed-tiff", region, "--reader", "tiff", "--raw", signed_tiff, signed_raw)
    np.testing.assert_array_equal(np.load(signed_raw).reshape(2, 2), signed_values)
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("writer_manifest", "output"):
        parser.add_argument(name, type=lambda p: Path(p).resolve())
    parser.add_argument("--project", nargs=3, type=lambda p: Path(p).resolve(),
                        metavar=("BIN_DIR", "READER_MANIFEST", "FIXTURES"))
    parser.add_argument("--region", type=lambda p: Path(p).resolve(),
                        help="Use a separately supplied native TIFF raw-read oracle")
    args = parser.parse_args()
    args.output.mkdir()
    entry, = json.loads(args.writer_manifest.read_text(encoding="utf8"))["plugins"]
    module = args.writer_manifest.parent / entry["module"]["path"]
    assert sha(module) == entry["module"]["sha256"]
    count = check_abi(module, args.output)
    checks = {}
    if args.project:
        bin_dir, reader, fixtures = args.project
        checks = check_project(bin_dir, args.writer_manifest, reader, fixtures, args.output, args.region)
    print(json.dumps({"passed": True, "abi_checks": count, "project_checks": checks,
                      "module_sha256": sha(module), "tifffile_version": version("tifffile")}))


if __name__ == "__main__":
    main()
