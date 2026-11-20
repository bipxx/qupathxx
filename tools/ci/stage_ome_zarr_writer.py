# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the qualified OME-Zarr writer with the matching, unchanged native CLIs."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, checked, encoded, file_sha, load, sha
from stage_ome_tiff_writer import (
    DELTA_PREFIX, EXPECTED_SOURCE, HOST_CACHE, HOST_DLLS, INVENTORY, PACKET as TIFF_PACKET,
    PRODUCTS, ROOT, SOURCE_BASE, SOURCE_MANIFEST, manifest_dict,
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
    kind = parser.add_mutually_exclusive_group()
    kind.add_argument("--directory", action="store_true")
    kind.add_argument("--stack", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    packet, parent, base_archive = PACKET, PARENT, BASE_ARCHIVE
    validation_name, base_name = "check-03.json", "qupathxx-ome-tiff-writer-1.0.0-windows-x64.zip"
    target, provider, expected_writer = TARGET, PROVIDER, EXPECTED_WRITER
    format_id, suffix, schema, package_key = "ome-zarr", "zip", "ome-zarr-writer", "ome_zarr_writer"
    abi, checks, readme = 1, 18, "README.md"
    host_source, products = EXPECTED_SOURCE, PRODUCTS
    new_host = args.directory or args.stack
    if args.directory:
        packet, parent = PACKET.with_name("ome-zarr-directory-writer"), PACKET / "handoff"
        base_archive = "241a517e2dfdf6ddad0960be4b49552512574dbb76573bc063acd4ae572c6c08"
        validation_name, base_name = "check-05.json", "qupathxx-ome-zarr-writer-1.0.0-windows-x64.zip"
        target, provider = "qpx_ome_zarr_directory_writer", "org.qupathxx.ome-zarr-directory-writer"
        expected_writer = "1e3a18feb03a5617fb1da994a3feace155257bff675a008d68899c73e8db3d9b"
        format_id, suffix = "ome-zarr-directory", "directory"
        schema, package_key = "ome-zarr-directory-writer", "ome_zarr_directory_writer"
        abi, checks, readme = 2, 22, "DIRECTORY.md"
        host_source = "93c7e6d28501578da5747f5c348f76e85e7e7890e8852cc825de6349f150b31d"
        products = {"qupathxx_region.exe": ("region_sha256", "84c795440d1955d1ea884685aa246f8caa7b6f435e8475d03fd027df03cb7bcf"),
                    "qupathxx_format_import.exe": ("catalog_host_sha256", "0059a67d419432338225ad66ff5526f4e170989028d4b1fe046489111ecc5d0c")}
    if args.stack:
        packet = PACKET.with_name("ome-zarr-stack-writer")
        parent = PACKET.with_name("ome-zarr-directory-writer") / "handoff"
        base_archive = "2fab11ca45c15a265af6ed6fe0413280ac63c147bbea68f0f16f994bc0959c36"
        validation_name, base_name = "check-01.json", "qupathxx-ome-zarr-directory-writer-1.0.0-windows-x64.zip"
        target, provider = "qpx_ome_zarr_stack_writer", "org.qupathxx.ome-zarr-stack-writer"
        expected_writer = "36fffc3e49e9453b5236fe52a7eabad6990f1fb2e3466977d9428113699cf264"
        format_id, suffix = "ome-zarr-stack", "tczyx"
        schema, package_key = "ome-zarr-stack-writer", "ome_zarr_stack_writer"
        abi, checks, readme = 3, 11, "STACK.md"
        host_source = "6106d0de4270d9ba9da74417deedf66d6dce479ffb548ffc4e63d0241e47d997"
        products = {"qupathxx_region.exe": ("region_sha256", "d9867d34d425f6e38af4c022eff406cc12d9ee08811a5f9a8a5b90bd488ade32"),
                    "qupathxx_format_import.exe": ("catalog_host_sha256", "8a7d06390ebc55c3a6288e70adcfca3d04b8c099e819d6f62f766e4cfa2839c4")}
    validation = packet / validation_name
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == checks
    assert result["module_sha256"] == expected_writer
    for key, expected in products.values():
        assert result[key] == expected

    cache = packet / "cache"
    writer = cache / "Release" / (target + ".dll")
    manifest = writer.with_name(f"{format_id}-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["version"], entry["abi"], entry["contract"]) == (
        provider, "image-write", "1.0.0", abi, f"ome-ngff05-zarr3-{suffix}-raw/1")
    assert entry["module"] == {"path": writer.name, "sha256": expected_writer} and not entry["dependencies"]

    original_zip = parent / base_name
    prior = load(parent / "package-admission.json")
    assert file_sha(original_zip) == base_archive and prior["admission_exit"] == 0
    if not args.stack:
        assert prior["host_source_sha256"] == EXPECTED_SOURCE
        assert prior["host_products"] == {name: digest for name, (_, digest) in PRODUCTS.items()}
    prior_ids = {name: row["material_id"] for name, row in prior["members"].items()}
    assert check_archive(original_zip, inventory([INVENTORY]), expected=prior_ids) == prior["files"]

    package = WriterPackage(load(INVENTORY), f"Native OME-Zarr {suffix} writer and matching Windows CLIs", package_key)
    package.material_prefix = schema
    host_names = {SOURCE_BASE, SOURCE_MANIFEST, *(f"bin/{name}" for name in (*products, *HOST_DLLS))}
    changed = {}
    owned_host = {SOURCE_MANIFEST, *(f"bin/{name}" for name in products)} if new_host else set()
    if new_host:
        raw_manifest = compiled_manifest(ROOT)
        before = manifest_dict(checked(parent / "package" / SOURCE_MANIFEST, prior["host_source_sha256"]))
        current = manifest_dict(raw_manifest)
        header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
        assert before.keys() <= current.keys() and sha(raw_manifest) == host_source and host_source in header
        assert "#define QPX_ENV_PYTHON 0" in header
        changed = {name: digest for name, digest in current.items() if before.get(name) != digest}
    host_inputs = []
    for name in prior["members"]:
        if name in owned_host or name.removeprefix(DELTA_PREFIX) in changed:
            continue
        if name in host_names or name.startswith(("licenses/", DELTA_PREFIX)):
            if new_host and name.startswith("bin/"):
                assert file_sha(HOST_CACHE / "Release" / Path(name).name) == prior["members"][name]["sha256"]
            package.borrow(name, parent / "package", prior)
            host_inputs.append(package.members[name])
    if new_host:
        for name, digest in sorted(changed.items()):
            host_inputs.append(package.add(DELTA_PREFIX + name, checked(ROOT / name, digest), name))
        host_inputs.append(package.add(SOURCE_MANIFEST, raw_manifest, "Exact native host source inputs"))
        for name, (_, digest) in products.items():
            package.add("bin/" + name, checked(HOST_CACHE / "Release" / name, digest), name, host_inputs, "derived_asset")
    assert host_names <= package.members.keys()

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {target}.__contains__)
    assert set(groups) == set(commands) == {target} and all(not path.startswith("build/") for path in sources)
    for name in ("LICENSE", WRITER_DIR + "CMakeLists.txt", "plugins/format-common/write_manifest.cmake",
                 "tools/ci/check_ome_zarr_writer.py"):
        sources[name] = file_sha(ROOT / name)
    if args.stack:
        checker = "tools/ci/check_ome_zarr_stack_writer.py"
        sources[checker] = file_sha(ROOT / checker)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    writer_id = package.add("bin/" + writer.name, checked(writer, expected_writer), "Qualified OME-Zarr writer",
                            source_ids, "derived_asset")
    host_ids = [package.members["bin/" + name] for name in products]
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact crop verification receipt",
                (writer_id, *host_ids), "asset")
    package.add("README.md", (ROOT / WRITER_DIR / readme).read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": f"qpx.{schema}-delivery/1", "providers": {provider: entry},
                "host_products": {name: digest for name, (_, digest) in products.items()}, "host_source_sha256": host_source,
                "host_delta": {**prior["host_delta"], **changed}, "retained_handoff_sha256": base_archive,
                "writer_inputs": sources, "writer_compile_command_sha256": commands[target]["sha256"]}
    staged = package.finish(args.output, expected_writer, metadata, INVENTORY, args.write_inventory)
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
