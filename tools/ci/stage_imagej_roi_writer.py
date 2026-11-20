# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the qualified ImageJ ROI writer and matching Windows format CLI."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha
from stage_ome_roi_writer import HOST_CACHE, HOST_DLLS, INVENTORY, manifest_dict


PACKET = ROOT / "build/gui-aggregation/catalogue-closure/imagej-roi-writer"
PARENT = PACKET.parent / "tiff-label-writer/handoff"
BASE_ARCHIVE = "aa8f85119e1bf13af1b09368e69420821127defe50accd96b69ee9e2d1f4b94a"
EXPECTED_SOURCE = "30965789c32f97a0764af96419dab22ec237152cad2a4e2fd130522e8795eb0c"
EXPECTED_HOST = "2e862b894e9de2342b157d158a9bd76e5a4a7933ddb620abbf3a2e8fdfdc1a81"
EXPECTED_WRITER = "eb8e4554953bfe9f4383915b789ed8f77152ac64d4ea2b648f40edafcb652cee"
TARGET = "qpx_imagej_roi_writer"
PROVIDER = "org.qupathxx.imagej-roi-writer"
SOURCE_MANIFEST = "source/HOST-SOURCE-INPUTS.sha256"
SOURCE_BASE = "HOST-SOURCE-BASE.json"
CHANGED_SOURCE = "cpp/annotation_export.cpp"


class WriterPackage(NgffPackage):
    material_prefix = "imagej-roi-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = PACKET / "check-04.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 12
    assert result["module_sha256"] == EXPECTED_WRITER and result["cli_sha256"] == EXPECTED_HOST
    host = HOST_CACHE / "Release/qupathxx_format_import.exe"
    host_data = checked(host, EXPECTED_HOST)
    cache = PACKET / "cache"
    writer = cache / "Release" / (TARGET + ".dll")
    manifest = writer.with_name("imagej-roi-writer-plugins.json")
    writer_data = checked(writer, EXPECTED_WRITER)
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        PROVIDER, "annotation-write", 1, "1.0.0", "imagej-pixel-roi-zip-writer/1")
    assert entry["module"] == {"path": writer.name, "sha256": EXPECTED_WRITER} and not entry["dependencies"]

    old = PARENT / "package"
    parent_admission = load(PARENT / "package-admission.json")
    known = inventory([INVENTORY])
    base_zip = PARENT / "qupathxx-tiff-label-writer-1.0.0-windows-x64.zip"
    assert file_sha(base_zip) == BASE_ARCHIVE and parent_admission["admission_exit"] == 0
    expected = {name: row["material_id"] for name, row in parent_admission["members"].items()}
    assert check_archive(base_zip, known, expected=expected) == parent_admission["files"]
    previous = manifest_dict(checked(old / SOURCE_MANIFEST, parent_admission["host_source_sha256"]))
    raw_manifest = compiled_manifest(ROOT)
    current = manifest_dict(raw_manifest)
    assert sha(raw_manifest) == EXPECTED_SOURCE and previous.keys() == current.keys()
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert EXPECTED_SOURCE in build_header and "#define QPX_ENV_PYTHON 0" in build_header
    assert {name for name in current if previous[name] != current[name]} == {CHANGED_SOURCE}

    package = WriterPackage(load(INVENTORY), "Native ImageJ ROI ZIP writer and matching Windows CLI", "imagej_roi_writer")
    host_ids = []
    for name in parent_admission["members"]:
        if name == "source/host-delta/" + CHANGED_SOURCE:
            continue
        if name == SOURCE_BASE or name.startswith(("licenses/", "source/host-delta/")) or name in {
            f"bin/{dll}" for dll in HOST_DLLS
        }:
            if name.startswith("bin/"):
                assert file_sha(host.with_name(Path(name).name)) == parent_admission["members"][name]["sha256"]
            package.borrow(name, old, parent_admission)
            host_ids.append(package.members[name])
    delta = {**parent_admission["host_delta"], CHANGED_SOURCE: current[CHANGED_SOURCE]}
    host_ids.append(package.add("source/host-delta/" + CHANGED_SOURCE,
                                checked(ROOT / CHANGED_SOURCE, delta[CHANGED_SOURCE]), CHANGED_SOURCE))
    host_ids.append(package.add(SOURCE_MANIFEST, raw_manifest, "Exact native host source inputs"))
    notice = ROOT / "plugins/imagej_roi/licenses/ImageJ-LICENSE.txt"
    notice_id = "imagej-roi-LicenseRef-ImageJ-Public-Domain-618725ff649e43605de0fec0"
    notice_data = checked(notice, known[notice_id]["sha256"])
    package._member("licenses/imagej-reference/ImageJ-LICENSE.txt", notice_data, notice_id)
    package._member("source/writer/plugins/imagej_roi/licenses/ImageJ-LICENSE.txt", notice_data, notice_id)

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {TARGET}.__contains__)
    assert set(groups) == set(commands) == {TARGET} and all(not path.startswith("build/") for path in sources)
    for name in ("LICENSE", "plugins/imagej_roi/writer/CMakeLists.txt", "plugins/imagej_roi/writer/README.md",
                 "plugins/format-common/write_manifest.cmake", "tools/ci/check_imagej_roi_writer.py"):
        sources[name] = file_sha(ROOT / name)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    writer_id = package.add("bin/" + writer.name, writer_data, "Qualified ImageJ ROI ZIP writer",
                            [*source_ids, notice_id], "derived_asset")
    host_id = package.add("bin/" + host.name, host_data, "Qualified native format CLI", host_ids, "derived_asset")
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact saved-project verification receipt",
                (writer_id, host_id), "asset")
    package.add("README.md", (ROOT / "plugins/imagej_roi/writer/package.md").read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": "qpx.imagej-roi-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_sha256": EXPECTED_HOST, "host_source_sha256": EXPECTED_SOURCE, "host_delta": delta,
                "retained_handoff_sha256": BASE_ARCHIVE, "writer_inputs": sources,
                "writer_compile_command_sha256": commands[TARGET]["sha256"]}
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
