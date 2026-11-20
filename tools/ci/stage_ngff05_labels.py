# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the exact NGFF 0.5 label workflow and both offline rebuild kits."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_ngff05 import ImagePackage, INVENTORY, LABELS, PACKET
from stage_ngff_labels import ROOT, checked, file_sha, load


PROVIDER = "org.qupathxx.ngff05-labels"
MODULE = "qpx_ngff05_labels_plugin.dll"
HOST = "qupathxx_labels.exe"
LABEL_RECIPES = (
    "plugins/ngff05/CMakeLists.txt", "plugins/ngff05/Blosc.cmake",
    "plugins/ngff05/BloscDecoder.cmake", "plugins/ngff05/Snappy.cmake", "plugins/ngff05/Zstd.cmake",
    "plugins/image-common/plugin_build.cmake", "plugins/image-common/reader_plugin_profile.hpp.in",
    "plugins/image-common/stage_sdk_runtime.cmake", "plugins/image-common/write_manifest.cmake",
    "plugins/blosc-bytes/source-lock.json", "plugins/parquet_matrix/decoder-sources.json",
)


def build_inputs(cache, targets):
    paths, sources, _, commands = msvc_inputs(ROOT, cache, targets.__contains__)
    assert set(sources) == set(commands) == targets and all(sources.values())
    return paths, {"targets": sources, "compile_command_sha256": {k: v["sha256"] for k, v in commands.items()}}


def borrow_as(package, source, admission, name, destination):
    record = admission["members"][name]
    data = checked(source / name, record["sha256"])
    assert len(data) == record["bytes"]
    package._member(destination, data, record["material_id"])
    return record["material_id"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("output", "zip", "work"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()
    work = args.work.resolve()
    host_cache = work / "host-cache"
    label_cache = PACKET / "labels-cache"
    runtime = host_cache / "Release"
    validation_path = work / "host-validation-02/results.json"
    validation = load(validation_path)
    assert validation["passed"]
    for name, digest in (validation["runtime_sha256"] | validation["manifest_sha256"]).items():
        assert file_sha(runtime / name) == digest, name

    image = PACKET / "chunk-keys/package-v118"
    image_admission = load(image.with_name(image.name + "-admission.json"))
    legacy = LABELS / "package-final"
    legacy_admission = load(legacy.with_name(legacy.name + "-admission.json"))
    assert image_admission["admission_exit"] == legacy_admission["admission_exit"] == 0
    availability = load(image / "FROZEN-SOURCE-AVAILABILITY.json")
    for row in (availability["core"], availability["first_party_source"]):
        assert file_sha(Path(row["path"])) == row["sha256"]
    for row in availability["upstream_sources"]:
        assert file_sha(Path(row["local_path"])) == row["sha256"]
    package = ImagePackage(load(INVENTORY), "NGFF 0.5 integral label workflow for Windows x64",
                           "ngff05_label_workflow")

    for name in image_admission["members"]:
        if name.startswith("source/"):
            borrow_as(package, image, image_admission, name, "source/image/" + name.removeprefix("source/"))
        elif name.startswith(("bin/", "licenses/")) or name == "FROZEN-SOURCE-AVAILABILITY.json":
            package.borrow(name, image, image_admission)
    borrow_as(package, image, image_admission, "SOURCE.json", "source/image/SOURCE.json")
    assert all(package.identities[name]["sha256"] == file_sha(runtime / Path(name).name)
               for name in package.members if name.startswith("bin/"))
    for name in legacy_admission["members"]:
        if name.startswith("licenses/") and name not in package.members:
            package.borrow(name, legacy, legacy_admission)
        if name.startswith("native/label-objects/") or name in ("bin/geos.dll", "bin/geos_c.dll"):
            package.borrow(name, legacy, legacy_admission)
            if name.startswith("bin/"):
                assert package.identities[name]["sha256"] == file_sha(runtime / Path(name).name)

    host_paths, host_inputs = build_inputs(host_cache, {"qupathxx_ngff_labels_native", "qupathxx_labels"})
    host_source = work / "host-source"
    host_prefix = host_source.relative_to(ROOT).as_posix() + "/"
    host_recipe = "examples/ngff_labels_host/CMakeLists.txt"
    host_paths[host_prefix + host_recipe] = file_sha(host_source / host_recipe)
    host_parents = [ident for name, ident in package.members.items()
                    if name.startswith(("native/label-objects/", "bin/"))]
    host_staged = {}
    abi_path = "build/format-family-plugins/sdk/include/qupathxx/sdk_abi.hpp"
    for path, digest in sorted(host_paths.items()):
        if path == abi_path:
            assert digest == availability["required_external_abi_header"]["sha256"]
            host_staged[path] = {"sha256": digest, "external": True}
            continue
        assert path.startswith(host_prefix), path
        suffix = path.removeprefix(host_prefix)
        staged = "source/host/" + suffix
        if suffix == "cpp/ngff_label_mask.cpp":
            host_parents.append(package.add(staged, checked(ROOT / suffix, digest), suffix))
        else:
            original = "source/" + suffix
            assert legacy_admission["members"][original]["sha256"] == digest
            host_parents.append(borrow_as(package, legacy, legacy_admission, original, staged))
        host_staged[path] = {"sha256": digest, "member": staged}
    # Retain the matching scientific source as well as the pinned objects.
    for original in legacy_admission["members"]:
        suffix = original.removeprefix("source/")
        staged = "source/host/" + suffix
        if original.startswith(("source/cpp/", "source/third_party/native-overlay/")) or original == "source/LICENSE":
            if staged not in package.members:
                borrow_as(package, legacy, legacy_admission, original, staged)
    host_inputs["inputs"] = host_staged

    label_paths, label_inputs = build_inputs(label_cache, {"qpx_ngff05_labels_plugin", "ngff05_zstd",
                                                          "ngff05_blosc", "snappy"})
    label_paths.update({path: file_sha(ROOT / path) for path in LABEL_RECIPES})
    original_inputs = (PACKET / "chunk-keys/Relocated 1.18/source").relative_to(ROOT).as_posix() + "/"
    generated_prefix = label_cache.relative_to(ROOT).as_posix() + "/"
    label_parents = []
    label_staged = {}
    for path, digest in sorted(label_paths.items()):
        if path.startswith(original_inputs):
            suffix = path.removeprefix(original_inputs)
            original = "source/" + suffix
            assert image_admission["members"][original]["sha256"] == digest
            staged = "source/label/" + suffix
            ident = borrow_as(package, image, image_admission, original, staged)
        elif path.startswith(("cpp/", "plugins/")):
            staged = "source/label/" + path
            ident = package.add(staged, checked(ROOT / path, digest), path)
        elif path == abi_path or path.startswith(generated_prefix):
            if path == abi_path:
                assert digest == availability["required_external_abi_header"]["sha256"]
            else:
                relative = path.removeprefix(generated_prefix)
                assert relative.startswith(("zstd-inputs/", "blosc-inputs/", "snappy-inputs/", "snappy-build/")) or relative in (
                    "reader_plugin_profile.hpp", "ngff05_blosc.c"), relative
            label_staged[path] = {"sha256": digest, "recipe_input": True}
            continue
        else:
            raise ValueError("Unexpected label compile input: " + path)
        label_parents.append(ident)
        label_staged[path] = {"sha256": digest, "member": staged}
    for suffix in ("LICENSE", "reader-plugin-kit/share/qupathxx/reader-plugin/profile.cmake",
                   "reader-plugin-kit/share/qupathxx/reader-plugin/LICENSE", "third_party/zstd-1.5.7.tar.gz",
                   "third_party/c-blosc-v1.21.6.tar.gz", "third_party/snappy-1.2.2.tar.gz"):
        label_parents.append(borrow_as(package, image, image_admission, "source/" + suffix, "source/label/" + suffix))
    label_inputs["inputs"] = label_staged
    for name in ("tools/ci/make_ngff05_labels_fixture.py", "cpp/tests/ngff_label_workflow_tests.cpp",
                 "docs/benchmarks/ngff05/README.md", "docs/label-analysis.md"):
        package.add("source/verification/" + name, (ROOT / name).read_bytes(), name)

    digest = file_sha(runtime / MODULE)
    assert digest == file_sha(label_cache / "Release" / MODULE)
    label_manifest = "ngff05-label-reader-plugins.json"
    workflow_manifest = "ngff05-label-workflow-plugins.json"
    entry, = load(runtime / label_manifest)["plugins"]
    assert (entry["provider_id"], entry["version"], entry["contract"]) == (PROVIDER, "1.0.0", "ngff05-zarr3-integral-labels/1")
    assert entry["module"] == {"path": MODULE, "sha256": digest}
    assert entry["dependencies"] == [{"path": "libopenslide-1.dll", "sha256": file_sha(runtime / "libopenslide-1.dll")}]
    image_entry, = load(runtime / "ngff05-reader-plugins.json")["plugins"]
    assert load(runtime / workflow_manifest)["plugins"] == [image_entry, entry]
    external = package.members["FROZEN-SOURCE-AVAILABILITY.json"]
    label_id = package.add("bin/" + MODULE, (runtime / MODULE).read_bytes(), "Validated integral label module",
                           [*label_parents, external, package.members["bin/libopenslide-1.dll"]], "derived_asset")
    host_id = package.add("bin/" + HOST, (runtime / HOST).read_bytes(), "Validated native CLI overlay",
                          [*host_parents, external], "derived_asset")
    package.add("bin/" + label_manifest, (runtime / label_manifest).read_bytes(), "Exact label manifest", (label_id,), "asset")
    package.add("bin/" + workflow_manifest, (runtime / workflow_manifest).read_bytes(), "Validated workflow manifest",
                (label_id, package.members["bin/qpx_ngff05_plugin.dll"]), "asset")
    package.add("NOTICE.txt", (ROOT / "plugins/ngff05/label-package-notice.txt").read_bytes(),
                "Component terms and corresponding-source availability", kind="notice")
    package.add("README.md", (ROOT / "plugins/ngff05/label-package.md").read_bytes(), "Windows install and rebuild guide", kind="asset")
    package.add("validation.json", validation_path.read_bytes(), "Exact CLI import and replay receipt", (host_id, label_id), "asset")
    metadata = {"schema": "qpx.ngff05-label-workflow-delivery/1",
                "providers": {entry["provider_id"]: entry, image_entry["provider_id"]: image_entry},
                "host_sha256": file_sha(runtime / HOST), "validation_sha256": file_sha(validation_path),
                "host_build": host_inputs, "label_build": label_inputs}
    staged = package.finish(args.output, digest, metadata, INVENTORY, args.write_inventory)
    with zipfile.ZipFile(args.zip, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for member in sorted(package.members):
            archive.write(args.output / member, member)
    count = check_archive(args.zip, inventory([INVENTORY]), expected=package.members)
    assert count == staged["files"]
    print(json.dumps({"archive": args.zip.name, "sha256": file_sha(args.zip), "members": count}))


if __name__ == "__main__":
    main()
