# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the qualified OME-Zarr writer with the matching, unchanged native CLIs."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_ngff_labels import NgffPackage, checked, encoded, file_sha, load
from stage_ome_tiff_writer import (
    DELTA_PREFIX, EXPECTED_SOURCE, HOST_DLLS, INVENTORY, PACKET as TIFF_PACKET,
    PRODUCTS, ROOT, SOURCE_BASE, SOURCE_MANIFEST,
)


PACKET = TIFF_PACKET.parent / "ome-zarr-writer"
PARENT = TIFF_PACKET / "handoff"
BASE_ARCHIVE = "b0ac73e7fb7ec770cb36be6c534ba76aff0c74d50881bac818c61b792d852b63"
EXPECTED_WRITER = "8a9a25aa8b468b8cb2ac990aa9bb5b78f01eed7129045fd366fb687bcd991988"
TARGET = "qpx_ome_zarr_writer"
PROVIDER = "org.qupathxx.ome-zarr-writer"
WRITER_DIR = "plugins/ome_zarr_writer/"


class WriterPackage(NgffPackage):
    material_prefix = "ome-zarr-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = PACKET / "check-03.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 18
    assert result["module_sha256"] == EXPECTED_WRITER
    for key, expected in PRODUCTS.values():
        assert result[key] == expected

    cache = PACKET / "cache"
    writer = cache / "Release" / (TARGET + ".dll")
    manifest = writer.with_name("ome-zarr-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["version"], entry["abi"], entry["contract"]) == (
        PROVIDER, "image-write", "1.0.0", 1, "ome-ngff05-zarr3-zip-raw/1")
    assert entry["module"] == {"path": writer.name, "sha256": EXPECTED_WRITER} and not entry["dependencies"]

    original_zip = PARENT / "qupathxx-ome-tiff-writer-1.0.0-windows-x64.zip"
    prior = load(PARENT / "package-admission.json")
    assert file_sha(original_zip) == BASE_ARCHIVE and prior["admission_exit"] == 0
    assert prior["host_source_sha256"] == EXPECTED_SOURCE
    assert prior["host_products"] == {name: digest for name, (_, digest) in PRODUCTS.items()}
    prior_ids = {name: row["material_id"] for name, row in prior["members"].items()}
    assert check_archive(original_zip, inventory([INVENTORY]), expected=prior_ids) == prior["files"]

    package = WriterPackage(load(INVENTORY), "Native OME-Zarr crop archive writer and matching Windows CLIs",
                            "ome_zarr_writer")
    host_names = {SOURCE_BASE, SOURCE_MANIFEST, *(f"bin/{name}" for name in (*PRODUCTS, *HOST_DLLS))}
    for name in prior["members"]:
        if name in host_names or name.startswith(("licenses/", DELTA_PREFIX)):
            package.borrow(name, PARENT / "package", prior)
    assert host_names <= package.members.keys()

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {TARGET}.__contains__)
    assert set(groups) == set(commands) == {TARGET} and all(not path.startswith("build/") for path in sources)
    for name in ("LICENSE", WRITER_DIR + "CMakeLists.txt", "plugins/format-common/write_manifest.cmake",
                 "tools/ci/check_ome_zarr_writer.py"):
        sources[name] = file_sha(ROOT / name)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    writer_id = package.add("bin/" + writer.name, checked(writer, EXPECTED_WRITER), "Qualified OME-Zarr writer",
                            source_ids, "derived_asset")
    host_ids = [package.members["bin/" + name] for name in PRODUCTS]
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact ZipStore verification receipt",
                (writer_id, *host_ids), "asset")
    package.add("README.md", (ROOT / WRITER_DIR / "README.md").read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": "qpx.ome-zarr-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_products": prior["host_products"], "host_source_sha256": EXPECTED_SOURCE,
                "host_delta": prior["host_delta"], "retained_handoff_sha256": BASE_ARCHIVE,
                "writer_inputs": sources, "writer_compile_command_sha256": commands[TARGET]["sha256"]}
    staged = package.finish(args.output, EXPECTED_WRITER, metadata, INVENTORY, args.write_inventory)
    with zipfile.ZipFile(args.zip, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for name in sorted(package.members):
            archive.write(args.output / name, name)
    count = check_archive(args.zip, inventory([INVENTORY]), expected=package.members)
    assert count == staged["files"]
    receipt = {"archive": args.zip.name, "sha256": file_sha(args.zip), "members": count}
    args.zip.with_suffix(".admission.json").write_bytes(encoded(receipt))
    print(json.dumps(receipt))


if __name__ == "__main__":
    main()
