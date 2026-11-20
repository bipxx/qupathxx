# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the qualified TIFF label writer and matching Windows native CLIs."""

import argparse
import json
from pathlib import Path
import re
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha
from stage_ome_roi_writer import FROZEN, HOST_CACHE, HOST_DLLS, HOST_NOTICE_COMPONENTS, INVENTORY, manifest_dict


PACKET = ROOT / "build/gui-aggregation/catalogue-closure/tiff-label-writer"
PROVIDER = "org.qupathxx.tiff-label-writer"
TARGET = "qpx_tiff_label_writer"
EXPECTED_SOURCE = "a026c8415e9520dcdd0eb15dabf6b6e43a07bdf664bd6a68935f41f32eec405b"
EXPECTED_WRITER = "f9b43fa1be11d83759c95d60f53308da69de3aa9ddbf9c42739b0da5ce7f3513"
HOSTS = {"qupathxx_labels.exe", "qupathxx_batch.exe", "qupathxx_format_import.exe"}


class WriterPackage(NgffPackage):
    material_prefix = "tiff-label-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = PACKET / "project-04.json"
    checks = load(validation)
    assert checks["passed"] and checks["abi_checks"] == 10 and len(checks["project_checks"]) == 14
    assert checks["module_sha256"] == EXPECTED_WRITER
    products = {row["file"]: row["sha256"] for row in load(PACKET / "host-products.json")}
    qualified = PACKET / "relocated-cli"
    host_data = {name: checked(qualified / name, products[name]) for name in HOSTS}
    assert all(file_sha(HOST_CACHE / "Release" / name) == products[name] for name in HOSTS)
    cache = PACKET / "cache"
    writer = cache / "Release" / (TARGET + ".dll")
    manifest = writer.with_name("tiff-label-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        PROVIDER, "label-write", 1, "1.0.0", "tiff-single-plane-integer-labels/1")
    assert entry["module"] == {"path": writer.name, "sha256": EXPECTED_WRITER} and not entry["dependencies"]
    data = checked(writer, EXPECTED_WRITER)

    source_body = compiled_manifest(ROOT)
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert re.search(r'source_sha256\[\]="([a-f0-9]{64})"', build_header)[1] == sha(source_body) == EXPECTED_SOURCE
    assert "#define QPX_ENV_PYTHON 0" in build_header
    current = manifest_dict(source_body)
    baseline = manifest_dict((FROZEN / "SOURCE-INPUTS.sha256").read_bytes())
    assert baseline.keys() <= current.keys()
    delta = {name: digest for name, digest in current.items() if baseline.get(name) != digest}
    retained = FROZEN / "windows-native-handoff"
    index = load(retained / "handoff.json")
    archives = {role: index["archives"][role] for role in ("native", "source", "dependency_source")}
    for row in archives.values():
        assert file_sha(retained / row["filename"]) == row["sha256"]
    with zipfile.ZipFile(retained / archives["source"]["filename"]) as original:
        assert all(sha(original.read(name)) == digest for name, digest in baseline.items())

    known = inventory([INVENTORY])
    package = WriterPackage(load(INVENTORY), "Native TIFF label writer and Windows labels and batch CLIs", "tiff_label_writer")
    members = next(iter(load(FROZEN / "windows-handoff-materials.json")["release_profiles"].values()))["stages"]["native"]
    runtime = []
    with zipfile.ZipFile(retained / archives["native"]["filename"]) as original:
        for item in members:
            name, ident = item["path"], item["material_id"]
            parts = Path(name).parts
            if name not in HOST_DLLS and not (parts[0] == "licenses" and parts[1] in HOST_NOTICE_COMPONENTS):
                continue
            body = original.read(name)
            assert sha(body) == known[ident]["sha256"]
            if name in HOST_DLLS:
                assert body == (qualified / name).read_bytes()
                name = "bin/" + name
            package._member(name, body, ident)
            runtime.append(ident)

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {TARGET}.__contains__)
    assert set(groups) == set(commands) == {TARGET}
    assert all(not name.startswith("build/") for name in sources)
    for name in ("LICENSE", "plugins/tiff_label_writer/CMakeLists.txt", "plugins/tiff_label_writer/README.md",
                 "plugins/format-common/write_manifest.cmake", "tools/ci/check_tiff_label_writer.py"):
        sources[name] = file_sha(ROOT / name)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    host_parents = [package.add("source/host-delta/" + name, checked(ROOT / name, digest), name)
                    for name, digest in sorted(delta.items())]
    host_parents += [package.add("source/HOST-SOURCE-INPUTS.sha256", source_body, "Exact host source inputs"),
                     package.add("HOST-SOURCE-BASE.json", encoded(archives), "Matching native and source archives", kind="asset")]
    writer_id = package.add("bin/" + writer.name, data, "Qualified TIFF label writer", source_ids, "derived_asset")
    host_ids = [package.add("bin/" + name, host_data[name], "Qualified native " + name,
                            [*host_parents, *runtime], "derived_asset") for name in sorted(HOSTS)]
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact ABI and saved-project verification receipt",
                (writer_id, *host_ids), "asset")
    package.add("README.md", (ROOT / "plugins/tiff_label_writer/package.md").read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": "qpx.tiff-label-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_sha256": {name: products[name] for name in sorted(HOSTS)}, "host_source_sha256": EXPECTED_SOURCE,
                "host_delta": delta, "writer_inputs": sources, "writer_compile_command_sha256": commands[TARGET]["sha256"]}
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
