# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the verified H5AD module and native host with exact offline inputs."""
import argparse
import json
from pathlib import Path
import re
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, SDK, checked, encoded, file_sha, load, sha
from stage_ome_roi_writer import FROZEN, HOST_CACHE, HOST_DLLS, HOST_NOTICE_COMPONENTS, INVENTORY, manifest_dict


PACKET = ROOT / "build/gui-aggregation/catalogue-closure/h5ad-writer"
LOOM = PACKET.parent / "loom"
PROVIDER = "org.qupathxx.h5ad-writer"
EXPECTED_SOURCE = "6edfb9a5551d6ca1d249240c0ec6a15cab2bb7de9d32b3d691754f5d8cf4c666"
EXPECTED_HOST = "0452781217c06f6d5eda6ba6a5be62099e2c1b23bb896e47cabec20898263582"
EXPECTED_WRITER = "39385d65d9ba917da35c0b12d92b312eb05c89cffe0ef0ccfdad91d1a071c57f"


class WriterPackage(NgffPackage):
    material_prefix = "h5ad-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = PACKET / "project-check-05.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 23
    cache = PACKET / "admitted"
    writer = cache / "Release/qpx_h5ad_writer.dll"
    manifest = writer.with_name("h5ad-writer-plugins.json")
    host = HOST_CACHE / "Release/qupathxx_format_import.exe"
    writer_data = checked(writer, EXPECTED_WRITER)
    host_data = checked(host, EXPECTED_HOST)
    assert result["module_sha256"] == EXPECTED_WRITER and result["cli_sha256"] == EXPECTED_HOST
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        PROVIDER, "matrix-write", 1, "1.0.0", "anndata-csr-writer/1")
    assert entry["module"] == {"path": writer.name, "sha256": EXPECTED_WRITER} and not entry["dependencies"]

    source_body = compiled_manifest(ROOT)
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert re.search(r'source_sha256\[\]="([a-f0-9]{64})"', build_header)[1] == sha(source_body) == EXPECTED_SOURCE
    assert "#define QPX_ENV_PYTHON 0" in build_header
    current = manifest_dict(source_body)
    previous = manifest_dict((FROZEN / "SOURCE-INPUTS.sha256").read_bytes())
    assert previous.keys() <= current.keys()
    delta = {name: digest for name, digest in current.items() if previous.get(name) != digest}
    retained = FROZEN / "windows-native-handoff"
    archives = {role: load(retained / "handoff.json")["archives"][role]
                for role in ("native", "source", "dependency_source")}
    for row in archives.values():
        checked(retained / row["filename"], row["sha256"])
    with zipfile.ZipFile(retained / archives["source"]["filename"]) as archive:
        assert all(sha(archive.read(name)) == digest for name, digest in previous.items())

    known = inventory([INVENTORY])
    package = WriterPackage(load(INVENTORY), "Native AnnData CSR writer and matching Windows format CLI", "h5ad_writer")
    members = next(iter(load(FROZEN / "windows-handoff-materials.json")["release_profiles"].values()))["stages"]["native"]
    runtime_parents = []
    with zipfile.ZipFile(retained / archives["native"]["filename"]) as archive:
        for item in members:
            name, ident = item["path"], item["material_id"]
            role = Path(name).parts
            if name not in HOST_DLLS and not (role[0] == "licenses" and role[1] in HOST_NOTICE_COMPONENTS):
                continue
            data = archive.read(name)
            assert sha(data) == known[ident]["sha256"]
            if name in HOST_DLLS:
                assert sha(data) == file_sha(host.with_name(name))
                name = "bin/" + name
            package._member(name, data, ident)
            runtime_parents.append(ident)

    loom = LOOM / "package-final"
    admission = load(LOOM / "package-final-admission.json")
    assert admission["admission_exit"] == 0
    borrowed = [n for n in admission["members"] if n.startswith((
        "source/third_party/loom/", "source/frozen-sdk-interface/", "licenses/zlib/"))]
    for name in borrowed:
        package.borrow(name, loom, admission)
    dep_parents = [package.members[name] for name in borrowed]
    abi_inputs = load(loom / "source/frozen-sdk-interface/DERIVATION.json")
    abi = checked(SDK / "include/qupathxx/sdk_abi.hpp", abi_inputs["header"]["sha256"])
    template = package.files["source/frozen-sdk-interface/cmake/sdk_abi.hpp.in"]
    assert template.replace(b"@MSVC_VERSION@", b"1944") == abi
    package._member("source/static-inputs/sdk_abi.hpp.in", template,
                    package.members["source/frozen-sdk-interface/cmake/sdk_abi.hpp.in"])
    deps = load(loom / "COMPANIONS.json")
    sources = {item["license_id"]: item["material_id"] for item in deps["corresponding_dependency_sources"]}
    static_ids = []
    for dep, license_id, attribution in (("hdf5", "BSD-3-Clause", "The HDF Group and contributors"),
                                         ("zlib", "Zlib", "Jean-loup Gailly, Mark Adler and contributors")):
        name = f"qpx-{dep}.lib"
        row = deps["private_static_libraries"][dep]
        binary = checked(SDK / "lib/qupathxx/deps" / name, row["sha256"])
        assert len(binary) == row["bytes"]
        parents = [sources[license_id], *[package.members[n] for n in borrowed if f"/loom/{dep}/" in n]]
        static_ids.append(package.licensed(f"source/static-inputs/lib/{name}", binary, f"Exact FP04 static {dep} build",
                                           license_id, parents, "derived_asset", attribution,
                                           f"Original dependency archive and notices under licenses/{dep}"))

    compiled, groups, _, commands = msvc_inputs(ROOT, cache, {"qpx_h5ad_writer", "qpx_h5ad_writer_probe"}.__contains__)
    assert set(groups) == set(commands) == {"qpx_h5ad_writer", "qpx_h5ad_writer_probe"}
    available = {sha(package.files[n]) for n in borrowed}
    for name, digest in compiled.items():
        if name.startswith("build/"):
            assert digest in available or digest == sha(abi), name
    first_party = {name: digest for name, digest in compiled.items() if not name.startswith("build/")}
    for name in ("plugins/h5ad_writer/CMakeLists.txt", "plugins/h5ad_writer/README.md",
                 "plugins/format-common/write_manifest.cmake", "LICENSE",
                 "tools/ci/check_project_h5ad_export.py", "tools/ci/check_h5ad_writer.py"):
        first_party[name] = file_sha(ROOT / name)
    writer_sources = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                      for name, digest in sorted(first_party.items())]
    delta_ids = [package.add("source/host-delta/" + name, checked(ROOT / name, digest), name)
                 for name, digest in sorted(delta.items())]
    manifest_id = package.add("source/HOST-SOURCE-INPUTS.sha256", source_body, "Exact compiled host source list")
    base_id = package.add("HOST-SOURCE-BASE.json", encoded(archives), "Matching native, source and dependency archives", kind="asset")
    writer_id = package.add("bin/" + writer.name, writer_data, "Verified H5AD writer",
                            [*writer_sources, *static_ids, *dep_parents], "derived_asset")
    host_id = package.add("bin/" + host.name, host_data, "Verified native project export host",
                          [manifest_id, base_id, *delta_ids, *runtime_parents], "derived_asset")
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Exact writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact saved-project check receipt",
                (writer_id, host_id), "asset")
    package.add("README.md", (ROOT / "plugins/h5ad_writer/package.md").read_bytes(), "Install and offline build instructions", kind="asset")
    metadata = {"schema": "qpx.h5ad-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_sha256": EXPECTED_HOST, "host_source_sha256": EXPECTED_SOURCE, "host_delta": delta,
                "writer_compiled_inputs": compiled, "writer_targets": groups,
                "writer_compile_commands": {name: row["sha256"] for name, row in commands.items()}}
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
