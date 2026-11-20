# SPDX-License-Identifier: AGPL-3.0-only
"""Stage the verified native H5AD replay host with the retained H5AD writer."""

import argparse
import json
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

from check_material_staging import check_archive, inventory
from stage_native_release import compiled_manifest
from stage_ngff_labels import NgffPackage, ROOT, checked, encoded, file_sha, load, sha
from stage_ome_roi_writer import HOST_CACHE, HOST_DLLS, INVENTORY, manifest_dict


BASE = ROOT / "build/gui-aggregation/catalogue-closure"
PARENT = BASE / "h5ad-writer/handoff-final"
WORK = BASE / "h5ad-feature-replay"
HOST = "qupathxx_format_import.exe"
HOST_SHA = "c34f53c4b8ba9789f19ccafde359250df1cceb76e2d5eef7fc6c738554505a87"
SOURCE_SHA = "3d389929615648b1269d61beb8d627419611fe357f744a6520d24368f57a49ba"
SOURCE_MANIFEST = "source/HOST-SOURCE-INPUTS.sha256"
DELTA = "source/host-delta/"


class ReplayPackage(NgffPackage):
    material_prefix = "h5ad-frame-replay"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--write-inventory", action="store_true")
    args = parser.parse_args()
    assert not args.output.exists() and not args.zip.exists()

    validation = WORK / "check-01.json"
    result = load(validation)
    assert result["passed"] and len(result["checks"]) == 16 and result["cli_sha256"] == HOST_SHA
    admission = load(PARENT / "package-admission.json")
    archive = PARENT / "qupathxx-h5ad-writer-1.0.0-windows-x64.zip"
    assert file_sha(archive) == "6e7dbcd8e9058ce34248e94516253d54cd202d574a57bb9a236558cc9252f297"
    assert admission["admission_exit"] == 0
    expected = {name: entry["material_id"] for name, entry in admission["members"].items()}
    assert check_archive(archive, inventory([INVENTORY]), expected=expected) == admission["files"]

    original = PARENT / "package"
    manifest = compiled_manifest(ROOT)
    old = manifest_dict(checked(original / SOURCE_MANIFEST, admission["host_source_sha256"]))
    current = manifest_dict(manifest)
    header = (HOST_CACHE / "generated/build_manifest.hpp").read_text(encoding="utf8")
    assert old.keys() <= current.keys() and sha(manifest) == SOURCE_SHA and SOURCE_SHA in header
    assert "#define QPX_ENV_PYTHON 0" in header
    changed = {name: digest for name, digest in current.items() if old.get(name) != digest}

    package = ReplayPackage(load(INVENTORY), "Native saved-frame H5AD replay and retained writer", "h5ad_frame_replay")
    host_ids = []
    runtime = HOST_CACHE / "Release"
    dlls = {"bin/" + name for name in HOST_DLLS}
    skipped = {"bin/" + HOST, SOURCE_MANIFEST, "README.md", "verification/results.json", "SOURCE.json", "PACKAGE.json"}
    for name in admission["members"]:
        if name in skipped or (name.startswith(DELTA) and name[len(DELTA):] in changed):
            continue
        if name in dlls:
            assert file_sha(runtime / Path(name).name) == admission["members"][name]["sha256"]
        package.borrow(name, original, admission)
        if name in dlls or name == "HOST-SOURCE-BASE.json" or name.startswith(("licenses/", DELTA)):
            host_ids.append(package.members[name])
    for name, digest in sorted(changed.items()):
        host_ids.append(package.add(DELTA + name, checked(ROOT / name, digest), name))
    host_ids.append(package.add(SOURCE_MANIFEST, manifest, "Exact native replay host inputs"))
    executable = package.add("bin/" + HOST, checked(runtime / HOST, HOST_SHA), HOST, host_ids, "derived_asset")
    writer = package.members["bin/qpx_h5ad_writer.dll"]
    package.add("verification/results.json", validation.read_bytes(), "Exact H5AD round-trip receipt",
                (executable, writer), "asset")
    checker = "tools/ci/check_project_h5ad_replay.py"
    package.add("source/" + checker, (ROOT / checker).read_bytes(), checker)
    package.add("README.md", (ROOT / "plugins/h5ad_writer/README.md").read_bytes(), "Native H5AD usage", kind="asset")
    metadata = {"schema": "qpx.h5ad-frame-replay/1", "providers": admission["providers"], "host_sha256": HOST_SHA,
                "host_source_sha256": SOURCE_SHA, "host_delta": {**admission["host_delta"], **changed}}
    staged = package.finish(args.output, HOST_SHA, metadata, INVENTORY, args.write_inventory)
    with ZipFile(args.zip, "x", compression=ZIP_DEFLATED, compresslevel=6) as output:
        for name in sorted(package.members):
            output.write(args.output / name, name)
    count = check_archive(args.zip, inventory([INVENTORY]), expected=package.members)
    assert count == staged["files"]
    receipt = {"archive": args.zip.name, "sha256": file_sha(args.zip), "members": count}
    args.zip.with_suffix(".admission.json").write_bytes(encoded(receipt))
    print(json.dumps(receipt))


if __name__ == "__main__":
    main()
