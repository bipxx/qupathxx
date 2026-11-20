# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the validated NGFF crop archive reader and matching Windows host."""

import argparse
import json
from pathlib import Path
import zipfile

from check_material_staging import check_archive, inventory
from stage_ngff05 import ImagePackage, PACKET, INVENTORY, borrow_as, module_source_inputs
from stage_ngff_labels import ROOT, checked, encoded, file_sha, load
from stage_ome_tiff_writer import DELTA_PREFIX, EXPECTED_SOURCE, HOST_DLLS, PRODUCTS, SOURCE_BASE, SOURCE_MANIFEST


WORK = PACKET.parent / "ngff05-zip"
READER_BASE = PACKET / "chunk-keys/package-v118"
HOST_BASE = PACKET.parent / "ome-zarr-writer/handoff"
PROVIDER = "org.qupathxx.ngff05-zip"
TARGET = "qpx_ngff05_zip_plugin"
MODULE = TARGET + ".dll"
MANIFEST = "ngff05-zip-reader-plugins.json"
MODULE_SHA = "ae705934a20086f422a31d8e459c5ad6c466733f1756e8bcb3b15379f265373c"
READER_ZIP_SHA = "3b782989ea8b2b64c85cfa9416b390f2757a1ada29364f0fdefacc5d28b2831e"
HOST_ZIP_SHA = "241a517e2dfdf6ddad0960be4b49552512574dbb76573bc063acd4ae572c6c08"


class Package(ImagePackage):
    material_prefix = "ngff05-zip"


def verified_archive(path, digest, receipt):
    assert file_sha(path) == digest and receipt["admission_exit"] == 0
    members = {name: record["material_id"] for name, record in receipt["members"].items()}
    assert check_archive(path, inventory([INVENTORY]), expected=members) == receipt["files"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = WORK / "default-producer-check-01.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 32 and result["module_sha256"] == MODULE_SHA
    host_products = {name: digest for name, (_, digest) in PRODUCTS.items()}
    assert all(result[key] == digest for key, digest in PRODUCTS.values())
    host = load(HOST_BASE / "package-admission.json")
    image = load(READER_BASE.with_name(READER_BASE.name + "-admission.json"))
    assert host["host_products"] == host_products and host["host_source_sha256"] == EXPECTED_SOURCE
    verified_archive(HOST_BASE / "qupathxx-ome-zarr-writer-1.0.0-windows-x64.zip", HOST_ZIP_SHA, host)
    verified_archive(READER_BASE.parent / "qupathxx-ngff05-1.18.0-windows-x64.zip", READER_ZIP_SHA, image)
    availability_name = "FROZEN-SOURCE-AVAILABILITY.json"
    availability = load(READER_BASE / availability_name)
    for record in (availability["core"], availability["first_party_source"]):
        assert file_sha(Path(record["path"])) == record["sha256"]
    for record in availability["upstream_sources"]:
        assert file_sha(Path(record["local_path"])) == record["sha256"]

    package = Package(load(INVENTORY), "NGFF crop archive reader and native Windows CLIs", "ngff05_zip_reader")
    host_names = {SOURCE_BASE, SOURCE_MANIFEST, *(f"bin/{name}" for name in (*PRODUCTS, *HOST_DLLS))}
    for name in host["members"]:
        if name in host_names or name.startswith(("licenses/", DELTA_PREFIX)):
            package.borrow(name, HOST_BASE / "package", host)
    assert file_sha(READER_BASE / "bin/libopenslide-1.dll") == package.identities["bin/libopenslide-1.dll"]["sha256"]
    package.borrow(availability_name, READER_BASE, image)
    for name in image["members"]:
        if name.startswith("licenses/"):
            borrow_as(package, READER_BASE, image, name, "licenses/reader/" + name.removeprefix("licenses/"))

    cache = WORK / "cache"
    parents, build = module_source_inputs(package, cache, TARGET, READER_BASE, image, availability, "source/reader/")
    checker = "tools/ci/check_ngff05_zip.py"
    package.add("source/reader/" + checker, (ROOT / checker).read_bytes(), checker)
    runtime = cache / "Release"
    manifest = load(runtime / MANIFEST)
    entry, = manifest["plugins"]
    assert (entry["provider_id"], entry["contract"], entry["version"]) == (PROVIDER, "ngff05-zarr3-zip-crop/3", "1.2.0")
    assert entry["capabilities"] == {"display_rgba": True, "raw_samples": True}
    assert entry["module"] == {"path": MODULE, "sha256": MODULE_SHA}
    assert entry["dependencies"] == [{"path": "libopenslide-1.dll",
                                      "sha256": package.identities["bin/libopenslide-1.dll"]["sha256"]}]
    module = package.add("bin/" + MODULE, checked(runtime / MODULE, MODULE_SHA), "Qualified NGFF archive reader",
                          [*parents, package.members[availability_name], package.members["bin/libopenslide-1.dll"]],
                          "derived_asset")
    package.add("bin/" + MANIFEST, (runtime / MANIFEST).read_bytes(), "Digest-bound reader manifest", (module,), "asset")
    package.add("verification/results.json", validation.read_bytes(), "Crop archive native readback receipt",
                (module, *(package.members["bin/" + name] for name in PRODUCTS)), "asset")
    package.add("README.md", (ROOT / "plugins/ngff05/ZIP.md").read_bytes(), "Install and offline rebuild guide", kind="asset")
    metadata = {"schema": "qpx.ngff05-zip-reader-delivery/1", "providers": {PROVIDER: entry},
                "host_products": host_products, "host_source_sha256": EXPECTED_SOURCE, "host_delta": host["host_delta"],
                "retained_host_sha256": HOST_ZIP_SHA, "retained_reader_sha256": READER_ZIP_SHA, "reader_build": build}
    staged = package.finish(args.output, MODULE_SHA, metadata, INVENTORY, args.write_inventory)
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
