# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the exact qualified OME-TIFF writer and Windows native CLIs."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha
from stage_ome_roi_writer import HOST_CACHE, HOST_DLLS, INVENTORY, manifest_dict


PACKET = ROOT / "build/gui-aggregation/catalogue-closure/ome-tiff-writer"
PARENT = PACKET.parent / "imagej-roi-writer/handoff-final"
BASE_ARCHIVE = "e10c7adccbedd1134017e37c3475ecf043b6f3d192d779eaaaf929a474a38833"
EXPECTED_SOURCE = "5e9908171b72369ee2f44ee35464c8b102de9434c8f52f19d92a7c09decb9446"
PRODUCTS = {
    "qupathxx_region.exe": ("region_sha256", "1d031aa65fe1fd747873f0024594da185903dcfcc1b938dee9fc25529800f006"),
    "qupathxx_format_import.exe": ("catalog_host_sha256", "067be8fb871f20098d1cf520357f89fa5af0c8f66644c4cea8d4a7a4fb8d8145"),
}
EXPECTED_WRITER = "9d7789c564edfbcc0986cbd43a5dc9ffc34a854bed83ee8fd6de6bbcd53e1786"
TARGET = "qpx_ome_tiff_writer"
PROVIDER = "org.qupathxx.ome-tiff-writer"
SOURCE_MANIFEST = "source/HOST-SOURCE-INPUTS.sha256"
SOURCE_BASE = "HOST-SOURCE-BASE.json"
DELTA_PREFIX = "source/host-delta/"
WRITER_DIR = "plugins/ome_tiff_writer/"


class WriterPackage(NgffPackage):
    material_prefix = "ome-tiff-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    parser.add_argument("--stack", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    packet, parent, archive_sha = PACKET, PARENT, BASE_ARCHIVE
    target, provider, format_id = TARGET, PROVIDER, "ome-tiff"
    abi, contract, readme, verification, checks = 1, "ome-tiff-2016-06-planar-raw/1", "README.md", "check-02.json", 13
    expected_writer, host_source, products = EXPECTED_WRITER, EXPECTED_SOURCE, PRODUCTS
    base_name = "qupathxx-imagej-roi-writer-1.0.0-windows-x64.zip"
    if args.stack:
        packet, parent = PACKET.with_name("ome-tiff-stack-writer"), PACKET.with_name("ome-zarr-stack-writer") / "handoff"
        base_name = "qupathxx-ome-zarr-stack-writer-1.0.0-windows-x64.zip"
        archive_sha = "91edb5b2e818377a90acf18cc8161da9bf1efc87aee89e541958c8d28b965427"
        target, provider, format_id = "qpx_ome_tiff_stack_writer", "org.qupathxx.ome-tiff-stack-writer", "ome-tiff-stack"
        abi, contract, readme, verification, checks = 4, "ome-tiff-2016-06-xyczt-raw/1", "STACK.md", "check-03.json", 12
        expected_writer = "892aa6cb4d15b1e79b9e2a427fab132a7f58e5c3ca80a28c1d8a591ced6df669"
        host_source = "593952ff82145e64c1af097fd6ef7f4a5cd5c75754b7479b10e56f1e8e15a6ff"
        products = {"qupathxx_region.exe": ("region_sha256", "74f0e038778c23b493bf3115e4dd8b851021feae0fc51d7d232d76fff39b960d"),
                    "qupathxx_format_import.exe": ("catalog_host_sha256", "a46e06b5efde719057741377b49806c53c19760acdbce022202aa004864c8e52")}
    validation = packet / verification
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == checks
    assert result["module_sha256"] == expected_writer
    host_bin = HOST_CACHE / "Release"
    for key, expected in products.values():
        assert result[key] == expected

    cache = packet / "cache"
    writer = cache / "Release" / (target + ".dll")
    manifest = writer.with_name(f"{format_id}-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        provider, "image-write", abi, "1.0.0", contract)
    assert entry["module"] == {"path": writer.name, "sha256": expected_writer} and not entry["dependencies"]

    old = parent / "package"
    prior = load(parent / "package-admission.json")
    original_zip = parent / base_name
    assert file_sha(original_zip) == archive_sha and prior["admission_exit"] == 0
    prior_ids = {name: row["material_id"] for name, row in prior["members"].items()}
    assert check_archive(original_zip, inventory([INVENTORY]), expected=prior_ids) == prior["files"]
    previous = manifest_dict(checked(old / SOURCE_MANIFEST, prior["host_source_sha256"]))
    raw_manifest = compiled_manifest(ROOT)
    current = manifest_dict(raw_manifest)
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert sha(raw_manifest) == host_source and previous.keys() <= current.keys()
    assert host_source in build_header and "#define QPX_ENV_PYTHON 0" in build_header
    changed = {name: digest for name, digest in current.items() if previous.get(name) != digest}
    delta = {**prior["host_delta"], **changed}

    package_key = format_id.replace("-", "_") + "_writer"
    package = WriterPackage(load(INVENTORY), "Native OME-TIFF writer and matching Windows CLIs", package_key)
    package.material_prefix = f"{format_id}-writer"
    host_ids = []
    for name in prior["members"]:
        if name.removeprefix(DELTA_PREFIX) in changed or name.startswith("licenses/imagej-reference/"):
            continue
        if name in {f"bin/{dll}" for dll in HOST_DLLS}:
            assert file_sha(host_bin / Path(name).name) == prior["members"][name]["sha256"]
        elif name != SOURCE_BASE and not name.startswith(("licenses/", DELTA_PREFIX)):
            continue
        package.borrow(name, old, prior)
        host_ids.append(package.members[name])
    for name, digest in sorted(changed.items()):
        host_ids.append(package.add(DELTA_PREFIX + name, checked(ROOT / name, digest), name))
    host_ids.append(package.add(SOURCE_MANIFEST, raw_manifest, "Exact native host source inputs"))

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {target}.__contains__)
    assert set(groups) == set(commands) == {target} and all(not path.startswith("build/") for path in sources)
    for name in ("LICENSE", WRITER_DIR + "CMakeLists.txt", "plugins/format-common/write_manifest.cmake",
                 "tools/ci/check_ome_tiff_writer.py"):
        sources[name] = file_sha(ROOT / name)
    if args.stack:
        checker = "tools/ci/check_ome_tiff_stack_writer.py"
        sources[checker] = file_sha(ROOT / checker)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    writer_id = package.add("bin/" + writer.name, checked(writer, expected_writer), "Qualified OME-TIFF writer",
                            source_ids, "derived_asset")
    host_materials = [package.add("bin/" + name, checked(host_bin / name, expected), name, host_ids, "derived_asset")
                      for name, (_, expected) in products.items()]
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact raw crop verification receipt",
                (writer_id, *host_materials), "asset")
    package.add("README.md", (ROOT / WRITER_DIR / readme).read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": f"qpx.{format_id}-writer-delivery/1", "providers": {provider: entry},
                "host_products": {name: digest for name, (_, digest) in products.items()},
                "host_source_sha256": host_source, "host_delta": delta, "retained_handoff_sha256": archive_sha,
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
