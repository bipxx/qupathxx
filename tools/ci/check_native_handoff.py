"""Validate frozen native app/SDK installation without building the engine.

Development release check. Scientific interpretation/replay/export remains in
the installed C++ example, CLI and application. Removal is a separate checked
PowerShell step; this script never removes a directory or touches an old install.
"""
import argparse
import ast
import csv
import gzip
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shutil
import subprocess
import stat
import struct
import zipfile
import zlib
import check_material_staging as admission


SUPPLEMENTAL = {
    'envi': 'envi-reader',
    'dicom': 'qupathxx-dicom-wsi',
    'ome_roi': 'ome-roi',
}
DICOM_BIN = 'openslide-sdk/bin/'
DICOM_MODULE = 'qpx_dicom_wsi_plugin.dll'
DICOM_MANIFEST = 'dicom-wsi-reader-plugins.json'
OPENSLIDE_DLL = 'libopenslide-1.dll'
ENVI_MANIFEST = 'reader-plugins.json'
OME_ROI_MANIFEST = 'format-plugins.json'
OME_ROI_MODULE = 'qpx_ome_roi_plugin.dll'
RAW_SAMPLES = (1, 257, 4096, 65535)


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream,'sha256').hexdigest()


def files(root):
    return {p.relative_to(root).as_posix():sha(p) for p in sorted(root.rglob('*')) if p.is_file()}


def legacy_bundle(source):
    handoff=json.loads((source/'source-handoff.json').read_text(encoding='utf8'))
    frozen=source/'release-final/source'
    manifest=frozen/'tests/fixtures/manifest.json'
    if sha(manifest)!=handoff['canonical_inventory']['sha256']:
        raise ValueError('Frozen membership inventory changed')
    profile=json.loads(manifest.read_text(encoding='utf8'))['release_profiles']['windows-native']
    entries=admission.inventory([manifest,frozen/'assets/fonts/font-source.json',
        source/'release-final/generated-materials.json',source/'dependency-sources-final/generated-materials.json'])
    source_id=handoff['native_source_sha256']
    if profile['compiled_source_sha256']!=source_id:raise ValueError('Native source ID differs')
    archives={name:source/'release-final'/info['archive'] for name,info in handoff['archives'].items()}
    for name,path in archives.items():
        info=handoff['archives'][name]
        if sha(path)!=info['sha256'] or path.stat().st_size!=info['bytes']:
            raise ValueError('Frozen archive changed: '+name)
        admission.check_archive(path,entries)
    dependency=source/'dependency-sources-final'/handoff['dependency_companion']['archive']
    if sha(dependency)!=handoff['dependency_companion']['sha256']:
        raise ValueError('Dependency source companion changed')
    admission.check_archive(dependency,entries)
    return source_id, archives, profile['stages'], entries, set()


def check_archive(bundle, role):
    names = set()
    for member in bundle.infolist():
        raw = member.orig_filename
        logical = PurePosixPath(raw)
        kind = (member.external_attr >> 16) & 0o170000
        if (not logical.parts or logical.is_absolute() or raw != logical.as_posix()
                or any(c in '\\:<>"|?*' or ord(c) < 32 for c in raw) or '..' in logical.parts
                or any(p.casefold() in admission.RESTRICTED_PARTS for p in logical.parts)
                or any(p.rstrip(' .') != p or Path(p).is_reserved() for p in logical.parts)
                or raw.casefold() in names or member.is_dir() or kind not in (0, stat.S_IFREG)
                or member.flag_bits & 1):
            raise ValueError('Unsafe handoff archive member: ' + raw)
        if role == 'optional_providers' and not raw.startswith('providers/'):
            raise ValueError('Provider archive member outside providers directory')
        names.add(raw.casefold())
    return len(names)


def pinned_archive(source, role, name, record):
    path = source/name
    if not path.is_file() or path.stat().st_size != record['bytes'] or sha(path) != record['sha256']:
        raise ValueError('Handoff archive missing or differs from the pinned receipt: ' + role)
    return path


def published_bundle(source, expected_digest):
    # Pin the independently reviewed handoff receipt, then every archive it names.
    receipt = (source/'handoff.json').read_bytes()
    if hashlib.sha256(receipt).hexdigest() != expected_digest:
        raise ValueError('Handoff receipt differs from the pinned SHA-256')
    handoff = json.loads(receipt)
    source_id = handoff['source_sha256']
    records = handoff['archives']
    if (handoff['schema'] != 'qpx.windows-native-local-handoff/1' or handoff['state'] != 'verified_local'
            or handoff['python_runtime'] is not False or not re.fullmatch(r'[0-9a-f]{64}', source_id)
            or set(records) != {'native','sdk','source','dependency_source','optional_providers'}):
        raise ValueError('Unsupported Windows native handoff receipt')
    archives = {}
    for role, record in records.items():
        name = record['filename']
        if not re.fullmatch(r'qupathxx-[a-z0-9.-]+\.zip', name) or name in {path.name for path in archives.values()}:
            raise ValueError('Invalid or duplicate handoff archive name')
        path = pinned_archive(source, role, name, record)
        with zipfile.ZipFile(path) as bundle:
            if check_archive(bundle, role) != record['members']:
                raise ValueError('Handoff archive membership count differs: ' + role)
            if role in {'native','sdk','source'}:
                metadata = json.loads(bundle.read('RELEASE.json'))
                if metadata['stage'] != role or metadata['source_sha256'] != source_id:
                    raise ValueError('Handoff archive source identity differs: ' + role)
            if role == 'source' and hashlib.sha256(bundle.read('source-inputs.sha256')).hexdigest() != source_id:
                raise ValueError('Handoff source manifest differs')
            if role == 'dependency_source' and json.loads(bundle.read('sources.json'))['source_sha256'] != source_id:
                raise ValueError('Dependency source companion identity differs')
        archives[role] = path
    for name, record in handoff.get('supplemental_provider_archives', {}).items():
        roles = [role for role, prefix in SUPPLEMENTAL.items()
                 if re.fullmatch(prefix + r'-[0-9]+\.[0-9]+\.[0-9]+-windows-x64\.zip', name)]
        if (len(roles) != 1 or roles[0] in archives
                or name in {path.name for path in archives.values()}):
            raise ValueError('Invalid or duplicate supplemental provider archive: ' + name)
        role = roles[0]
        path = pinned_archive(source, role, name, record)
        with zipfile.ZipFile(path) as bundle:
            check_archive(bundle, role)
            members = set(bundle.namelist())
            if role == 'envi':
                required = {ENVI_MANIFEST, 'qpx_envi_plugin.dll', 'licenses/qupathxx/LICENSE'}
            elif role == 'ome_roi':
                required = {OME_ROI_MANIFEST, OME_ROI_MODULE, 'NOTICE.txt', 'SOURCE.json', 'PACKAGE.json'}
            else:
                required = {DICOM_BIN + item for item in (DICOM_MODULE, DICOM_MANIFEST, OPENSLIDE_DLL)}
                required.update({'licenses/qupathxx/LICENSE', 'licenses/libdicom/LICENSE', 'licenses/uthash/LICENSE',
                                 'openslide-sdk/licenses/OpenSlide/COPYING.LESSER'})
            if not required <= members:
                raise ValueError('Supplemental provider archive lacks install members: ' + role)
            if role == 'dicom':
                with zipfile.ZipFile(archives['native']) as runtime:
                    if bundle.read(DICOM_BIN + OPENSLIDE_DLL) != runtime.read(OPENSLIDE_DLL):
                        raise ValueError('DICOM OpenSlide dependency differs from the native runtime')
        archives[role] = path
    validation = handoff.get('validation', {})
    position_reexport = 'backed_position_export_sha256' in validation
    if position_reexport and ('envi' not in archives or not re.fullmatch(
            r'[0-9a-f]{64}', validation['backed_position_export_sha256'])):
        raise ValueError('Backed position replay requires a valid receipt digest and the ENVI archive')
    checks = {'position_reexport'} if position_reexport else set()
    for key in ('matrix_market_gzip', 'matrix_market_zip', 'spatial_channel', 'verified_spatial_imports'):
        enabled = validation.get(key, False)
        if type(enabled) is not bool or (enabled and not position_reexport):
            raise ValueError(f'{key} verification requires the backed spatial exchange')
        if enabled:
            checks.add(key)
    deflate = validation.get('matrix_market_zip_deflate', False)
    if type(deflate) is not bool or (deflate and not {'matrix_market_gzip', 'matrix_market_zip'} <= checks):
        raise ValueError('Matrix Market ZIP Deflate verification requires the gzip and ZIP checks')
    if deflate:
        checks.add('matrix_market_zip_deflate')
    real_exchange = validation.get('matrix_market_real_exchange', False)
    if type(real_exchange) is not bool or (real_exchange and not deflate):
        raise ValueError('Continuous Matrix Market verification requires the Deflate ZIP check')
    if real_exchange:
        checks.add('matrix_market_real_exchange')
    ome_tiff_bit = validation.get('ome_tiff_bit', False)
    if type(ome_tiff_bit) is not bool:
        raise ValueError('Invalid OME-TIFF bit verification flag')
    if ome_tiff_bit:
        checks.add('ome_tiff_bit')
    ome_tiff_roi = validation.get('ome_tiff_roi', False)
    if type(ome_tiff_roi) is not bool or (ome_tiff_roi and 'ome_roi' not in archives):
        raise ValueError('OME-TIFF ROI verification requires the OME ROI provider archive')
    if ome_tiff_roi:
        with zipfile.ZipFile(archives['ome_roi']) as bundle, bundle.open(OME_ROI_MODULE) as module:
            if hashlib.file_digest(module, 'sha256').hexdigest() != validation.get('ome_roi_provider_sha256'):
                raise ValueError('OME ROI module differs from the verified provider')
        checks.add('ome_tiff_roi')
    for key in ('tiff_two_bit_labels', 'ome_bigtiff_routes', 'tiff_project_mask_replay', 'tiff_pyramid_replay'):
        enabled = validation.get(key, False)
        if type(enabled) is not bool:
            raise ValueError('Invalid TIFF verification flag: ' + key)
        if enabled:
            checks.add(key)
    dicom_review = validation.get('dicom_project_review', False)
    if type(dicom_review) is not bool or (dicom_review and 'dicom' not in archives):
        raise ValueError('DICOM project review verification requires the DICOM provider archive')
    if dicom_review:
        checks.add('dicom_project_review')
    return source_id, archives, None, None, checks


def install_supplemental(archives, installed, native):
    manifests = {}
    for role in (role for role in SUPPLEMENTAL if role in archives):
        provider = installed/'providers'/role
        with zipfile.ZipFile(archives[role]) as bundle:
            for name in bundle.namelist():
                if name.startswith(('licenses/', 'openslide-sdk/licenses/')):
                    target = provider/name
                elif role == 'envi' and name in (ENVI_MANIFEST, 'qpx_envi_plugin.dll'):
                    target = provider/name
                elif role == 'dicom' and name in (DICOM_BIN + DICOM_MODULE, DICOM_BIN + DICOM_MANIFEST):
                    target = native/PurePosixPath(name).name
                elif role == 'ome_roi' and name in (OME_ROI_MANIFEST, OME_ROI_MODULE, 'NOTICE.txt'):
                    target = provider/name
                else:
                    continue
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.open(name) as stream, target.open('xb') as output:
                    shutil.copyfileobj(stream, output)
        manifests[role] = {'envi': provider/ENVI_MANIFEST, 'dicom': native/DICOM_MANIFEST,
                           'ome_roi': provider/OME_ROI_MANIFEST}[role]
    return manifests


def check_raw_samples(raw, expected, provider, *, dtype='<u2', shape=(2, 2, 1)):
    data = raw.read_bytes()
    if data[:8] != b'\x93NUMPY\x01\x00':
        raise ValueError('Unexpected raw result encoding: ' + provider)
    offset = 10 + int.from_bytes(data[8:10], 'little')
    header = ast.literal_eval(data[10:offset].decode('ascii'))
    if header != dict(descr=dtype, fortran_order=False, shape=shape) or data[offset:] != expected:
        raise ValueError('Installed provider raw samples differ: ' + provider)


def check_envi(run, native, root, manifest):
    root.mkdir()
    header = root/'spectra.hdr'
    header.write_text('''ENVI
samples = 2
lines = 2
bands = 1
header offset = 0
file type = ENVI Standard
data type = 12
interleave = bip
byte order = 0
''', encoding='ascii')
    samples = b''.join(value.to_bytes(2, 'little') for value in RAW_SAMPLES)
    header.with_suffix('.img').write_bytes(samples)
    project, raw = root/'spectra.qpx', root/'spectra.npy'
    plugin = ['--reader-plugins', manifest]
    created = json.loads(run('envi-project-create', [native/'qupathxx_format_import.exe', *plugin,
                         'project-create', header, project, '--reader', 'org.qupathxx.envi']).read_bytes())
    if created['reader'] != 'org.qupathxx.envi':
        raise ValueError('Saved ENVI project uses the wrong provider')
    before = sha(project)
    image_id = created['image_id']
    run('envi-project-raw', [native/'qupathxx_region.exe', *plugin, '--raw-project', project, image_id, raw])
    check_raw_samples(raw, samples, 'ENVI')
    run('envi-desktop-open', [native/'qupathxx_app.exe', *plugin, '--project', project,
                            '--image-id', image_id, '--layout', root/'preferences.ini', '--smoke'])
    if sha(project) != before:
        raise ValueError('ENVI replay changed the saved project')
    return {'project_sha256': before, 'raw_sha256': sha(raw)}


def check_dicom(run, native, root, manifest):
    fixture = Path(__file__).resolve().parent/'dicom-wsi-fixture'
    series = root/'series'
    series.mkdir(parents=True)
    primary, companion = series/'z_part1.dcm', series/'a_part2.dcm'
    for path in (primary, companion):
        shutil.copyfile(fixture/path.name, path)
    primary_sha = sha(primary)
    project = root/'slide.qpx'
    plugin = ['--reader-plugins', manifest]
    created = json.loads(run('dicom-project-create', [native/'qupathxx_format_import.exe', *plugin,
                         'project-create', primary, project, '--reader', 'org.qupathxx.dicom-wsi']).read_bytes())
    if created['reader'] != 'org.qupathxx.dicom-wsi' or (created['width'], created['height']) != (27, 16):
        raise ValueError('Saved DICOM project uses the wrong provider or dimensions')
    before = sha(project)
    image_id = created['image_id']
    crop = [native/'qupathxx_region.exe', *plugin, '--project-region', project, image_id, 13, 4, 0, 12, 6]
    output = root/'crop.pam'
    replay = json.loads(run('dicom-project-crop', [*crop, output, '--receipt']).read_bytes())
    expected = '0acd09b59e5c345d2965262bf4aa10205dde048f4653f07df15111d49e649df1'
    source = replay['reader_source']
    if (sha(output) != expected or replay['sha256'] != expected or source['scope'] != 'compound_files'
            or [Path(item['path']) for item in source['companions']] != [companion]):
        raise ValueError('DICOM replay differs in pixels or guarded companion identity')
    run('dicom-desktop-open', [native/'qupathxx_app.exe', *plugin, '--project', project,
                             '--image-id', image_id, '--layout', root/'preferences.ini', '--smoke'])
    shutil.copyfile(companion, root/'original-companion.dcm')
    shutil.copyfile(fixture/'changed-instance.dcm', companion)
    changed = root/'changed.pam'
    run('dicom-changed-direct-crop', [native/'qupathxx_region.exe', *plugin, '--reader',
                                    'org.qupathxx.dicom-wsi', primary, 13, 4, 0, 12, 6, changed])
    changed_expected = '494308305235a2a2bf9ee478db2a609f9e2bd80b046bca01b5f437c54ef56a33'
    if sha(changed) != changed_expected:
        raise ValueError('Replacement companion does not yield the expected direct crop')
    refused = root/'refused.pam'
    diagnostic = run('dicom-changed-companion', [*crop, refused, '--receipt'], expected_exit=1).read_bytes()
    if refused.exists() or b'Reader plugin source files changed; review explicitly' not in diagnostic:
        raise ValueError('DICOM saved replay did not refuse the changed companion')
    if sha(project) != before or sha(primary) != primary_sha:
        raise ValueError('DICOM replay changed the saved project or primary instance')
    return {'project_sha256': before, 'crop_sha256': expected, 'changed_crop_sha256': changed_expected,
            'changed_companion_refused': True}


def check_dicom_project_review(run, native, root, manifest):
    fixture = Path(__file__).resolve().parent/'dicom-wsi-fixture'
    series = root/'series'
    series.mkdir(parents=True)
    primary, companion = series/'z_part1.dcm', series/'a_part2.dcm'
    for path in (primary, companion):
        shutil.copyfile(fixture/path.name, path)
    importer, region = (native/name for name in ('qupathxx_format_import.exe', 'qupathxx_region.exe'))
    plugin = ['--reader-plugins', manifest]
    provider = 'org.qupathxx.dicom-wsi'
    auto, legacy, upgraded, migrated = (root/name for name in ('auto.qpx', 'legacy.qpx', 'upgraded.qpx', 'migrated.qpx'))
    automatic = json.loads(run('dicom-review-auto-create', [importer, *plugin, 'project-create', primary, auto]).read_bytes())
    old = json.loads(run('dicom-review-legacy-create', [importer, 'project-create', primary, legacy]).read_bytes())
    if (automatic['reader'], old['reader']) != (provider, 'openslide'):
        raise ValueError('Automatic DICOM creation differs with or without the configured provider')
    legacy_digest = sha(legacy)

    foreign = root/'study.qpproj'
    foreign.write_text(json.dumps({'version': '0.7.0', 'images': [{'entryID': 1, 'imageName': 'DICOM',
        'serverBuilder': {'builderType': 'uri', 'providerClassName': 'qupath.lib.images.servers.bioformats.BioFormatsServerBuilder',
                          'uri': primary.as_uri(), 'args': ['--series', '0'], 'metadata': {'width': 27, 'height': 16}}}]}),
        encoding='utf8')
    preview_args = [importer, *plugin, 'qupath-project-preview', foreign]
    preview = json.loads(run('dicom-review-preview', preview_args).read_bytes())
    if preview['issues'] or [image['reader'] for image in preview['images']] != [provider]:
        raise ValueError('QuPath migration did not select the guarded DICOM provider')
    original = companion.rename(root/'old-companion.dcm')
    shutil.copyfile(original, companion)
    import_args = [importer, *plugin, 'qupath-project-import', foreign, migrated, '--expect-review']
    stale = run('dicom-review-reject-stale', [*import_args, preview['review_sha256']], expected_exit=2)
    if migrated.exists() or 'review changed' not in json.loads(stale.read_bytes())['error']:
        raise ValueError('DICOM migration reused a stale companion review')
    fresh = json.loads(run('dicom-review-refresh', preview_args).read_bytes())
    run('dicom-review-migrate', [*import_args, fresh['review_sha256']])

    review = json.loads(run('dicom-review-upgrade', [importer, *plugin, 'project-review-source', legacy,
                            old['image_id'], primary, '--upgrade-dicom-wsi']).read_bytes())
    if (review['comparison'] != 'changed_implementation' or not review['requires_acceptance']
            or review['scope'] != 'compound_files'
            or [Path(item['path']) for item in review['companions']] != [companion]):
        raise ValueError('DICOM upgrade review did not bind the new implementation and companion')
    adopt = [importer, *plugin, 'project-adopt-source', legacy, old['image_id'], primary,
             review['review_sha256'], upgraded, '--upgrade-dicom-wsi']
    refused = run('dicom-review-reject-unaccepted', adopt, expected_exit=2)
    if upgraded.exists() or 'explicit accept_changed' not in json.loads(refused.read_bytes())['error']:
        raise ValueError('DICOM upgrade adopted a new implementation without acceptance')
    run('dicom-review-adopt', [*adopt, '--accept-changed'])
    expected = '0acd09b59e5c345d2965262bf4aa10205dde048f4653f07df15111d49e649df1'
    for name, project in [('migrated', migrated), ('upgraded', upgraded)]:
        output = root/(name+'.pam')
        replay = json.loads(run('dicom-review-'+name+'-crop', [region, *plugin, '--project-region',
                                project, 1, 13, 4, 0, 12, 6, output, '--receipt']).read_bytes())
        if (replay['reader'] != provider or replay['sha256'] != expected or sha(output) != expected
                or [Path(item['path']) for item in replay['reader_source']['companions']] != [companion]):
            raise ValueError('DICOM migration or upgrade changed guarded crop replay')
    if sha(legacy) != legacy_digest:
        raise ValueError('DICOM upgrade changed the input project')
    return {'crop_sha256': expected, 'migrated_sha256': sha(migrated), 'upgraded_sha256': sha(upgraded),
            'changed_review_refused': True, 'unaccepted_upgrade_refused': True}


def check_spatial_deflate_index(run, cli, root, names):
    matrix, features, barcodes = names
    archive = root/'reordered.zip'
    with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED) as bundle:
        for path in (barcodes, features, matrix):
            mode = zipfile.ZIP_STORED if path == features else zipfile.ZIP_DEFLATED
            bundle.writestr(path.name, path.read_bytes(), compress_type=mode)
    archive_sha = sha(archive)
    indexed = root/'reordered.qmx'
    reference = json.loads(run('spatial-index-unpacked', [cli, 'matrix-market-index', *names,
                               root/'unpacked.qmx', '--catalogue', 'tenx']).read_bytes())
    result = json.loads(run('spatial-index-deflate', [cli, 'matrix-market-index-zip', archive, indexed]).read_bytes())
    if (sha(indexed) != reference['file_sha256'] or result['file_sha256'] != reference['file_sha256']
            or result['source_sha256'] != reference['source_sha256']):
        raise ValueError('Reordered Deflate ZIP indexing differs from the exact unpacked QMX')
    damaged = bytearray(archive.read_bytes())
    directory = int.from_bytes(damaged[-6:-2], 'little')
    damaged[14] ^= 1
    damaged[directory + 16] ^= 1
    bad, refused = root/'deflate-bad-crc.zip', root/'deflate-refused.qmx'
    bad.write_bytes(damaged)
    log = run('spatial-reject-deflate-crc', [cli, 'matrix-market-index-zip', bad, refused], expected_exit=2)
    if (refused.exists() or 'Matrix Market ZIP member CRC' not in json.loads(log.read_bytes())['error']
            or sha(archive) != archive_sha):
        raise ValueError('Deflate archive CRC handling or source preservation differs')
    return indexed, result


def check_position_reexport(run, native, user, manifest, checks):
    root = user/'spatial exchange'
    root.mkdir()
    matrix, features, barcodes = (root/name for name in ('matrix.mtx', 'features.tsv', 'barcodes.tsv'))
    market = (b'%%MatrixMarket matrix coordinate integer general\n2 3 3\n'
              b'1 1 18446744073709551615\n1 3 0\n2 2 9007199254740993\n')
    matrix.write_bytes(market)
    features.write_bytes(b'A\tGene A\tGene Expression\nB\tGene B\tGene Expression\n')
    barcodes.write_bytes('0001\n1\nμ\n'.encode('utf8'))
    indexed, positions = root/'exchange.qmx', root/'positions.tsv'
    header = 'observation_id\tx_px\ty_px\n'
    rows = ['0001\t0.5\t0.75\n', '1\t1.25\t1.25\n', 'μ\t0.25\t1.5\n']
    positions.write_bytes((header + rows[2] + rows[0] + rows[1]).encode('utf8'))
    expected = (header + ''.join(rows)).encode('utf8')
    cli = native/'qupathxx_format_import.exe'
    inputs = [matrix, features, barcodes]
    matrix_market_gzip = 'matrix_market_gzip' in checks
    if matrix_market_gzip:
        inputs = [path.with_suffix(path.suffix + '.gz') for path in inputs]
        for source, dest in zip((matrix, features, barcodes), inputs):
            dest.write_bytes(gzip.compress(source.read_bytes(), mtime=0))
        bad = root/'bad-crc.tsv.gz'
        corrupt = bytearray(inputs[1].read_bytes())
        corrupt[-8] ^= 1
        bad.write_bytes(corrupt)
        rejected = root/'refused.qmx'
        log = run('spatial-reject-gzip-crc', [cli, 'matrix-market-index', inputs[0], bad, inputs[2], rejected,
                  '--catalogue', 'tenx'], expected_exit=2)
        if rejected.exists() or 'Invalid or truncated Matrix Market gzip' not in json.loads(log.read_bytes())['error']:
            raise ValueError('Spatial index did not refuse the corrupted gzip catalogue')
    index = json.loads(run('spatial-index', [cli, 'matrix-market-index', *inputs,
                            indexed, '--catalogue', 'tenx']).read_bytes())
    matrix_market_zip_deflate = 'matrix_market_zip_deflate' in checks
    if matrix_market_zip_deflate:
        indexed, index = check_spatial_deflate_index(run, cli, root, (matrix, features, barcodes))
    plugin = [cli, '--reader-plugins', manifest]
    base = user/'envi/spectra.qpx'
    base_sha = sha(base)
    project = root/'restored.qpx'
    explicit_channel = 'spatial_channel' in checks
    plane_options = ['--frame-channel', 0] if explicit_channel else []
    restore = json.loads(run('spatial-restore', [*plugin, 'project-matrix-import-positions', base, 1,
                             indexed, positions, project, *plane_options]).read_bytes())
    if not restore['owned'] or restore['observations'] != len(rows):
        raise ValueError('Spatial restore did not retain the whole matrix and point catalogue')
    if explicit_channel and restore['plane'] != dict(channel=0, z=0, time=0):
        raise ValueError('Spatial restore did not retain the explicit channel')
    before = sha(project)
    offline = root/'offline inputs'
    offline.mkdir()
    for path in (indexed, positions):
        path.rename(offline/path.name)
    association = restore['matrix_source_sha256']
    common = [project, restore['image_id'], association]
    replay = root/'positions-replayed.tsv'
    export = [*plugin, 'project-matrix-export-positions', *common]
    report = json.loads(run('spatial-reexport-positions', [*export, replay, '--frame-id',
                            restore['coordinate_frame'], *plane_options]).read_bytes())
    if (replay.read_bytes() != expected or report['coordinate_frame'] != restore['coordinate_frame']
            or report['matrix_file_sha256'] != index['file_sha256']):
        raise ValueError('Spatial export differs in observation order, positions or saved identity')
    rejected = root/'refused.tsv'
    log = run('spatial-reject-wrong-frame', [*export, rejected, '--frame-id', 'unrelated', *plane_options], expected_exit=2)
    if rejected.exists() or 'No backed or indexed expression observations' not in json.loads(log.read_bytes())['error']:
        raise ValueError('Spatial export did not refuse the wrong saved frame')
    counts = root/'counts.zip'
    run('spatial-reexport-counts', [*plugin, 'project-matrix-export-mtx', *common, counts])
    with zipfile.ZipFile(counts) as bundle:
        if (bundle.read('matrix.mtx') != market or bundle.read('features.tsv') != features.read_bytes()
                or bundle.read('barcodes.tsv') != barcodes.read_bytes()):
            raise ValueError('Restored counts, sparse zeros or catalogues differ')
    direct_qmx_sha256 = None
    if 'matrix_market_zip' in checks:
        report_bytes = run('spatial-format-catalog', [cli, '--formats']).read_bytes()
        for frontend in ('region', 'batch'):
            if run(frontend+'-format-catalog', [native/f'qupathxx_{frontend}.exe', '--formats']).read_bytes() != report_bytes:
                raise ValueError('Installed frontends disagree on format capabilities')
        catalog = json.loads(report_bytes)
        capability, = [row for row in catalog['matrix'] if row['provider_id'] == 'matrix-market']
        if capability['can_import_zip'] is not True or capability['can_import_gzip'] is not matrix_market_gzip:
            raise ValueError('Installed Matrix Market capabilities differ from the handoff')
        if matrix_market_zip_deflate and capability.get('can_import_zip_deflate') is not True:
            raise ValueError('Installed catalog does not advertise Matrix Market ZIP Deflate')
        if 'matrix_market_real_exchange' in checks and capability.get('can_import_real') is not True:
            raise ValueError('Installed catalog does not advertise Matrix Market real exchange')
        reference = index
        if matrix_market_gzip and not matrix_market_zip_deflate:
            reference = json.loads(run('spatial-index-unpacked', [cli, 'matrix-market-index', matrix, features,
                                       barcodes, root/'unpacked.qmx', '--catalogue', 'tenx']).read_bytes())
        direct = root/'direct.qmx'
        receipt = json.loads(run('spatial-index-zip', [cli, 'matrix-market-index-zip', counts, direct]).read_bytes())
        direct_qmx_sha256 = sha(direct)
        if (direct_qmx_sha256 != reference['file_sha256'] or direct_qmx_sha256 != receipt['file_sha256']
                or receipt['source_sha256'] != reference['source_sha256']):
            raise ValueError('Direct ZIP indexing differs from the exact unpacked QMX')
    if sha(project) != before or sha(base) != base_sha:
        raise ValueError('Spatial exchange changed a saved input project')
    receipt = {'project_sha256': before, 'positions_sha256': sha(replay), 'counts_sha256': sha(counts),
               'matrix_market_gzip': matrix_market_gzip, 'direct_qmx_sha256': direct_qmx_sha256, 'explicit_channel': explicit_channel}
    if matrix_market_zip_deflate:
        receipt['deflate_qmx_sha256'] = index['file_sha256']
    return receipt


def check_real_matrix_exchange(run, native, root):
    class Stream(io.BytesIO):
        def seek(self, *args):
            raise OSError('test archive stream cannot seek')

    root.mkdir()
    domain = 'fixture-continuous'
    payloads = {'barcodes.tsv': b'0001\n1\n', 'features.tsv': b'A\tGene A\tGene Expression\nB\tGene B\tGene Expression\n',
                'matrix.mtx': b'%%MatrixMarket matrix coordinate real general\n% qpx-value-domain fixture-continuous\n'
                              b'2 2 4\n1 1 -0\n1 2 -1.25\n2 1 5e-324\n2 2 1.7976931348623157e308\n'}
    stream = Stream()
    with zipfile.ZipFile(stream, 'w', zipfile.ZIP_DEFLATED) as bundle:
        for name, data in payloads.items():
            bundle.writestr(name, data, compress_type=zipfile.ZIP_STORED if name == 'features.tsv' else zipfile.ZIP_DEFLATED)
            (root/name).write_bytes(data)
    archive = root/'streamed.zip'
    archive.write_bytes(stream.getvalue())
    with zipfile.ZipFile(archive) as bundle:
        if not all(member.flag_bits & 8 for member in bundle.infolist()):
            raise ValueError('Authored continuous archive lacks data descriptors')
    cli = native/'qupathxx_format_import.exe'
    indexed, plain = root/'streamed.qmx', root/'plain.qmx'
    result = json.loads(run('real-index-streamed', [cli, 'matrix-market-index-zip', archive, indexed,
                                                     '--real']).read_bytes())
    run('real-index-plain', [cli, 'matrix-market-index', root/'matrix.mtx', root/'features.tsv',
                             root/'barcodes.tsv', plain, '--catalogue', 'tenx', '--real'])
    indexed_sha = sha(indexed)
    if (result['domain'] != 'continuous' or result['value_domain'] != domain or
            result['file_sha256'] != indexed_sha or sha(plain) != indexed_sha):
        raise ValueError('Streamed and unpacked continuous matrix identities differ')
    source, base, saved = root/'source.ppm', root/'base.qpx', root/'restored.qpx'
    positions = root/'positions.tsv'
    source.write_bytes(b'P6\n2 2\n255\n'+bytes(range(12)))
    positions.write_bytes(b'observation_id\tx_px\ty_px\n0001\t0.5\t1\n1\t1.5\t1\n')
    run('real-project', [cli, 'project-create', source, base, '--reader', 'ppm'])
    base_sha = sha(base)
    restored = json.loads(run('real-restore', [cli, 'project-matrix-import-positions', base, 1, indexed,
                                              positions, saved]).read_bytes())
    indexed.rename(root/'streamed-offline.qmx')
    common = [saved, 1, restored['matrix_source_sha256']]
    replay = root/'replayed.zip'
    run('real-reexport', [cli, 'project-matrix-export-mtx', *common, replay, '--real'])
    with zipfile.ZipFile(replay) as bundle:
        rendered = bundle.read('matrix.mtx').splitlines()
        expected = [-0.0, -1.25, 5e-324, float.fromhex('0x1.fffffffffffffp+1023')]
        entries = [line.split() for line in rendered[3:]]
        if (rendered[:3] != [b'%%MatrixMarket matrix coordinate real general',
                             b'% qpx-value-domain fixture-continuous', b'2 2 4']
                or [tuple(entry[:2]) for entry in entries] != [(b'1',b'1'), (b'1',b'2'), (b'2',b'1'), (b'2',b'2')]
                or [struct.pack('<d', float(entry[2])) for entry in entries] != [struct.pack('<d', v) for v in expected]
                or any(bundle.read(name) != payloads[name] for name in ('features.tsv', 'barcodes.tsv'))):
            raise ValueError('Saved continuous replay changed binary64 bits, axes or domain')
    replayed_positions = root/'replayed.tsv'
    run('real-reexport-positions', [cli, 'project-matrix-export-positions', *common, replayed_positions,
                                    '--frame-id', restored['coordinate_frame']])
    if replayed_positions.read_bytes() != positions.read_bytes() or sha(base) != base_sha:
        raise ValueError('Saved continuous replay changed positions or input project')
    return {'qmx_sha256': indexed_sha, 'archive_sha256': sha(replay), 'positions_sha256': sha(replayed_positions)}


def check_verified_spatial_source(run, native, root):
    root.mkdir()
    image = root/'target.ppm'
    ppm_header = b'P6\n2 2\n255\n'
    image.write_bytes(ppm_header + bytes(range(12)))
    cli = native/'qupathxx_format_import.exe'
    base, verified, adopted = (root/name for name in ('base.qpx', 'verified.qpx', 'adopted.qpx'))
    run('verified-spatial-create', [cli, 'project-create', image, base, '--reader', 'ppm'])
    first = json.loads(run('verified-spatial-review', [cli, 'project-review-source', base, 1, image]).read_bytes())
    run('verified-spatial-bind', [cli, 'project-adopt-source', base, 1, image, first['review_sha256'], verified])
    before = sha(verified)

    matrix, features, barcodes, positions, indexed = (root/name for name in
        ('matrix.mtx', 'features.tsv', 'barcodes.tsv', 'positions.tsv', 'source.qmx'))
    matrix.write_bytes(b'%%MatrixMarket matrix coordinate integer general\n1 1 1\n1 1 7\n')
    features.write_bytes(b'feature_id\nG\n')
    barcodes.write_bytes(b'observation_id\nA\n')
    positions.write_bytes(b'observation_id\tx_px\ty_px\nA\t1\t1\n')
    run('verified-spatial-index', [cli, 'matrix-market-index', matrix, features, barcodes,
                                  indexed, '--catalogue', 'qpx'])
    replacement = ppm_header + bytes(range(1, 13))
    image.write_bytes(replacement)
    backed, selected = root/'backed.qpx', root/'selected.qpx'

    def backed_import(project):
        return [cli, 'project-matrix-import-positions', project, 1, indexed, positions, backed]

    def selected_import(project):
        return [native/'qupathxx_spatial_counts.exe', project, selected, 1, matrix, features, positions, '--gene', 'G']

    for route, command, output in [('backed', backed_import, backed), ('selected', selected_import, selected)]:
        log = run('verified-spatial-refuse-'+route, command(verified), expected_exit=2)
        if output.exists() or b'differs from saved source verification' not in log.read_bytes():
            raise ValueError('Spatial import accepted a changed verified native image: ' + route)
    review = json.loads(run('verified-spatial-replacement', [cli, 'project-review-source', verified, 1, image]).read_bytes())
    if review['comparison'] != 'changed_bytes' or not review['requires_acceptance']:
        raise ValueError('Native source review did not require acceptance of the replacement')
    run('verified-spatial-adopt', [cli, 'project-adopt-source', verified, 1, image, review['review_sha256'],
                                   adopted, '--accept-changed'])
    for route, command in [('backed', backed_import), ('selected', selected_import)]:
        result = json.loads(run('verified-spatial-import-'+route, command(adopted)).read_bytes())
        if result['observations'] != 1:
            raise ValueError('Adopted native image did not publish the expected observation: ' + route)
    if sha(verified) != before or image.read_bytes() != replacement:
        raise ValueError('Verified source checks changed an input project or image')
    return {'verified_project_sha256': before, 'backed_sha256': sha(backed), 'selected_sha256': sha(selected)}


def oriented_tiff_fixture(xml, pixels, bit_depth, photometric):
    xml += b'\0'
    tags = [(256, 4, 1, 3), (257, 4, 1, 2), (258, 3, 1, bit_depth), (259, 3, 1, 1), (262, 3, 1, photometric),
            (266, 3, 1, 1), (270, 2, len(xml), 0), (273, 4, 1, 0), (274, 3, 1, 6),
            (277, 3, 1, 1), (278, 4, 1, 2), (279, 4, 1, len(pixels)), (284, 3, 1, 1)]
    xml_offset = 8 + 2 + 12 * len(tags) + 4
    offsets = {270: xml_offset, 273: xml_offset + len(xml)}
    directory = b''.join(struct.pack('<HHII', tag, kind, count, offsets.get(tag, value))
                         for tag, kind, count, value in tags)
    return struct.pack('<2sHIH', b'II', 42, 8, len(tags)) + directory + bytes(4) + xml + pixels


def check_ome_tiff_bit(run, native, root):
    root.mkdir()
    source = root/'oriented.ome.tif'
    xml = (b'<OME xmlns="http://www.openmicroscopy.org/Schemas/OME/2016-06"><Image ID="Image:0">'
           b'<Pixels ID="Pixels:0" SizeX="3" SizeY="2" SizeZ="1" SizeC="1" SizeT="1" '
           b'DimensionOrder="XYZCT" Type="bit" SignificantBits="1" PhysicalSizeX="2" PhysicalSizeY="4">'
           b'<Channel ID="Channel:0:0" SamplesPerPixel="1"/><TiffData/></Pixels></Image></OME>')
    # TIFF orientation 6 rotates the stored 3x2 MSB-first rows clockwise.
    fixture = oriented_tiff_fixture(xml, b'\x60\x80', 1, 0)
    source.write_bytes(fixture)
    region = native/'qupathxx_region.exe'
    bundle, raw = root/'exact.zip', root/'exact.npy'
    run('ome-bit-bundle', [region, '--raw', source, bundle, '--bundle'])
    result = json.loads(run('ome-bit-extract', [region, '--extract-raw-bundle', bundle, raw]).read_bytes())
    calibration = result['calibration']
    if (calibration['base_pixel_width_um'], calibration['base_pixel_height_um']) != (4, 2):
        raise ValueError('OME-TIFF orientation did not preserve physical pitch')
    samples = bytes([1, 0, 0, 1, 0, 1])
    check_raw_samples(raw, samples, 'OME-TIFF bit', dtype='|u1', shape=(3, 2, 1))
    project = root/'oriented.qpx'
    info = json.loads(run('ome-bit-create-project', [native/'qupathxx_format_import.exe', 'project-create',
                         source, project, '--reader', 'tiff']).read_bytes())
    if (info['width'], info['height']) != (2, 3):
        raise ValueError('Saved OME-TIFF frame does not have oriented dimensions')
    frozen = sha(project)
    replay = root/'replay.npy'
    run('ome-bit-project-raw', [region, '--raw-project', project, info['image_id'], replay])
    if replay.read_bytes() != raw.read_bytes():
        raise ValueError('Saved OME-TIFF project raw replay differs')
    display = root/'display.pam'
    run('ome-bit-project-display', [region, '--project-region', project, info['image_id'], 0, 0, 0, 2, 3, display])
    expected_display = b''.join(bytes([0 if bit else 255])*3 + b'\xff' for bit in samples)
    if display.read_bytes().split(b'ENDHDR\n', 1)[-1] != expected_display or sha(project) != frozen:
        raise ValueError('Saved OME-TIFF display polarity or project bytes differ')
    malformed, refused = root/'contradictory.ome.tif', root/'refused.npy'
    malformed.write_bytes(fixture.replace(b'SignificantBits="1"', b'SignificantBits="2"'))
    log = run('ome-bit-refuse-metadata', [region, '--raw', malformed, refused], expected_exit=2)
    if refused.exists() or b'SignificantBits of one' not in log.read_bytes() or source.read_bytes() != fixture:
        raise ValueError('OME-TIFF contradictory metadata did not refuse cleanly')
    return {'project_sha256': frozen, 'raw_sha256': sha(raw), 'display_sha256': sha(display)}


def check_ome_tiff_roi(run, native, root, manifest):
    root.mkdir()
    source, companion = root/'oriented.ome.tif', root/'master.ome'
    namespace = b'xmlns="http://www.openmicroscopy.org/Schemas/OME/2016-06"'
    pointer = (b'<OME ' + namespace + b' UUID="urn:qpx-pixels">'
               b'<BinaryOnly MetadataFile="master.ome" UUID="urn:qpx-master"/></OME>')
    xml = (b'<OME ' + namespace + b' UUID="urn:qpx-master"><Image ID="Image:0">'
           b'<Pixels ID="Pixels:0" SizeX="3" SizeY="2" SizeZ="1" SizeC="1" SizeT="1" '
           b'DimensionOrder="XYZCT" Type="uint8"><Channel ID="Channel:0:0"/>'
           b'<TiffData IFD="0"><UUID FileName="oriented.ome.tif">urn:qpx-pixels</UUID></TiffData></Pixels>'
           b'<ROIRef ID="ROI:0"/></Image><ROI ID="ROI:0"><Union>'
           b'<Point ID="Shape:Point" X="1.5" Y="0.5"/>'
           b'<Mask ID="Shape:Mask" X="0" Y="0" Width="2" Height="1">'
           b'<BinData Length="4" BigEndian="true">gA==</BinData></Mask></Union></ROI></OME>')
    fixture = oriented_tiff_fixture(pointer, bytes([11, 12, 13, 21, 22, 23]), 8, 1)
    source.write_bytes(fixture)
    companion.write_bytes(xml)
    importer = native/'qupathxx_format_import.exe'
    embedded, resolved = root/'embedded.xml', root/'resolved.xml'
    run('ome-roi-export-pointer', [importer, 'ome-tiff-export-xml', source, embedded])
    report = json.loads(run('ome-roi-export-master', [importer, 'ome-tiff-export-xml', source, resolved,
                                                    '--resolve-metadata']).read_bytes())
    if (embedded.read_bytes() != pointer or resolved.read_bytes() != xml or report['sha256'] != sha(companion)
            or Path(report['metadata_source']) != companion):
        raise ValueError('OME-TIFF XML export did not preserve the selected document')
    base, project = root/'base.qpx', root/'aligned.qpx'
    created = json.loads(run('ome-roi-create-project', [importer, 'project-create', source, base,
                                                       '--reader', 'tiff']).read_bytes())
    before = sha(base)
    command = [importer, '--format-plugins', manifest, 'annotations-import', 'org.qupathxx.ome-roi',
               base, created['image_id'], resolved, project]
    refused = run('ome-roi-refuse-implicit', command, expected_exit=2)
    if project.exists() or b'requires explicit stored-coordinate' not in refused.read_bytes():
        raise ValueError('OME-TIFF ROI import allowed implicit orientation')
    run('ome-roi-import', [*command, '--ome-tiff-coordinates', 'stored'])
    geojson, raw = root/'reopened.geojson', root/'reopened.npy'
    run('ome-roi-reopen', [importer, 'geojson-export', project, created['image_id'], geojson])
    run('ome-roi-raster-replay', [native/'qupathxx_region.exe', '--raw-project', project, created['image_id'], raw])
    check_raw_samples(raw, bytes([21, 11, 22, 12, 23, 13]), 'OME-TIFF ROI', dtype='|u1', shape=(3, 2, 1))
    features = {f['properties']['name']: f for f in json.loads(geojson.read_bytes())['features']}
    point, mask = features['Shape:Point']['geometry'], features['Shape:Mask']['geometry']
    if point != {'type': 'Point', 'coordinates': [1.5, 1.5]} or mask['type'] != 'Polygon':
        raise ValueError('OME-TIFF ROI replay changed point or mask geometry')
    ring, = mask['coordinates']
    if (len(ring) != 5 or ring[0] != ring[-1] or {tuple(vertex) for vertex in ring} != {(1, 0), (2, 0), (2, 1), (1, 1)}
            or sha(base) != before or source.read_bytes() != fixture or companion.read_bytes() != xml):
        raise ValueError('OME-TIFF ROI replay changed coverage or input bytes')
    return {'xml_sha256': sha(resolved), 'project_sha256': sha(project), 'raw_sha256': sha(raw),
            'provider_sha256': sha(manifest.with_name(OME_ROI_MODULE))}


def check_two_bit_labels(run, native, root):
    root.mkdir()
    source, mask = root/'samples.tif', root/'labels.tif'
    source.write_bytes(oriented_tiff_fixture(b'grayscale fixture', bytes([11, 12, 13, 21, 22, 23]), 8, 1))
    # Three labels, one background pixel and nonzero row padding.
    mask.write_bytes(oriented_tiff_fixture(b'two-bit labels', bytes([0x1b, 0xdb]), 2, 0))
    importer, labels = native/'qupathxx_format_import.exe', native/'qupathxx_labels.exe'
    base, selected, saved = root/'base.qpx', root/'selected.qpx', root/'labeled.qpx'
    run('two-bit-project', [importer, 'project-create', source, base, '--reader', 'tiff'])
    region = root/'crop.geojson'
    region.write_text(json.dumps({'type': 'FeatureCollection', 'features': [{
        'type': 'Feature', 'id': '1', 'properties': {'objectType': 'annotation'},
        'geometry': {'type': 'Polygon', 'coordinates': [[[0, 0], [2, 0], [2, 3], [0, 3], [0, 0]]]}}]}), encoding='utf8')
    report = json.loads(run('two-bit-roi', [importer, 'geojson-import', base, 1, region, selected,
                                            '--assume-pixels']).read_bytes())
    roi, = report['objects']
    protected = {path: sha(path) for path in (source, mask, selected)}
    capture = ['--image', 1, '--roi', roi['object_id'], '--channels', 1]
    identity = json.loads(run('two-bit-input', [labels, '--label-input', selected, *capture]).read_bytes())['input_sha256']
    imported = json.loads(run('two-bit-import', [labels, '--import-label-mask', selected, saved, *capture,
                                               '--mask', mask, '--producer', 'authored-fixture', '--producer-version', 1,
                                               '--model-sha256', 'a'*64, '--input-sha256', identity]).read_bytes())
    args = ['--image', 1, '--record', imported['record']]
    reopened = json.loads(run('two-bit-reopen', [labels, '--verify-labels', saved, *args]).read_bytes())
    report = root/'measurements.csv'
    run('two-bit-measurements', [labels, '--export-labels', saved, report, *args])
    with report.open(newline='', encoding='utf8') as stream:
        rows = [(int(row['source_label']), int(row['pixels']), float(row['sum'])) for row in csv.DictReader(stream)]
    if (imported['regions'] != 3 or imported['raster_sha256'] != reopened['raster_sha256']
            or rows != [(1, 2, 34), (2, 2, 36), (3, 1, 21)]
            or any(sha(path) != digest for path, digest in protected.items())):
        raise ValueError('Two-bit label identities, sums or protected inputs differ')
    return {'raster_sha256': reopened['raster_sha256'], 'measurements_sha256': sha(report)}


def tiff_with_mask_page():
    # Two 3x2 IFDs. The main acquisition has 1x2 um sampling. The
    # secondary IFD carries the TIFF transparency-mask photometric and flag.
    def directory(tags, next_ifd):
        return (struct.pack('<H', len(tags))
                + b''.join(struct.pack('<HHII', *tag) for tag in sorted(tags))
                + struct.pack('<I', next_ifd))

    def raster(bits, photometric, offset, size):
        return [(256, 4, 1, 3), (257, 4, 1, 2), (258, 3, 1, bits), (259, 3, 1, 1),
                (262, 3, 1, photometric), (273, 4, 1, offset), (277, 3, 1, 1),
                (278, 4, 1, 2), (279, 4, 1, size)]

    mask_ifd = 8 + 2 + 12*12 + 4
    resolution = mask_ifd + 2 + 12*10 + 4
    main_pixels = resolution + 16
    main = raster(8, 1, main_pixels, 6)
    main.extend([(282, 5, 1, resolution), (283, 5, 1, resolution+8), (296, 3, 1, 3)])
    mask = raster(1, 4, main_pixels+6, 2)
    mask.append((254, 4, 1, 4))
    return (struct.pack('<2sHI', b'II', 42, 8) + directory(main, mask_ifd) + directory(mask, 0)
            + struct.pack('<4I', 10000, 1, 5000, 1) + bytes([11, 12, 13, 21, 22, 23, 0x60, 0x80]))


def check_tiff_project_mask_replay(run, native, root):
    root.mkdir()
    source = root/'samples.tif'
    source.write_bytes(tiff_with_mask_page())
    fixture = sha(source)
    importer, region, labels = (native/name for name in
                                ('qupathxx_format_import.exe', 'qupathxx_region.exe', 'qupathxx_labels.exe'))
    qupath = root/'project.qpproj'
    builder = {'builderType': 'uri', 'providerClassName': 'qupath.lib.images.servers.imageio.ImageIoImageServerBuilder',
               'uri': source.as_uri(), 'metadata': {'width': 3, 'height': 2, 'pixelCalibration': {
                   'pixelWidth': {'value': 0.625, 'unit': 'µm'}, 'pixelHeight': {'value': 1.25, 'unit': 'µm'}}}}
    entry = {'entryID': 1, 'imageName': 'Calibrated TIFF', 'serverBuilder': builder}
    qupath.write_text(json.dumps({'version': '0.7.0', 'images': [entry]}), encoding='utf8')
    original_project = sha(qupath)
    base = root/'base.qpx'
    run('mask-migrate-project', [importer, 'qupath-project-import', qupath, base])
    crop = root/'crop.geojson'
    crop.write_text(json.dumps({'type': 'FeatureCollection', 'features': [{
        'type': 'Feature', 'id': '1', 'properties': {'objectType': 'annotation'},
        'geometry': {'type': 'Polygon', 'coordinates': [[[0, 0], [3, 0], [3, 2], [0, 2], [0, 0]]]}}]}), encoding='utf8')
    selected = root/'roi.qpx'
    report = json.loads(run('mask-select-roi', [importer, 'geojson-import', base, 1, crop,
                                               selected, '--assume-pixels']).read_bytes())
    roi, = report['objects']
    selected_project = sha(selected)
    saved = root/'labeled.qpx'
    capture = ['--image', 1, '--roi', roi['object_id'], '--channels', 1]
    identity = json.loads(run('mask-label-input', [labels, '--label-input', selected, *capture]).read_bytes())['input_sha256']
    report = json.loads(run('mask-select-page', [labels, '--import-label-mask', selected, saved, *capture,
        '--mask', source, '--mask-series', 1, '--producer', 'authored-fixture', '--producer-version', 1,
        '--model-sha256', 'a'*64, '--input-sha256', identity]).read_bytes())
    args = ['--image', 1, '--record', report['record']]
    reopened = json.loads(run('mask-reopen', [labels, '--verify-labels', saved, *args]).read_bytes())
    measurements = root/'measurements.csv'
    run('mask-measurements', [labels, '--export-labels', saved, measurements, *args])
    with measurements.open(newline='', encoding='utf8') as stream:
        rows = [(int(row['source_label']), int(row['pixels']), float(row['sum'])) for row in csv.DictReader(stream)]
    if report['raster_sha256'] != reopened['raster_sha256'] or rows != [(1, 3, 46)]:
        raise ValueError('Selected TIFF mask did not retain its foreground codes and original-image measurements')

    bundle, raw = root/'project-raw.zip', root/'project-raw.npy'
    saved_project = sha(saved)
    run('mask-project-raw-bundle', [region, '--raw-project', saved, 1, bundle, '--bundle'])
    offline = root/'offline.tif'
    source.rename(offline)
    receipt = json.loads(run('mask-project-raw-extract', [region, '--extract-raw-bundle', bundle, raw]).read_bytes())
    if (receipt['region']['project_xy'] != {'base_pixel_width_um': 0.625, 'base_pixel_height_um': 1.25}
            or receipt['calibration'] != {'base_pixel_width_um': 1, 'base_pixel_height_um': 2, 'level_downsample': 1}
            or sha(offline) != fixture or sha(qupath) != original_project
            or sha(selected) != selected_project or sha(saved) != saved_project):
        raise ValueError('Raw export lost effective or acquisition calibration, or changed a protected input')
    check_raw_samples(raw, bytes([11, 12, 13, 21, 22, 23]), 'calibrated TIFF project', dtype='|u1', shape=(2, 3, 1))
    offline.rename(source)
    return {'record': reopened['record'], 'measurements_sha256': sha(measurements), 'bundle_sha256': sha(bundle)}


def check_tiff_pyramid_replay(run, native, root):
    root.mkdir()
    source = root/'pyramid.tif'
    grids = [(17, 513), (2, 33)]

    def sample(level, x, y):
        return (7*x + 31*y + 43*level) % 256

    def covered(level, x, y):
        return (x + 2*y + level) % 3 != 0

    # Masks precede/follow the corresponding raster, so child position cannot
    # supply the association. Store both Deflate compression tags.
    directories, payloads = [], []
    for level, mask, compression in [(0, False, 1), (1, True, 8), (1, False, 1), (0, True, 32946)]:
        width, height = grids[level]
        if mask:
            packed = bytes(sum(int(covered(level, x, y)) << (7-x%8)
                               for x in range(start, min(width, start+8)))
                           for y in range(height) for start in range(0, width, 8))
            data = zlib.compress(packed)
        else:
            data = bytes(sample(level, x, y) for y in range(height) for x in range(width))
        directories.append([(254, 4, 1, 4*mask+level), (256, 4, 1, width), (257, 4, 1, height),
                            (258, 3, 1, 1 if mask else 8), (259, 3, 1, compression),
                            (262, 3, 1, 4 if mask else 1), (277, 3, 1, 1), (278, 4, 1, height),
                            (279, 4, 1, len(data))])
        payloads.append(data)
    end = 8
    offsets = []
    for index, tags in enumerate(directories):
        offsets.append(end)
        end += 6 + 12*(len(tags) + 1 + (4 if index == 0 else 0))
    directories[0].extend([(330, 4, 3, end), (282, 5, 1, end+12), (283, 5, 1, end+20), (296, 3, 1, 3)])
    position = end + 28
    contents = bytearray(struct.pack('<2sHI', b'II', 42, 8))
    for tags, data in zip(directories, payloads):
        tags.append((273, 4, 1, position))
        position += len(data)
        contents.extend(struct.pack('<H', len(tags)))
        contents.extend(b''.join(struct.pack('<HHII', *tag) for tag in sorted(tags)))
        contents.extend(bytes(4))
    contents.extend(struct.pack('<7I', *offsets[1:], 10000, 1, 5000, 1))
    contents.extend(b''.join(payloads))
    source.write_bytes(contents)
    source_digest = sha(source)

    importer, region = (native/name for name in ('qupathxx_format_import.exe', 'qupathxx_region.exe'))
    project = root/'pyramid.qpx'
    run('tiff-pyramid-create', [importer, 'project-create', source, project, '--reader', 'tiff'])
    project_digest = sha(project)
    crops = {}
    for level, scale, x, y, width, height in [(0, 1, 2, 3, 3, 2), (1, 16, 1, 2, 1, 4)]:
        output = root/f'level-{level}.pam'
        run(f'tiff-pyramid-level-{level}', [region, '--project-region', project, 1, x*scale, y*scale,
                                          level, width, height, output])
        expected = bytearray()
        for row in range(y, y+height):
            for col in range(x, x+width):
                value = sample(level, col, row)
                expected.extend((value, value, value, 255) if covered(level, col, row) else (0, 0, 0, 0))
        header = f'P7\nWIDTH {width}\nHEIGHT {height}\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n'.encode('ascii')
        if output.read_bytes() != header + expected:
            raise ValueError('TIFF pyramid did not apply its exact per-level coverage')
        crops[str(level)] = sha(output)

    bundle, raw = root/'overview.zip', root/'overview.npy'
    run('tiff-pyramid-raw-bundle', [region, '--raw-project', project, 1, bundle, '--bundle',
                                  '--level', 1, '--x', 16, '--y', 32, '--width', 1, '--height', 4])
    receipt = json.loads(run('tiff-pyramid-raw-extract', [region, '--extract-raw-bundle', bundle, raw]).read_bytes())
    if (receipt['calibration'] != {'base_pixel_width_um': 1, 'base_pixel_height_um': 2, 'level_downsample': 16}
            or sha(source) != source_digest or sha(project) != project_digest):
        raise ValueError('TIFF pyramid calibration, source or saved project changed')
    check_raw_samples(raw, bytes(sample(1, 1, y) for y in range(2, 6)),
                      'masked TIFF pyramid', dtype='|u1', shape=(4, 1, 1))
    return {'fixture_sha256': source_digest, 'crop_sha256': crops, 'raw_sha256': sha(raw)}


def add_bigtiff_probe(consumer):
    shutil.copy2(Path(__file__).with_name('native_tiff_route_probe.cpp'), consumer)
    with (consumer/'CMakeLists.txt').open('a', encoding='utf8') as cmake:
        cmake.write('\nadd_executable(native_tiff_route_probe native_tiff_route_probe.cpp)\n'
                    'target_link_libraries(native_tiff_route_probe PRIVATE qupathxx::core)\n'
                    'target_compile_options(native_tiff_route_probe PRIVATE /utf-8 /showIncludes)\n'
                    'qupathxx_stage_runtime(native_tiff_route_probe)\n')


def check_bigtiff_routes(run, probe, root):
    root.mkdir()
    xml = (b'<OME xmlns="http://www.openmicroscopy.org/Schemas/OME/2016-06"><Image ID="Image:0">'
           b'<Pixels ID="Pixels:0" SizeX="3" SizeY="2" SizeZ="1" SizeC="1" SizeT="1" '
           b'DimensionOrder="XYZCT" Type="uint16" PhysicalSizeX="0.5" PhysicalSizeY="2">'
           b'<Channel ID="Channel:0:0"/><TiffData/></Pixels></Image></OME>\0')
    xml_offset = 16 + 8 + 20*12 + 8
    pixel_offset = (xml_offset + len(xml) + 7) & ~7
    tags = [(256, 4, 1, 3), (257, 4, 1, 2), (258, 3, 1, 16), (259, 3, 1, 1), (262, 3, 1, 1),
            (270, 2, len(xml), xml_offset), (273, 16, 1, pixel_offset), (277, 3, 1, 1), (278, 4, 1, 2),
            (279, 16, 1, 12), (284, 3, 1, 1), (339, 3, 1, 1)]
    fixture = (struct.pack('<2sHHHQQ', b'II', 43, 8, 0, 16, len(tags))
               + b''.join(struct.pack('<HHQQ', *tag) for tag in tags) + bytes(8) + xml
               + bytes(pixel_offset-xml_offset-len(xml)) + struct.pack('<6H', 0, 1000, 2000, 3000, 4000, 5000))
    images = [root/('pixels.ome.'+suffix) for suffix in ('BTF', 'tf2', 'tf8')]
    for path in images:
        path.write_bytes(fixture)
    (root/'counts.mtx').write_bytes(b'%%MatrixMarket matrix coordinate integer general\n1 1 1\n1 1 7\n')
    (root/'features.tsv').write_bytes(b'feature_id\nG\n')
    (root/'positions.tsv').write_bytes(b'observation_id\tx_um\ty_um\nA\t0.5\t2\n')
    run('sdk-bigtiff-routing', [probe, root])
    if any(path.read_bytes() != fixture for path in images):
        raise ValueError('BigTIFF routing probe altered an input')
    return {'fixture_sha256': sha(images[0]), 'project_sha256': sha(root/'spatial.qpx')}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input',type=Path,required=True,help='Frozen Windows handoff directory')
    parser.add_argument('--handoff-sha256',help='Pinned SHA-256 of handoff.json for a native archive handoff')
    parser.add_argument('--work',type=Path,required=True,help='New, short external validation directory')
    parser.add_argument('--report',type=Path,required=True)
    parser.add_argument('--cmake',type=Path,help='Location of cmake.exe if absent from PATH')
    parser.add_argument('--software-gl', action='store_true', help='Use pinned test-only Mesa on headless CI hosts')
    args=parser.parse_args()
    if os.name!='nt':parser.error('This handoff is Windows x64 only')
    source,work,report=args.input.resolve(),args.work.absolute(),args.report.resolve()
    if args.handoff_sha256:
        source_id, archives, stages, entries, checks = published_bundle(source, args.handoff_sha256.lower())
    else:
        source_id, archives, stages, entries, checks = legacy_bundle(source)
    report.mkdir(parents=True,exist_ok=True)
    # New prefix only, outside the checkout/cache and the old rejected TEMP tree.
    work.mkdir(parents=True,exist_ok=False)
    for part in (work,*work.parents):
        if admission.reparse(part):raise ValueError('Validation prefix contains a link/reparse point')
    native,sdk=work/'installed/native app',work/'installed/native sdk'
    for name,target in [('native',native),('sdk',sdk)]:
        target.mkdir(parents=True)
        with zipfile.ZipFile(archives[name]) as archive:archive.extractall(target)
        if stages is not None:
            admission.check_stage(target,entries)
            for member in stages[name]:
                record=entries[member['material_id']]
                if sha(target/member['path'])!=record['sha256']:
                    raise ValueError('Installed path identity changed: '+member['path'])
    if args.handoff_sha256:
        with zipfile.ZipFile(archives['optional_providers']) as archive:
            archive.extractall(work/'installed')
    manifests = install_supplemental(archives, work/'installed', native)
    installed={str(p):sha(p) for p in (work/'installed').rglob('*') if p.is_file()}
    consumer,build=work/'example',work/'b'
    shutil.copytree(sdk/'share/qupathxx/examples/native_sdk',consumer)
    if 'ome_bigtiff_routes' in checks:
        add_bigtiff_probe(consumer)
    env=os.environ.copy()
    for key in list(env):
        if key.upper() in {'PYTHONPATH','PYTHONHOME','CMAKE_PREFIX_PATH','QUPATHXX_DIR','QUPATHXX_UI_LANGUAGE'}:
            env.pop(key)
    windows=Path(os.environ['SystemRoot'])
    env['PATH']=os.pathsep.join([str(windows/'System32'),str(windows)])
    test_driver = {}
    if args.software_gl:
        import assets

        mesa = assets.mesa(work/'test-assets')
        for name in ('opengl32.dll', 'libgallium_wgl.dll'):
            target = native/name
            with (mesa/name).open('rb') as source_dll, target.open('xb') as test_dll:
                shutil.copyfileobj(source_dll, test_dll)
            test_driver[target] = sha(target)
        env['LIBGL_ALWAYS_SOFTWARE'], env['GALLIUM_DRIVER'] = '1', 'llvmpipe'
    cmake=args.cmake or shutil.which('cmake.exe') or Path('C:/Program Files/Microsoft Visual Studio/2022/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe')
    commands=[]

    def run(name,command,cwd=work,expected_exit=0):
        command=[str(x) for x in command]
        commands.append({'name':name,'argv':command,'cwd':str(cwd),'expected_exit':expected_exit})
        with (report/(name+'.log')).open('wb') as log:
            result=subprocess.run(command,cwd=cwd,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=180)
        commands[-1]['exit_code'] = result.returncode
        (report/'commands.json').write_text(json.dumps(commands,indent=2)+'\n',encoding='utf8')
        if result.returncode != expected_exit:
            raise RuntimeError(name+' failed; retained '+str(report/(name+'.log')))
        print(name+': passed',flush=True)
        return report/(name+'.log')

    run('sdk-configure',[cmake,'-S',consumer,'-B',build,'-G','Visual Studio 17 2022','-A','x64',
        '-Dqupathxx_DIR='+str(sdk/'lib/cmake/qupathxx'),'-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF',
        '-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF'])
    run('sdk-build',[cmake,'--build',build,'--config','Release','--parallel','2','--','/nr:false'])
    buildlog=(report/'sdk-build.log').read_text(encoding='utf8',errors='replace')
    include_paths=[Path(x.strip()).resolve() for x in re.findall(r'including file:\s*([^\r\n]+)',buildlog)]
    cache=(build/'CMakeCache.txt').read_text(encoding='utf8')
    vs=re.search(r'^CMAKE_GENERATOR_INSTANCE:INTERNAL=(.+)$',cache,re.MULTILINE)
    if not vs or not vs[1].strip():raise ValueError('Missing Visual Studio generator instance')
    allowed=[sdk.resolve(),Path(vs[1].strip()).resolve(),Path('C:/Program Files (x86)/Windows Kits'),
             Path('C:/Program Files/Windows Kits')]
    if not include_paths or any(not any(p.is_relative_to(a) for a in allowed) for p in include_paths):
        raise ValueError('Consumer includes escape installed SDK/Windows toolchain')
    if 'LNK4098' in buildlog:raise ValueError('Consumer CRT link conflict')
    for forbidden in ['C:/Users/HEQ/Projects/qupathxx/build/ci','C:/Users/HEQ/Projects/qupathxx/build/deps']:
        if forbidden.casefold() in buildlog.replace('\\','/').casefold():
            raise ValueError('Consumer refers to original source/dependency cache')
    user=work/'user data';user.mkdir()
    results=user/'native results'
    run('sdk-use',[build/'Release/sdk_consumer.exe',results],cwd=windows/'System32')
    result=json.loads((results/'consumer.json').read_text())
    if result['source_sha256']!=source_id or not result['saved_replay']:
        raise ValueError('Installed header/library or saved identity differs')
    project=results/'saved.qpx';before_project=sha(project)
    batch=native/'qupathxx_batch.exe'
    common=['--image','1','--record',result['de_record']]
    run('cli-verify-de',[batch,'--verify-expression-differential',project,*common,'--work-bytes','67108864'])
    run('cli-export-de',[batch,'--export-expression-differential',project,user/'genes.csv',*common])
    run('cli-export-replicates',[batch,'--export-expression-differential',project,user/'replicates.csv',*common,'--replicates'])
    for name in ['genes.csv','replicates.csv']:
        if (user/name).read_bytes()!=(results/name).read_bytes():raise ValueError('CLI/SDK export differs: '+name)
    common=['--image','1','--record',result['pca_id'],'--work-bytes','67108864']
    run('cli-replay-pca',[batch,'--replay-expression-reduction',project,*common])
    run('cli-plot-pca',[batch,'--export-expression-reduction',project,user/'embedding.svg',*common,'--plot'])
    # Authored RGB fixture and independent expected crop; no external images.
    pixels=bytes(range(36));image=user/'authored.ppm'
    image.write_bytes(b'P6\n4 3\n255\n'+pixels)
    run('region-crop',[native/'qupathxx_region.exe',image,'1','1','0','2','1',user/'crop.pam'])
    output=(user/'crop.pam').read_bytes().split(b'ENDHDR\n',1)
    expected=b''.join(pixels[(4+x)*3:(4+x+1)*3]+b'\xff' for x in [1,2])
    if len(output)!=2 or output[1]!=expected:raise ValueError('Native region samples differ')
    if args.handoff_sha256:
        image=user/'samples.vti'
        image.write_text('''<VTKFile type="ImageData" version="1.0" byte_order="LittleEndian">
<ImageData WholeExtent="0 1 0 1 0 0" Origin="0 0 0" Spacing="1 1 1">
<Piece Extent="0 1 0 1 0 0"><PointData Scalars="Samples">
<DataArray type="UInt16" Name="Samples" format="ascii">1 257 4096 65535</DataArray>
</PointData></Piece></ImageData></VTKFile>''',encoding='utf8')
        raw=user/'samples.npy'
        manifest=work/'installed/providers/vti/reader-plugins.json'
        run('vti-raw',[native/'qupathxx_region.exe','--reader-plugins',manifest,'--reader','org.qupathxx.vti',
                       '--reader-options','{"point_array":"Samples"}','--raw',image,raw])
        check_raw_samples(raw, b''.join(v.to_bytes(2, 'little') for v in RAW_SAMPLES), 'VTI')
    supplemental = {}
    for role, check in [('envi', check_envi), ('dicom', check_dicom)]:
        if role in manifests:
            supplemental[role] = check(run, native, user/role, manifests[role])
    spatial = check_position_reexport(run, native, user, manifests['envi'], checks) if 'position_reexport' in checks else None
    real_exchange = check_real_matrix_exchange(run, native, user/'continuous exchange') if 'matrix_market_real_exchange' in checks else None
    verified_spatial = check_verified_spatial_source(run, native, user/'verified spatial source') if 'verified_spatial_imports' in checks else None
    ome_bit = check_ome_tiff_bit(run, native, user/'ome raster') if 'ome_tiff_bit' in checks else None
    ome_roi = check_ome_tiff_roi(run, native, user/'ome annotations', manifests['ome_roi']) if 'ome_tiff_roi' in checks else None
    two_bit = check_two_bit_labels(run, native, user/'two-bit labels') if 'tiff_two_bit_labels' in checks else None
    mask_replay = check_tiff_project_mask_replay(run, native, user/'TIFF mask and calibration') if 'tiff_project_mask_replay' in checks else None
    tiff_pyramid = check_tiff_pyramid_replay(run, native, user/'TIFF pyramid masks') if 'tiff_pyramid_replay' in checks else None
    dicom_review = check_dicom_project_review(run, native, user/'DICOM project review', manifests['dicom']) if 'dicom_project_review' in checks else None
    bigtiff = check_bigtiff_routes(run, build/'Release/native_tiff_route_probe.exe', user/'OME BigTIFF') if 'ome_bigtiff_routes' in checks else None
    run('gui-project-open',[native/'qupathxx_app.exe','--project',project,'--layout',user/'preferences.ini','--smoke'])
    if sha(project)!=before_project:raise ValueError('Read-only GUI/CLI changed saved project')
    for target, digest in test_driver.items():
        if sha(target) != digest:
            raise ValueError('Test-only graphics driver changed during use')
        target.unlink()
    if {str(p):sha(p) for p in (work/'installed').rglob('*') if p.is_file()} != installed:
        raise ValueError('Installed package changed during use')
    sentinel=native/'user scratch/research-notes.txt';sentinel.parent.mkdir()
    sentinel.write_text('Authored research notes must survive package removal.\n',encoding='utf8')
    protected={str(p):sha(p) for p in user.rglob('*') if p.is_file()}
    protected[str(sentinel)]=sha(sentinel)
    receipt={'state':'install_and_use_passed','scope':'Windows fresh per-user prefix; native only; no engine build',
        'source_sha256':source_id,'os':platform.platform(),'work':str(work),'native':str(native),'sdk':str(sdk),
        'installed_files':installed,'protected_user_files':protected,'consumer':result,
        'compiler_include_records':len(include_paths),'runtime_PATH':env['PATH'],
        'python_paths':'removed','engine_builds':0,'install_run_verified':True,'uninstall_verified':False}
    if test_driver:
        receipt['test_graphics_driver'] = {'backend': 'Mesa llvmpipe', 'files': {
            path.name: digest for path, digest in test_driver.items()}}
    if args.handoff_sha256:
        receipt['archive_handoff_sha256']=args.handoff_sha256.lower()
    if supplemental:
        receipt['supplemental_provider_replay'] = supplemental
    if spatial:
        receipt['spatial_position_reexport'] = spatial
    if real_exchange:
        receipt['matrix_market_real_exchange'] = real_exchange
    if verified_spatial:
        receipt['verified_spatial_imports'] = verified_spatial
    if ome_bit:
        receipt['ome_tiff_bit'] = ome_bit
    if ome_roi:
        receipt['ome_tiff_roi'] = ome_roi
    if two_bit:
        receipt['tiff_two_bit_labels'] = two_bit
    if mask_replay:
        receipt['tiff_project_mask_replay'] = mask_replay
    if tiff_pyramid:
        receipt['tiff_pyramid_replay'] = tiff_pyramid
    if dicom_review:
        receipt['dicom_project_review'] = dicom_review
    if bigtiff:
        receipt['ome_bigtiff_routes'] = bigtiff
    (report/'handoff.json').write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf8')
    print('Install/use passed; manifest-owned removal is still required.',flush=True)


if __name__=='__main__':main()
