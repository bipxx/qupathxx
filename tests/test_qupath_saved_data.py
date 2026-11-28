"""Direct native saved-data decoding against actual pinned QuPath output."""
import hashlib
import json
import os
from pathlib import Path
import shutil

import pytest
import qupathxx as q

ROOT=Path(__file__).resolve().parents[1]
FIXTURE=ROOT/'tests/fixtures/qupath-saved-data-0.7.0'
EXTENDED_FIXTURE = ROOT / 'tests/fixtures/qupath-extended-migration-0.7.0'
SERIES_SOURCE = ROOT / 'tests/fixtures/qupath-ome-tiff-series-0.7.0/scenes.ome.tif'
pytestmark=pytest.mark.skipif(not q.has_project or not q.has_interchange or not q.has_tiff,reason='project/interchange/TIFF')


def corpus(tmp_path,label):
    directory=tmp_path/'foreign';shutil.copytree(FIXTURE,directory)
    path=directory/'project/project.qpproj';data=json.loads(path.read_bytes())
    data['images']=[image for image in data['images'] if image['imageName']==label]
    assert len(data['images'])==1
    data['images'][0]['serverBuilder']['uri']=(directory/'source.ome.tif').as_uri()
    path.write_text(json.dumps(data,ensure_ascii=False),encoding='utf-8');return path


def test_actual_saved_data_fixture_identity():
    manifest=json.loads((FIXTURE/'manifest.json').read_bytes())
    for name,digest in manifest['files'].items():assert hashlib.sha256((FIXTURE/name).read_bytes()).hexdigest()==digest
    for name,digest in manifest['probes'].items():assert hashlib.sha256((ROOT/name).read_bytes()).hexdigest()==digest
    assert manifest['upstream']['revision']=='04ccfa4fb7d43e9b566393e08e83690b72248d44'


def test_direct_geometry_hierarchy_classes_ids_and_calibration_reopen(tmp_path):
    path=corpus(tmp_path,'geometry');preview=q.preview_qupath_project(str(path))
    assert preview.issues==[] and preview.images[0].objects==8
    reference=next(row for row in json.loads((FIXTURE/'reference.json').read_bytes()) if row['name']=='geometry')['objects']
    destination=tmp_path/'native.qpxproj';preview.import_new(str(destination))
    doc=q.Project.open(str(destination)).document(preview.images[0].native_id)
    assert (doc.pixel_width_um,doc.pixel_height_um)==(.25,.5)
    ids=dict(zip(preview.images[0].source_object_ids,preview.images[0].imported_object_ids,strict=True))
    assert set(ids)=={row['id'] for row in reference}
    kinds={'annotation':q.ObjectKind.ANNOTATION,'detection':q.ObjectKind.DETECTION,'cell':q.ObjectKind.CELL}
    for row in reference:
        obj=doc.annotation(ids[row['id']]);assert obj.name==row['name']
        assert obj.parent_id==(ids[row['parent']] if row['parent'] else 0)
        assert obj.kind==kinds[row['kind']]
        bounds=obj.geometry.bounds
        assert [bounds.x,bounds.y,bounds.width,bounds.height]==pytest.approx(row['bounds'])
        assert obj.geometry.area==pytest.approx(row['area'],rel=1e-12,abs=1e-10)
        assert obj.class_name==(row['classification'] or '')
        if row['nucleus_area'] is not None:assert obj.nucleus.area==pytest.approx(row['nucleus_area'],rel=1e-12)
    assert doc.object_class('Tumor').color==0xff2030


def test_saved_settings_and_inert_workflow_reopen(tmp_path):
    path=corpus(tmp_path,'losses');preview=q.preview_qupath_project(str(path))
    codes={issue.code for issue in preview.issues}
    assert not {'object_metadata_dropped','object_measurements_dropped','object_color_dropped','object_lock_dropped'} & codes
    assert 'workflow_dropped' not in codes
    assert 'classification_hierarchy_flattened' not in codes
    assert not {'image_settings_dropped','image_property_dropped'} & codes
    output=tmp_path/'loss.qpxproj'
    preview.import_new(str(output))
    doc=q.Project.open(str(output)).document(preview.images[0].native_id)
    properties=doc.image_data_properties.values
    assert properties['synthetic']=='value'
    assert {'kind':'script','name':'Synthetic history','parameters':None,
            'script':"println 'never execute during import'"} in properties['qpx.qupath.workflow-history/1']
    step=next(s for s in properties['qpx.qupath.workflow-history/1'] if s['name']=='Set image type')
    assert step['parameters']['Image type']=={'enum_class':'qupath.lib.images.ImageData$ImageType',
                                                'constant':'BRIGHTFIELD_H_E'}
    obj=doc.annotations[0]
    assert obj.locked and obj.color_rgb==0x123456
    assert obj.properties.metadata=={'note':'saved note'} and obj.properties.measurements=={'Synthetic':3.5}
    assert obj.name=='Lossy' and obj.class_name=='Tumor: Positive'
    assert doc.object_class('Tumor: Positive').parent=='Tumor'
    assert doc.object_class('Tumor').parent==''


def test_nondefault_saved_plane_is_explicitly_refused(tmp_path):
    path=corpus(tmp_path,'plane')
    with pytest.raises(ValueError,match='plane is unavailable'):q.preview_qupath_project(str(path))
    assert not list(tmp_path.glob('*.qpxproj'))


def test_direct_preview_rechecks_saved_data_and_absent_exchange(tmp_path):
    path=corpus(tmp_path,'geometry');preview=q.preview_qupath_project(str(path))
    (path.parent/'qupathxx-exchange').mkdir();(path.parent/'qupathxx-exchange/index.json').write_text('{}')
    with pytest.raises(RuntimeError,match='appeared'):preview.import_new(str(tmp_path/'changed.qpxproj'))
    assert not preview.consumed and not (tmp_path/'changed.qpxproj').exists()


def test_extended_saved_project_migration_and_reopen(tmp_path):
    manifest = EXTENDED_FIXTURE / 'project/project.qpproj'
    reference = json.loads((EXTENDED_FIXTURE / 'reference.json').read_bytes())
    preview = q.preview_qupath_project(
        str(manifest), source_overrides={'1': str(SERIES_SOURCE), '2': str(SERIES_SOURCE)}
    )
    assert preview.issues == []
    assert [image.source_id for image in preview.images] == ['1', '2']

    tree = {'alpha': 1.25, 'tags': ['core', 'edge']}
    properties = {
        'tree': tree,
        'sync_map': {'k': 'v'},
        'sync_list': ['x', 'y'],
        'sync_linked': ['p', 'q'],
        'qpx.qupath.workflow-history/1': [
            {'kind': 'saved_classifier', 'name': 'Run tumor classifier', 'classifier_path': 'classifiers/tumor.json'},
            {
                'kind': 'plugin',
                'name': 'Legacy plugin step',
                'plugin_class': 'qupath.lib.plugins.workflow.Workflow',
                'arguments': '{"threshold":0.5}',
                'script_before': "println 'before'",
                'script_after': "println 'after'",
            },
            {'kind': 'script', 'name': 'Sorted parameters', 'parameters': tree, 'script': "println 'inert'"},
        ],
    }
    destination = str(tmp_path / 'extended.qpxproj')
    imported = preview.import_new(destination)
    reopened = q.Project.open(destination)
    for project in (imported, reopened):
        for image, row in zip(preview.images, reference, strict=True):
            assert image.available and image.reader == 'tiff' and image.name == row['name']
            doc = project.document(image.native_id)
            assert doc.server.tiff_view.series == row['series']
            assert (doc.metadata.width, doc.metadata.height) == (row['width'], row['height'])
            assert [doc.pixel_width_um, doc.pixel_height_um] == row['pitch']
            request = q.RawRegionRequest()
            request.region = q.RegionRequest(0, 0, 0, row['width'], row['height'])
            raw = doc.server.read_raw(request)
            assert raw.sample_type == q.SampleType.UINT16 and raw.valid_numpy().all()
            assert hashlib.sha256(raw.numpy().astype('<u2', copy=False).tobytes()).hexdigest() == row['u16le_sha256']

            ids = dict(zip(image.source_object_ids, image.imported_object_ids, strict=True))
            assert doc.object_count == 2 and set(ids) == {obj['id'] for obj in row['objects']}
            objects = []
            for expected in row['objects']:
                obj = doc.annotation(ids[expected['id']])
                assert obj.name == expected['name'] and obj.geometry.area == expected['area']
                bounds = obj.geometry.bounds
                assert [bounds.x, bounds.y, bounds.width, bounds.height] == expected['bounds']
                objects.append(obj)
            first, second = objects
            assert first.kind == q.ObjectKind.ANNOTATION and first.parent_id == 0
            if row['entry'] == '1':
                assert first.geometry.kind == q.RoiKind.MULTIPOLYGON
                assert [len(part.holes) for part in first.geometry.polygon_parts] == [1, 0]
                assert first.properties.measurements == {'Area score': 12.5}
                assert second.kind == q.ObjectKind.ANNOTATION and second.parent_id == 0
                assert second.geometry.kind == q.RoiKind.POLYGON
                assert second.geometry.polygon_parts[0].holes == []
                assert doc.image_data_properties.values == properties
            else:
                assert first.geometry.kind == q.RoiKind.RECTANGLE
                assert second.kind == q.ObjectKind.DETECTION and second.parent_id == first.id
                assert second.geometry.kind == q.RoiKind.ELLIPSE
                assert second.properties.measurements == {'Float metric': 3.25}


def _preview_with_pixel_calibration(tmp_path, calibration):
    manifest = json.loads((EXTENDED_FIXTURE / 'project/project.qpproj').read_bytes())
    image = manifest['images'][0]
    builder = image['serverBuilder']['builder']['builder']['builder']
    image['serverBuilder'] = builder
    manifest['images'] = [image]
    builder['metadata']['pixelCalibration'] = calibration
    path = tmp_path / 'calibration.qpproj'
    path.write_text(json.dumps(manifest), encoding='utf-8')
    return q.preview_qupath_project(str(path), source_overrides={'1': str(SERIES_SOURCE)})


@pytest.mark.parametrize('unit, half_micrometer', [
    ('nm', 500), ('\u00b5m', 0.5), ('\u03bcm', 0.5), ('um', 0.5),
    ('mm', 0.0005), ('cm', 0.00005), ('m', 0.0000005),
])
def test_saved_project_si_calibration(tmp_path, unit, half_micrometer):
    preview = _preview_with_pixel_calibration(tmp_path, {
        'pixelWidth': {'unit': unit, 'value': half_micrometer},
        'pixelHeight': {'unit': unit, 'value': 2 * half_micrometer},
        'zSpacing': {'unit': unit, 'value': half_micrometer},
    })
    assert preview.issues == [] and preview.images[0].available
    output = str(tmp_path / 'calibrated.qpxproj')
    imported = preview.import_new(output)
    for project in (imported, q.Project.open(output)):
        doc = project.document(preview.images[0].native_id)
        assert (doc.pixel_width_um, doc.pixel_height_um, doc.z_spacing_um) == (0.5, 1.0, 0.5)


@pytest.mark.parametrize('unit', ['\u00b5m', 'mm'])
@pytest.mark.parametrize('width, height', [('NaN', None), (None, 'NaN')])
def test_saved_project_clears_xy_calibration(tmp_path, unit, width, height):
    preview = _preview_with_pixel_calibration(tmp_path, {
        'pixelWidth': {'unit': unit, 'value': width},
        'pixelHeight': {'unit': unit, 'value': height},
    })
    assert preview.issues == [] and preview.images[0].available
    output = str(tmp_path / 'uncalibrated.qpxproj')
    imported = preview.import_new(output)
    for project in (imported, q.Project.open(output)):
        doc = project.document(preview.images[0].native_id)
        assert (doc.metadata.pixel_width_um, doc.metadata.pixel_height_um) == (0.375, 0.625)
        assert (doc.pixel_width_um, doc.pixel_height_um) == (None, None)


@pytest.mark.parametrize('unit', ['\u00b5m', 'mm'])
def test_saved_project_refuses_non_numeric_xy_calibration(tmp_path, unit):
    with pytest.raises(ValueError, match='invalid exchange calibration'):
        _preview_with_pixel_calibration(tmp_path, {
            'pixelWidth': {'unit': unit, 'value': 'bad'},
            'pixelHeight': {'unit': unit, 'value': None},
        })


@pytest.mark.skipif(not q.has_gui or os.environ.get('QUPATHXX_TEST_GUI')!='1',reason='opt-in saved-data desktop')
def test_direct_saved_data_desktop_import(tmp_path):
    from test_gui_replay import event
    path=corpus(tmp_path,'geometry');project=q.Project();project.add_document(q.Document(q.Image.demo()),'Original')
    options=q.GuiOptions();options.project_open_path=str(path);options.settle_tiles=True
    options.inputs=[event(5,q.GuiInputKind.OPEN_PROJECT_KEY),event(60,q.GuiInputKind.OPEN_PROJECT_KEY),event(80,q.GuiInputKind.LEFT_DOWN,q.GuiInputTarget.DISCARD_RECOVERY_REPLACEMENT,q.GuiInputWait.TARGET_READY),event(81,q.GuiInputKind.LEFT_UP,q.GuiInputTarget.DISCARD_RECOVERY_REPLACEMENT)]
    report=q.show(project,frame_limit=120,capture_path=str(tmp_path/'direct-import.ppm'),options=options)
    assert report.replay_complete and report.project_replacements==1 and len(project.images)==1
    assert project.document(project.images[0].id).object_count==8
    restored=q.Project.open(str(path.with_suffix('.qpxproj')))
    assert restored.document(restored.images[0].id).object_count==8
