# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the exact stored-entry Loom provider, build inputs and Windows host."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha
from stage_ngff05 import borrow_as
from stage_ome_roi_writer import HOST_CACHE, HOST_DLLS, manifest_dict
from stage_svg_annotation_writer import DELTA_PREFIX, SOURCE_BASE, SOURCE_MANIFEST


BASE = ROOT / "build/gui-aggregation/catalogue-closure"
WORK = BASE / "loom-embedded"
HOST = BASE / "loom-sparse/handoff"
LOOM = BASE / "loom-writer/handoff"
KIT = ROOT / "build/arrow-matrix/package-1.0.0"
ORIGINAL_HEADERS = BASE / "loom/package-final"
INVENTORY = ROOT / "tests/fixtures/manifest.json"
TARGET = "qpx_loom_sparse_plugin"
PROVIDER = "org.qupathxx.loom-sparse"
MODULE_SHA = "6a48fe762588396a6e613bd9c634ef871dcb1c6162f8429302a1a09b6c3dd68e"
HOST_SHA = "d2abe44d1c12922e8d6317d71251d7beb1a228a572632d4239c3f806068a6850"
HOST_SOURCE_SHA = "6042b2318663e38ac69e9ebcaf09b73ddd6e7699d081e2ca6bbbe5400e1b74ce"
HOST_EXE = "qupathxx_format_import.exe"
SOURCE_PREFIXES = ("source/third_party/loom/", "source/static-inputs/", "source/frozen-sdk-interface/")


class Package(NgffPackage):
    material_prefix = "loom-embedded"


def verified_parent(parent, name, digest):
    record = load(parent / "package-admission.json")
    archive = parent / name
    assert record["admission_exit"] == 0 and file_sha(archive) == digest
    members = {path: entry["material_id"] for path, entry in record["members"].items()}
    assert check_archive(archive, inventory([INVENTORY]), expected=members) == record["files"]
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()
    check = WORK / "check-02.json"
    result = load(check)
    assert result["passed"] and len(result["checks"]) == 26 and result["module_sha256"] == MODULE_SHA
    assert result["cli_sha256"] == HOST_SHA
    host = verified_parent(HOST, "qupathxx-loom-sparse-1.0.0-windows-x64.zip",
                           "02fb0172394279179bc8a587f782f845999a561cf6539beb63c2cdb49d7edf49")
    loom = verified_parent(LOOM, "qupathxx-loom-writer-1.0.0-windows-x64.zip",
                           "1bd68878a96f82b9cf197928b80278c70757f3b5452cfe6deb6d73b41bb2b77c")
    raw_manifest = compiled_manifest(ROOT)
    previous = manifest_dict(checked(HOST / "package" / SOURCE_MANIFEST, host["host_source_sha256"]))
    current = manifest_dict(raw_manifest)
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert sha(raw_manifest) == HOST_SOURCE_SHA and previous.keys() <= current.keys()
    assert HOST_SOURCE_SHA in build_header and "#define QPX_ENV_PYTHON 0" in build_header
    changed = {name: digest for name, digest in current.items() if previous.get(name) != digest}
    kit = load(KIT.with_name(KIT.name+"-admission.json"))
    assert kit["admission_exit"] == 0
    package = Package(load(INVENTORY), "Native Loom sparse and embedded positions provider with matching Windows format CLI",
                      "loom_embedded_reader")
    host_ids = []
    host_names = {SOURCE_BASE, *(f"bin/{name}" for name in HOST_DLLS)}
    for name in host["members"]:
        if name.removeprefix(DELTA_PREFIX) in changed or name.startswith("licenses/reader/"):
            continue
        if name in host_names or name.startswith(("licenses/", DELTA_PREFIX)):
            if name.startswith("bin/"):
                assert file_sha(HOST_CACHE / "Release" / Path(name).name) == host["members"][name]["sha256"]
            package.borrow(name, HOST / "package", host)
            host_ids.append(package.members[name])
    for name, digest in sorted(changed.items()):
        host_ids.append(package.add(DELTA_PREFIX + name, checked(ROOT / name, digest), name))
    host_ids.append(package.add(SOURCE_MANIFEST, raw_manifest, "Exact native host source inputs"))
    executable = package.add("bin/" + HOST_EXE, checked(HOST_CACHE / "Release" / HOST_EXE, HOST_SHA),
                             HOST_EXE, host_ids, "derived_asset")
    parents = []
    for name in loom["members"]:
        if name.startswith(SOURCE_PREFIXES):
            package.borrow(name, LOOM / "package", loom)
            parents.append(package.members[name])
    for name in ("licenses/hdf5/LICENSE", "licenses/zlib/LICENSE"):
        parents.append(borrow_as(package, LOOM / "package", loom, name, "licenses/reader/" + name.removeprefix("licenses/")))

    cache = WORK / "cache"
    sources, groups, _, commands = msvc_inputs(ROOT, cache, {TARGET}.__contains__)
    assert set(groups) == set(commands) == {TARGET}
    original_prefix = ORIGINAL_HEADERS.relative_to(ROOT).as_posix()+"/"
    kit_prefix = KIT.relative_to(ROOT).as_posix()+"/"
    for path, digest in sorted(sources.items()):
        if path.startswith(original_prefix):
            assert package.identities[path.removeprefix(original_prefix)]["sha256"] == digest
        elif path.startswith(kit_prefix):
            name = path.removeprefix(kit_prefix)
            assert kit["members"][name]["sha256"] == digest
            parents.append(borrow_as(package, KIT, kit, name, "source/reader/"+name.removeprefix("source/")))
        elif path.startswith("plugins/"):
            parents.append(package.add("source/reader/"+path, checked(ROOT/path, digest), path))
        elif path == "cpp/include/qupathxx/matrix_spatial_plugin.h":
            parents.append(package.add("source/reader/format-plugin-kit/"+path.removeprefix("cpp/"),
                                       checked(ROOT/path, digest), path))
        elif path == "cpp/include/qupathxx/format_plugin.h":
            assert sources[kit_prefix+"source/format-plugin-kit/"+path.removeprefix("cpp/")] == digest
        else:
            assert path in ("build/format-family-plugins/sdk/include/qupathxx/sdk_abi.hpp",
                            cache.relative_to(ROOT).as_posix()+"/format_plugin_profile.hpp")
            checked(ROOT/path, digest)
    for name in ("share/qupathxx/format-plugin/profile.cmake", "share/qupathxx/format-plugin/LICENSE"):
        source = "source/format-plugin-kit/"+name
        parents.append(borrow_as(package, KIT, kit, source, "source/reader/format-plugin-kit/"+name))
    for name in ("LICENSE", "plugins/loom/CMakeLists.txt", "plugins/loom/source-lock.json",
                 "plugins/format-common/plugin_build.cmake", "plugins/format-common/format_plugin_profile.hpp.in",
                 "plugins/format-common/write_manifest.cmake", "tools/ci/check_loom_sparse.py"):
        parents.append(package.add("source/reader/"+name, (ROOT/name).read_bytes(), name))
    runtime = cache / "Release"
    manifest = runtime / "loom-sparse-format-plugins.json"
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["version"], entry["abi"], entry["contract"]) == (PROVIDER, "1.1.0", 5, "loom3-qpx-stored/1")
    binary = TARGET + ".dll"
    assert entry["module"] == {"path": binary, "sha256": MODULE_SHA} and not entry["dependencies"]
    reader = package.add("bin/"+binary, checked(runtime/binary, MODULE_SHA), "Qualified stored Loom reader",
                         parents, "derived_asset")
    package.add("bin/"+manifest.name, manifest.read_bytes(), "Digest-bound reader manifest", (reader,), "asset")
    package.add("verification/results.json", check.read_bytes(), "Exact stored Loom round-trip receipt",
                (reader, executable), "asset")
    package.add("README.md", (ROOT/"plugins/loom/SPARSE.md").read_bytes(), "Build and usage guide", kind="asset")
    metadata = {"schema": "qpx.loom-sparse-reader-delivery/1", "providers": {PROVIDER: entry},
                "host_products": {HOST_EXE: HOST_SHA}, "host_source_sha256": HOST_SOURCE_SHA,
                "host_delta": {**host["host_delta"], **changed},
                "reader_inputs": sources, "reader_compile_command_sha256": commands[TARGET]["sha256"]}
    staged = package.finish(args.output, MODULE_SHA, metadata, INVENTORY, args.write_inventory)
    with zipfile.ZipFile(args.zip, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for name in sorted(package.members):
            archive.write(args.output/name, name)
    count = check_archive(args.zip, inventory([INVENTORY]), expected=package.members)
    assert count == staged["files"]
    receipt = {"archive": args.zip.name, "sha256": file_sha(args.zip), "members": count}
    args.zip.with_suffix(".admission.json").write_bytes(encoded(receipt))
    print(json.dumps(receipt))


if __name__ == "__main__":
    main()
