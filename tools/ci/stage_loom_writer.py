# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the qualified Loom writer using the admitted matrix-writer host and static inputs."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_h5ad_writer import EXPECTED_HOST, EXPECTED_SOURCE, HOST_DLLS, INVENTORY, PACKET as H5AD
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha


PACKET = H5AD.parent / "loom-writer"
PROVIDER = "org.qupathxx.loom-writer"
TARGET = "qpx_loom_writer"
EXPECTED_WRITER = "e6c2d206d0fe7d2acfed0cb423737e914348c037f406c155ab30c1a733a626c9"
BASE_ARCHIVE = "6e7dbcd8e9058ce34248e94516253d54cd202d574a57bb9a236558cc9252f297"
STATIC_PATHS = ("source/third_party/loom/", "source/static-inputs/", "source/frozen-sdk-interface/")


class WriterPackage(NgffPackage):
    material_prefix = "loom-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--zip", required=True, type=Path)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = PACKET / "check-01.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 19
    assert result["module_sha256"] == EXPECTED_WRITER and result["cli_sha256"] == EXPECTED_HOST
    cache = PACKET / "cache"
    writer = cache / "Release" / (TARGET + ".dll")
    manifest = writer.with_name("loom-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        PROVIDER, "matrix-write", 1, "1.0.0", "loom3-typed-matrix-writer/1")
    assert entry["module"] == {"path": writer.name, "sha256": EXPECTED_WRITER} and not entry["dependencies"]
    writer_data = checked(writer, EXPECTED_WRITER)

    host_base = H5AD / "handoff-final"
    host_stage = host_base / "package"
    admission = load(host_base / "package-admission.json")
    host_receipt = load(host_base / "offline-host.json")
    assert admission["admission_exit"] == 0 and admission["host_sha256"] == EXPECTED_HOST
    assert host_receipt["passed"] and host_receipt["python_disabled"]
    assert admission["host_source_sha256"] == host_receipt["compiled_source_sha256"] == EXPECTED_SOURCE
    archive = host_base / "qupathxx-h5ad-writer-1.0.0-windows-x64.zip"
    assert file_sha(archive) == BASE_ARCHIVE
    archive_members = {name: row["material_id"] for name, row in admission["members"].items()}
    assert check_archive(archive, inventory([INVENTORY]), expected=archive_members) == admission["files"]
    package = WriterPackage(load(INVENTORY), "Native Loom 3 writer and matching Windows format CLI", "loom_writer")
    for name in admission["members"]:
        if (name.startswith((*STATIC_PATHS, "source/host-delta/", "licenses/")) or
                name in {"bin/qupathxx_format_import.exe", "source/HOST-SOURCE-INPUTS.sha256",
                         "HOST-SOURCE-BASE.json", *("bin/" + dll for dll in HOST_DLLS)}):
            package.borrow(name, host_stage, admission)
    assert sha(package.files["bin/qupathxx_format_import.exe"]) == EXPECTED_HOST
    assert sha(package.files["source/HOST-SOURCE-INPUTS.sha256"]) == EXPECTED_SOURCE

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {TARGET}.__contains__)
    assert set(groups) == set(commands) == {TARGET}
    derivation = json.loads(package.files["source/frozen-sdk-interface/DERIVATION.json"])
    generated = derivation["header"]["sha256"]
    static = [name for name in package.members if name.startswith(STATIC_PATHS)]
    allowed = {sha(package.files[name]) for name in static} | {generated}
    for name, digest in sources.items():
        if name.startswith("build/"):
            assert digest in allowed, name

    own = {name: digest for name, digest in sources.items() if not name.startswith("build/")}
    for name in ("LICENSE", "plugins/loom/writer/CMakeLists.txt", "plugins/loom/writer/README.md",
                 "plugins/loom/source-lock.json", "plugins/format-common/write_manifest.cmake",
                 "tools/ci/check_project_loom_export.py"):
        own[name] = file_sha(ROOT / name)
    own_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
               for name, digest in sorted(own.items())]
    writer_id = package.add("bin/" + writer.name, writer_data, "Verified native Loom 3 writer",
                            [*own_ids, *(package.members[name] for name in static)], "derived_asset")
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact saved-project verification receipt",
                (writer_id, package.members["bin/qupathxx_format_import.exe"]), "asset")
    package.add("README.md", (ROOT / "plugins/loom/writer/package.md").read_bytes(), "Install and offline build instructions",
                kind="asset")
    metadata = {"schema": "qpx.loom-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_sha256": EXPECTED_HOST, "host_source_sha256": EXPECTED_SOURCE,
                "host_delta": admission["host_delta"], "retained_handoff_sha256": BASE_ARCHIVE,
                "writer_compiled_inputs": sources, "writer_compile_command_sha256": commands[TARGET]["sha256"]}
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
