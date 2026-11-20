# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the verified NGFF 0.5 screening-field module and rebuild kit."""
import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from stage_ngff05 import INVENTORY, PACKET, ImagePackage, module_source_inputs
from stage_ngff_labels import ROOT, checked, encoded, file_sha, load, sha


TARGET = "qpx_ngff05_hcs_plugin"
PROVIDER = "org.qupathxx.ngff05-hcs"
HOST_ARCHIVE = (ROOT / "build/native-format-closeout/validation-packet/current-native-whole-slide-install"
                / "windows-native-handoff/qupathxx-windows-x64-native-l01.zip")
HOST_ARCHIVE_SHA256 = "3ca53449cd81ecca0c3b154f2ffabef9dcdd03a265f44bcd4dbd52d7b0cfeebb"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()
    cache = PACKET / "plate-cache"
    runtime = cache / "Release"
    validation_path = PACKET / "plate-receipt.json"
    validation = load(validation_path)
    assert validation["passed"] and validation["checks"] == 14
    assert (validation["provider"], validation["version"], validation["contract"]) == (
        PROVIDER, "1.0.0", "ngff05-zarr3-hcs-field/1")
    module = TARGET + ".dll"
    manifest = "ngff05-hcs-reader-plugins.json"
    host_files = ("qupathxx_region.exe", "qupathxx_format_import.exe", "libopenslide-1.dll", "geos.dll", "geos_c.dll")
    for name in (module, manifest, *host_files[:3]):
        assert file_sha(runtime / name) == validation["runtime_sha256"][name]
    assert file_sha(HOST_ARCHIVE) == HOST_ARCHIVE_SHA256
    with zipfile.ZipFile(HOST_ARCHIVE) as host:
        host_digests = {name: sha(host.read(name)) for name in host_files}
    assert all(file_sha(runtime / name) == digest for name, digest in host_digests.items())
    entry, = load(runtime / manifest)["plugins"]
    assert (entry["provider_id"], entry["version"], entry["contract"]) == (
        validation["provider"], validation["version"], validation["contract"])
    digest = validation["runtime_sha256"][module]
    assert entry["module"] == {"path": module, "sha256": digest}
    assert entry["dependencies"] == [{"path": "libopenslide-1.dll", "sha256": host_digests["libopenslide-1.dll"]}]

    image = PACKET / "chunk-keys/package-v118"
    approved = load(image.with_name(image.name + "-admission.json"))
    assert approved["admission_exit"] == 0
    availability = load(image / "FROZEN-SOURCE-AVAILABILITY.json")
    for row in (availability["core"], availability["first_party_source"]):
        assert file_sha(Path(row["path"])) == row["sha256"]
    for row in availability["upstream_sources"]:
        assert file_sha(Path(row["local_path"])) == row["sha256"]
    package = ImagePackage(load(INVENTORY), "NGFF 0.5 screening-field plugin for Windows x64", "ngff05_hcs_plugin")
    for name in approved["members"]:
        if name.startswith(("licenses/", "source/frozen-sdk-interface/")) or name in (
            "bin/libopenslide-1.dll", "FROZEN-SOURCE-AVAILABILITY.json",
            "source/plugins/blosc-bytes/THIRD_PARTY_NOTICES.txt",
        ):
            package.borrow(name, image, approved)
    assert package.identities["bin/libopenslide-1.dll"]["sha256"] == host_digests["libopenslide-1.dll"]
    parents, compilation = module_source_inputs(package, cache, TARGET, image, approved, availability, "source/")
    parents.extend(package.members[name] for name in ("FROZEN-SOURCE-AVAILABILITY.json", "bin/libopenslide-1.dll"))
    module_id = package.add("bin/" + module, checked(runtime / module, digest),
                            "Validated optional screening-field module", parents, "derived_asset")
    package.add("bin/" + manifest, (runtime / manifest).read_bytes(), "Exact provider manifest", (module_id,), "asset")

    test = "tests/test_ngff05_hcs.py"
    generator = "tools/ci/make_ngff05_plate_fixture.py"
    test_id = package.add("source/" + test, checked(ROOT / test, validation["test_sha256"]), test)
    generator_id = package.add("source/" + generator, (ROOT / generator).read_bytes(), generator)
    producer = PACKET / "plate-producer-01/producer.json"
    producer_id = package.add("verification/producer.json", checked(producer, validation["producer_sha256"]),
                              "Synthetic producer receipt", (generator_id,), "asset")
    assert file_sha(PACKET / "plate-replay-01.log") == validation["log_sha256"]
    package.add("verification/results.json", validation_path.read_bytes(), "Exact screening-field validation",
                (test_id, module_id, producer_id), "asset")
    package.add("README.md", (ROOT / "plugins/ngff05/hcs-package.md").read_bytes(),
                "Use and rebuild the screening provider", kind="asset")
    package.add("NOTICE.txt", (image / "NOTICE.txt").read_bytes(),
                "Component notices for the unchanged SDK and codec profile", kind="notice")
    metadata = {"schema": "qpx.ngff05-hcs-delivery/1", "providers": {PROVIDER: entry},
                "compiled": compilation, "validation_sha256": file_sha(validation_path),
                "host": {"archive": HOST_ARCHIVE.name, "sha256": HOST_ARCHIVE_SHA256, "members": host_digests}}
    result = package.finish(args.output, digest, metadata, INVENTORY, args.write_inventory)
    with zipfile.ZipFile(args.zip, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for name in sorted(package.members):
            archive.write(args.output / name, name)
    count = check_archive(args.zip, inventory([INVENTORY]), expected=package.members)
    assert count == result["files"]
    receipt = {"archive": args.zip.name, "sha256": file_sha(args.zip), "members": count}
    args.zip.with_suffix(".admission.json").write_bytes(encoded(receipt))
    print(json.dumps(receipt))


if __name__ == "__main__":
    main()
