# SPDX-License-Identifier: AGPL-3.0-only
"""Stage a qualified color PNG writer with the matching native CLIs."""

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


PACKET = TIFF_PACKET.parent / "png-rgb-writer"
PARENT = TIFF_PACKET.parent / "png-writer/handoff"
BASE_ARCHIVE = "045f67a4704e45ecec4118cecdc0fdb5e572a7bb6412d7541f17419e75abb9a3"
EXPECTED_WRITER = "7329620aa02d2fe27c05ab8ac6a6725f93b90505f9ab41c1617a363b254f665d"
TARGET = "qpx_png_rgb_writer"
PROVIDER = "org.qupathxx.png-rgb-writer"
WRITER_DIR = "plugins/png_writer/"


class WriterPackage(NgffPackage):
    material_prefix = "png-rgb-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    parser.add_argument("--rgba", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    packet, parent, parent_sha = PACKET, PARENT, BASE_ARCHIVE
    color, contract, profile_doc = "rgb", "png-truecolor-raw/1", "RGB.md"
    expected_writer, test_count = EXPECTED_WRITER, 12
    if args.rgba:
        packet, parent = PACKET.with_name("png-rgba-writer"), PACKET / "handoff"
        parent_sha = "816f46a67c65a84c12fac6f9a38d276e36e0caf5cc20a15a80fa5526d1406b50"
        color, contract, profile_doc = "rgba", "png-straight-alpha-raw/1", "RGBA.md"
        expected_writer, test_count = "62638e25763b9d16623ce60c24935718e3cc5921eca6254e67f25e1fb9effc28", 10
    target, provider = ("qpx_png_rgba_writer", "org.qupathxx.png-rgba-writer") if args.rgba else (TARGET, PROVIDER)
    validation = packet / "check-01.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == test_count
    assert result["module_sha256"] == expected_writer
    for key, expected in PRODUCTS.values():
        assert result[key] == expected

    cache = packet / "cache"
    writer = cache / "Release" / (target + ".dll")
    manifest = writer.with_name(f"png-{color}-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["version"], entry["abi"], entry["contract"]) == (
        provider, "image-write", "1.0.0", 1, contract)
    assert entry["module"] == {"path": writer.name, "sha256": expected_writer} and not entry["dependencies"]

    parent_color = "rgb" if args.rgba else "gray"
    original_zip = parent / f"qupathxx-png-{parent_color}-writer-1.0.0-windows-x64.zip"
    prior = load(parent / "package-admission.json")
    assert file_sha(original_zip) == parent_sha and prior["admission_exit"] == 0
    assert prior["host_source_sha256"] == EXPECTED_SOURCE
    assert prior["host_products"] == {name: digest for name, (_, digest) in PRODUCTS.items()}
    prior_ids = {name: row["material_id"] for name, row in prior["members"].items()}
    assert check_archive(original_zip, inventory([INVENTORY]), expected=prior_ids) == prior["files"]

    package = WriterPackage(load(INVENTORY), "Native truecolor PNG crop writer and matching Windows CLIs",
                            f"png_{color}_writer")
    package.material_prefix = f"png-{color}-writer"
    host_names = {SOURCE_BASE, SOURCE_MANIFEST, *(f"bin/{name}" for name in (*PRODUCTS, *HOST_DLLS))}
    for name in prior["members"]:
        if name in host_names or name.startswith(("licenses/", DELTA_PREFIX)):
            package.borrow(name, parent / "package", prior)
    assert host_names <= package.members.keys()

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {target}.__contains__)
    assert set(groups) == set(commands) == {target} and all(not path.startswith("build/") for path in sources)
    for name in ("LICENSE", WRITER_DIR + "CMakeLists.txt", "plugins/format-common/write_manifest.cmake",
                 "tools/ci/check_png_writer.py", f"tools/ci/check_png_{color}_writer.py"):
        sources[name] = file_sha(ROOT / name)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    writer_id = package.add("bin/" + writer.name, checked(writer, expected_writer), "Qualified truecolor PNG writer",
                            source_ids, "derived_asset")
    host_ids = [package.members["bin/" + name] for name in PRODUCTS]
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact PNG crop verification receipt",
                (writer_id, *host_ids), "asset")
    package.add("README.md", (ROOT / WRITER_DIR / profile_doc).read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": f"qpx.png-{color}-writer-delivery/1", "providers": {provider: entry},
                "host_products": prior["host_products"], "host_source_sha256": EXPECTED_SOURCE,
                "host_delta": prior["host_delta"], "retained_handoff_sha256": parent_sha,
                "writer_inputs": sources, "writer_compile_command_sha256": commands[target]["sha256"]}
    if args.rgba:
        reader = ROOT / "build/png-reader"
        archive = reader / "png-reader-windows-x64.zip"
        digest = "01be20f6ccc7810e5eba75060577b348f3434f3d903df0d3eafdbf31f8ba5095"
        reader_admission = load(reader / "package-ready-admission.json")
        members = reader_admission["members"]
        assert file_sha(archive) == digest
        assert check_archive(archive, inventory([INVENTORY]), expected={
            path: row["material_id"] for path, row in members.items()}) == reader_admission["files"]
        manifest_sha = members["reader-plugins.json"]["sha256"]
        assert result["reader_manifest_sha256"] == manifest_sha
        metadata["reader_companion"] = {"filename": archive.name, "sha256": digest,
                                        "manifest_sha256": manifest_sha,
                                        "module_sha256": reader_admission["module_sha256"]}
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
