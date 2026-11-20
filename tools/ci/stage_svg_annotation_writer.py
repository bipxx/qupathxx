# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the exact qualified SVG annotation writer and Windows format CLI."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from native_build_inputs import msvc_inputs
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha
from stage_ome_roi_writer import HOST_CACHE, HOST_DLLS, INVENTORY, manifest_dict


PACKET = ROOT / "build/gui-aggregation/catalogue-closure/svg-writer"
PARENT = PACKET.parent / "ome-tiff-writer/handoff"
BASE_ARCHIVE = "b0ac73e7fb7ec770cb36be6c534ba76aff0c74d50881bac818c61b792d852b63"
EXPECTED_SOURCE = "f8e9e232daac47d875584c065acbd19fb25963025eaa3679f3c4712253172bbd"
PRODUCTS = {
    "qupathxx_format_import.exe": ("cli_sha256", "0aca47e7ee6d55b14a4f717f6bcb0eb61e8c4a5c8f7b733397ffb39e29eb8625"),
}
EXPECTED_WRITER = "4c6a7cf977de3a8099e40875b790dbc2f69935c7dbf5f898bd60adecfa12ff5e"
TARGET = "qpx_svg_annotation_writer"
PROVIDER = "org.qupathxx.svg-annotation-writer"
SOURCE_MANIFEST = "source/HOST-SOURCE-INPUTS.sha256"
SOURCE_BASE = "HOST-SOURCE-BASE.json"
DELTA_PREFIX = "source/host-delta/"
WRITER_DIR = "plugins/svg_annotations/writer/"


class WriterPackage(NgffPackage):
    material_prefix = "svg-annotation-writer"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = PACKET / "check-04.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 15
    assert result["module_sha256"] == EXPECTED_WRITER
    host_bin = HOST_CACHE / "Release"
    for key, expected in PRODUCTS.values():
        assert result[key] == expected

    cache = PACKET / "cache"
    writer = cache / "Release" / (TARGET + ".dll")
    manifest = writer.with_name("svg-annotation-writer-plugins.json")
    entry, = load(manifest)["plugins"]
    assert (entry["provider_id"], entry["domain"], entry["abi"], entry["version"], entry["contract"]) == (
        PROVIDER, "annotation-write", 2, "1.0.0", "svg-pixel-overlay-writer/1")
    assert entry["module"] == {"path": writer.name, "sha256": EXPECTED_WRITER} and not entry["dependencies"]

    old = PARENT / "package"
    prior = load(PARENT / "package-admission.json")
    original_zip = PARENT / "qupathxx-ome-tiff-writer-1.0.0-windows-x64.zip"
    assert file_sha(original_zip) == BASE_ARCHIVE and prior["admission_exit"] == 0
    prior_ids = {name: row["material_id"] for name, row in prior["members"].items()}
    assert check_archive(original_zip, inventory([INVENTORY]), expected=prior_ids) == prior["files"]
    previous = manifest_dict(checked(old / SOURCE_MANIFEST, prior["host_source_sha256"]))
    raw_manifest = compiled_manifest(ROOT)
    current = manifest_dict(raw_manifest)
    build_header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert sha(raw_manifest) == EXPECTED_SOURCE and previous.keys() <= current.keys()
    assert EXPECTED_SOURCE in build_header and "#define QPX_ENV_PYTHON 0" in build_header
    changed = {name: digest for name, digest in current.items() if previous.get(name) != digest}
    delta = {**prior["host_delta"], **changed}

    package = WriterPackage(load(INVENTORY), "Native SVG annotation writer and matching Windows format CLI", "svg_annotation_writer")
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

    sources, groups, _, commands = msvc_inputs(ROOT, cache, {TARGET}.__contains__)
    assert set(groups) == set(commands) == {TARGET} and all(not path.startswith("build/") for path in sources)
    for name in ("LICENSE", WRITER_DIR + "CMakeLists.txt", "plugins/format-common/write_manifest.cmake",
                 "tools/ci/check_svg_annotation_writer.py"):
        sources[name] = file_sha(ROOT / name)
    source_ids = [package.add("source/writer/" + name, checked(ROOT / name, digest), name)
                  for name, digest in sorted(sources.items())]
    writer_id = package.add("bin/" + writer.name, checked(writer, EXPECTED_WRITER), "Qualified SVG annotation writer",
                            source_ids, "derived_asset")
    host_materials = [package.add("bin/" + name, checked(host_bin / name, expected), name, host_ids, "derived_asset")
                      for name, (_, expected) in PRODUCTS.items()]
    package.add("bin/" + manifest.name, manifest.read_bytes(), "Digest-bound writer manifest", (writer_id,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Exact SVG overlay verification receipt",
                (writer_id, *host_materials), "asset")
    package.add("README.md", (ROOT / WRITER_DIR / "README.md").read_bytes(),
                "Install and offline build instructions", kind="asset")
    metadata = {"schema": "qpx.svg-annotation-writer-delivery/1", "providers": {PROVIDER: entry},
                "host_products": {name: digest for name, (_, digest) in PRODUCTS.items()},
                "host_source_sha256": EXPECTED_SOURCE, "host_delta": delta, "retained_handoff_sha256": BASE_ARCHIVE,
                "writer_inputs": sources, "writer_compile_command_sha256": commands[TARGET]["sha256"]}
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
