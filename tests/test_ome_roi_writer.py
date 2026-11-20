"""Opt-in tests for the native saved-project OME ROI writer."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree

import pytest


PROVIDER = "org.qupathxx.ome-roi-writer"
OME = "{http://www.openmicroscopy.org/Schemas/OME/2016-06}"


def run(*args):
    return subprocess.run(list(map(str, args)), capture_output=True, encoding="utf-8", timeout=45)


def succeeded(result):
    assert result.returncode == 0, result.stderr
    return json.loads(result.stdout)


@pytest.fixture(scope="module")
def setup(tmp_path_factory):
    values = [os.environ.get(k) for k in ("QUPATHXX_TEST_FORMAT_IMPORT", "QUPATHXX_TEST_OME_ROI_WRITER_MANIFEST",
                                          "QUPATHXX_TEST_OME_ROI_IMPORT_MANIFEST", "QUPATHXX_TEST_OME_ROI_BASE_PROJECT",
                                          "QUPATHXX_TEST_OME_ROI_WRITER_FIXTURE")]
    if not all(values):
        pytest.skip("The native writer and importer plus their saved reference project are required")
    cli, writer, reader, base, fixture = map(Path, values)
    command = (cli, "--format-plugins", writer, "--format-plugins", reader)
    project = tmp_path_factory.mktemp("ome-roi-writer") / "source.qpx"
    receipt = succeeded(run(*command, "annotations-import", "org.qupathxx.ome-roi", base, 1, fixture, project))
    assert len(receipt["objects"]) == 6
    return command, writer, base, project


def test_writer_is_an_export_provider(setup):
    command, _, _, _ = setup
    catalog = succeeded(run(*command, "--formats"))
    writers = {row["provider_id"]: row for row in catalog["annotations"]}
    assert writers[PROVIDER]["export_file"] and not writers[PROVIDER]["import_file"]
    assert writers["org.qupathxx.ome-roi"]["import_file"] and not writers["org.qupathxx.ome-roi"]["export_file"]


def test_writer_selected_vector_roundtrip(setup, tmp_path):
    command, _, base, project = setup
    sha = hashlib.sha256(project.read_bytes()).hexdigest()
    output, replay, geojson = (tmp_path / name for name in ("export.ome.xml", "replayed.qpx", "replayed.geojson"))
    result = succeeded(run(*command, "annotations-export", PROVIDER, project, 1, output,
                           "--object", 4, "--object", 1, "--allow-losses"))
    assert result["objects"] == 2 and result["bytes"] == output.stat().st_size
    assert len(result["writer_sha256"]) == 64
    assert [(issue["code"], issue["count"]) for issue in result["issues"]] == [("object_facts_omitted", 2)]
    emitted = ElementTree.parse(output).getroot()
    assert [element.attrib["ID"] for element in emitted] == ["ROI:4", "ROI:1"]
    assert emitted[0].find(f"{OME}Union/{OME}Ellipse").attrib == {
        "ID": "Shape:4", "TheZ": "0", "TheT": "0", "X": "5", "Y": "5", "RadiusX": "2", "RadiusY": "1",
    }
    point = emitted[1].find(f"{OME}Union/{OME}Point")
    assert point.attrib == {"ID": "Shape:1", "TheC": "0", "TheZ": "0", "TheT": "0", "Locked": "true",
                            "StrokeColor": "-15693569", "X": "1.0000000000000002", "Y": "2.25"}
    assert emitted[1].attrib["Name"] == 'Cell & "control" <μ>'

    imported = succeeded(run(*command, "annotations-import", "org.qupathxx.ome-roi", base, 1, output, replay))
    assert [obj["source_id"] for obj in imported["objects"]] == ["Shape:4", "Shape:1"]
    succeeded(run(*command, "geojson-export", replay, 1, geojson, "--allow-losses"))
    ellipse, point = json.loads(geojson.read_bytes())["features"]
    assert ellipse["geometry"]["qupathxx"] == {"kind": "ellipse", "bounds": [3, 4, 4, 2]}
    assert point["geometry"]["coordinates"] == [1.0000000000000002, 2.25]
    assert point["properties"]["isLocked"] and point["properties"]["color"] == [255, 16, 136]
    assert hashlib.sha256(project.read_bytes()).hexdigest() == sha


def test_writer_preserves_lossless_selection_and_refuses_holes(setup, tmp_path):
    command, _, base, _ = setup
    source, project, output = (tmp_path / name for name in ("objects.geojson", "native.qpx", "selected.ome.xml"))
    source.write_text(json.dumps({"type": "FeatureCollection", "features": [
        {"type": "Feature", "geometry": {"type": "Point", "coordinates": [1, 2]},
         "properties": {"name": "Plain point"}},
        {"type": "Feature", "geometry": {"type": "Polygon", "coordinates": [
            [[1, 1], [8, 1], [8, 8], [1, 8], [1, 1]],
            [[2, 2], [2, 3], [3, 3], [3, 2], [2, 2]]]}, "properties": {"name": "With hole"}},
    ]}), encoding="utf-8")
    imported = succeeded(run(*command, "geojson-import", base, 1, source, project, "--assume-pixels"))
    point, polygon = [entry["object_id"] for entry in imported["objects"]]
    report = succeeded(run(*command, "annotations-export", PROVIDER, project, 1, output, "--object", point))
    assert report["objects"] == 1 and report["issues"] == []
    refused = tmp_path / "hole.ome.xml"
    result = run(*command, "annotations-export", PROVIDER, project, 1, refused, "--object", polygon, "--allow-losses")
    assert result.returncode == 2 and "without holes" in result.stderr
    assert not refused.exists() and not list(tmp_path.glob("*.qpx-tmp-*"))


@pytest.mark.parametrize("mode,reported", [
    ("loss", "object_facts_omitted"),
    ("duplicate", "Duplicate annotation writer object ID"),
    ("missing", "object does not exist"),
    ("existing", "nothing was replaced"),
    ("protected", "output must not replace its input"),
    ("wrong-provider", "Annotation writer is unavailable"),
])
def test_writer_refuses_before_publication(setup, tmp_path, mode, reported):
    command, _, _, project = setup
    output = tmp_path / "refused.ome.xml"
    options = ["--allow-losses"]
    provider = PROVIDER
    if mode == "loss":
        options.clear()
    elif mode == "duplicate":
        options += ["--object", 1, "--object", 1]
    elif mode == "missing":
        options += ["--object", 42]
    elif mode == "existing":
        output.write_bytes(b"preserve existing bytes")
    elif mode == "protected":
        output = project
    else:
        provider = "org.qupathxx.ome-roi"
    before = output.read_bytes() if output.exists() else None
    result = run(*command, "annotations-export", provider, project, 1, output, *options)
    assert result.returncode == 2 and reported.lower() in result.stderr.lower(), result.stderr
    assert (output.read_bytes() if output.exists() else None) == before
    assert not list(tmp_path.glob("*.qpx-tmp-*"))


def test_writer_rejects_unadmitted_binary(setup, tmp_path):
    command, writer, _, project = setup
    manifest = json.loads(writer.read_bytes())
    module = manifest["plugins"][0]["module"]
    (tmp_path / module["path"]).write_bytes((writer.parent / module["path"]).read_bytes())
    module["sha256"] = "0" * 64
    wrong = tmp_path / "wrong.json"
    wrong.write_text(json.dumps(manifest), encoding="utf-8")
    output = tmp_path / "refused.ome.xml"
    result = run(command[0], "--format-plugins", wrong, "annotations-export", PROVIDER, project, 1,
                 output, "--allow-losses")
    assert result.returncode == 2 and "Annotation writer is unavailable" in result.stderr
    assert not output.exists()
