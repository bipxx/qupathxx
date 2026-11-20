# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the validated native OME ROI writer, host and exact source overlay."""
import argparse
import json
from pathlib import Path
import re
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff05 import INVENTORY
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha


NATIVE = ROOT / "build/native-format-closeout/validation-packet"
FROZEN = NATIVE / "current-native-whole-slide-install"
HOST_CACHE = NATIVE / "configure-root-02"
ROI = ROOT / "build/gui-aggregation/catalogue-closure/ome-roi"
WORK = ROI / "writer-02"
PROVIDER = "org.qupathxx.ome-roi-writer"
EXPECTED_DELTA = {
    "cmake/FormatPlugins.cmake", "cpp/annotation_export.cpp", "cpp/format_family_catalog.cpp",
    "cpp/format_import_main.cpp", "cpp/format_plugin_loader.cpp", "cpp/format_plugin_loader.hpp",
    "cpp/include/qupathxx/annotation_export.hpp", "cpp/include/qupathxx/annotation_writer_plugin.h",
    "cpp/include/qupathxx/format_plugins.hpp", "cpp/ngff_label_mask.cpp", "cpp/ome_zarr.cpp",
    "cpp/ome_zarr_internal.hpp", "cpp/ome_zarr_metadata.cpp", "cpp/tests/ngff_label_workflow_tests.cpp",
}
HOST_DLLS = {"geos.dll", "geos_c.dll", "libopenslide-1.dll"}
HOST_NOTICE_COMPONENTS = {
    "boost-math", "geos", "hdf5", "imagej-shape", "libtiff", "lodepng", "nlohmann-json",
    "opencv", "openslide-sdk", "qupathxx", "sqlite", "tiff-jpeg", "tiff-zlib", "tinyxml2",
}

class WriterPackage(NgffPackage):
    material_prefix = "ome-roi-writer"


def manifest_dict(body):
    return dict(line.rsplit("=", 1) for line in body.decode("utf8").splitlines())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()
    validation_path = WORK / "receipt.json"
    validation = load(validation_path)
    assert validation["passed"] and validation["cli_checks"] == 10 and validation["schema_validated_cli_outputs"] == 2
    cache = WORK / "build"
    writer = cache / "Release/qpx_ome_roi_writer.dll"
    writer_manifest = writer.with_name("ome-roi-writer-plugins.json")
    host = HOST_CACHE / "Release/qupathxx_format_import.exe"
    for item in (writer, writer_manifest, host, WORK / "probe.ome.xml", WORK / "cli-test-02.log"):
        assert file_sha(item) == validation["sha256"][item.name + "|" + item.parent.name]
    entry, = load(writer_manifest)["plugins"]
    assert entry == validation["provider"] and entry["provider_id"] == PROVIDER
    assert (entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        "annotation-write", 1, "1.0.0", "ome-2016-06-vector-roi-writer/1")
    assert entry["module"] == {"path": writer.name, "sha256": file_sha(writer)} and not entry["dependencies"]

    source_body = compiled_manifest(ROOT)
    source_sha = sha(source_body)
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert re.search(r'source_sha256\[\]="([a-f0-9]{64})"', build_header)[1] == source_sha
    assert "#define QPX_ENV_PYTHON 0" in build_header
    current = manifest_dict(source_body)
    previous = manifest_dict((FROZEN / "SOURCE-INPUTS.sha256").read_bytes())
    assert set(previous) <= set(current)
    delta = {name: digest for name, digest in current.items() if previous.get(name) != digest}
    assert set(delta) == EXPECTED_DELTA

    frozen = load(FROZEN / "windows-native-handoff/handoff.json")
    archives = {}
    for role in ("native", "source", "dependency_source"):
        row = frozen["archives"][role]
        path = FROZEN / "windows-native-handoff" / row["filename"]
        assert file_sha(path) == row["sha256"]
        archives[role] = {**row, "local_path": str(path)}
    with zipfile.ZipFile(archives["source"]["local_path"]) as original:
        assert all(sha(original.read(name)) == digest for name, digest in previous.items())

    known = inventory([INVENTORY])
    package = WriterPackage(load(INVENTORY), "Native OME ROI annotation writer and format CLI", "ome_roi_writer")
    native_members = next(iter(load(FROZEN / "windows-handoff-materials.json")["release_profiles"].values()))["stages"]["native"]
    runtime_parents = []
    with zipfile.ZipFile(archives["native"]["local_path"]) as original:
        for item in native_members:
            name = item["path"]
            role = Path(name).parts
            if name not in HOST_DLLS and not (role[0] == "licenses" and role[1] in HOST_NOTICE_COMPONENTS):
                continue
            data = original.read(name)
            ident = item["material_id"]
            assert sha(data) == known[ident]["sha256"]
            if name in HOST_DLLS:
                assert sha(data) == file_sha(host.with_name(name))
                name = "bin/" + name
            package._member(name, data, ident)
            runtime_parents.append(ident)

    sources, groups, _, command = msvc_inputs(ROOT, cache, {"qpx_ome_roi_writer", "qpx_ome_roi_writer_probe"}.__contains__)
    assert set(groups) == set(command) == {"qpx_ome_roi_writer", "qpx_ome_roi_writer_probe"}
    for name in ("plugins/ome_roi/writer/CMakeLists.txt", "plugins/format-common/write_manifest.cmake",
                 "plugins/ome_roi/reference-lock.json", "LICENSE"):
        sources[name] = file_sha(ROOT / name)
    source_ids = {name: package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())}
    delta_ids = [package.add("source/host-delta/" + name, checked(ROOT / name, digest), name)
                 for name, digest in sorted(delta.items())]
    manifest_id = package.add("source/HOST-SOURCE-INPUTS.sha256", source_body, "Exact native host source digest list")
    base_id = package.add("HOST-SOURCE-BASE.json", encoded(archives), "Pinned retained host and corresponding source archives",
                          kind="asset")
    writer_id = package.add("bin/" + writer.name, writer.read_bytes(), "Validated native OME ROI writer",
                            list(source_ids.values()), "derived_asset")
    host_id = package.add("bin/" + host.name, host.read_bytes(), "Validated native project export host",
                          [manifest_id, base_id, *delta_ids, *runtime_parents], "derived_asset")
    package.add("bin/" + writer_manifest.name, writer_manifest.read_bytes(), "Exact writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation_path.read_bytes(), "Existing writer and project checks",
                (writer_id, host_id), "asset")
    test_name = "tests/test_ome_roi_writer.py"
    package.add("source/" + test_name, (ROOT / test_name).read_bytes(), test_name)
    package.add("verification/probe.ome.xml", (WORK / "probe.ome.xml").read_bytes(), "Authored six-shape writer fixture",
                (source_ids["plugins/ome_roi/writer/probe.cpp"],), "asset")
    document = ROOT / "plugins/ome_roi/writer"
    package.add("README.md", (document / "package.md").read_bytes(), "Install and rebuild instructions", kind="asset")
    package.add("NOTICE.txt", (document / "NOTICE.txt").read_bytes(), "Actual component and corresponding-source terms", kind="notice")
    metadata = {"schema": "qpx.ome-roi-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_sha256": file_sha(host), "host_source_sha256": source_sha, "host_delta": delta,
                "writer_compiled_inputs": sources, "writer_targets": groups,
                "writer_compile_commands": {name: row["sha256"] for name, row in command.items()}}
    staged = package.finish(args.output, file_sha(writer), metadata, INVENTORY, args.write_inventory)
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
