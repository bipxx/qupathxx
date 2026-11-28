"""Installed SDK layout contracts, including the observed manylinux lib64 case."""
import importlib.util
from pathlib import Path
import tarfile

import pytest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('qpx_opencv_sdk', ROOT/'tools/build_opencv_sdk.py')
sdk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sdk)


def config(folder, complete=True):
    folder.mkdir(parents=True,exist_ok=True)
    (folder/'OpenCVConfig.cmake').write_text('# fixture\n',encoding='utf-8')
    if complete:
        (folder/'OpenCVConfig-version.cmake').write_text('# fixture\n',encoding='utf-8')


@pytest.mark.parametrize('relative',['.','lib/cmake/opencv4','lib64/cmake/opencv4'])
def test_supported_installed_config_locations(tmp_path, relative):
    expected=tmp_path/relative
    config(expected)
    assert sdk.cmake_config_directory(tmp_path)==expected


@pytest.mark.parametrize('incomplete',[False,True])
def test_missing_or_incomplete_config_is_rejected(tmp_path, incomplete):
    if incomplete:
        config(tmp_path/'lib64/cmake/opencv4',complete=False)
    with pytest.raises(ValueError,match='exactly one complete'):
        sdk.cmake_config_directory(tmp_path)


def test_ambiguous_sdk_configs_are_rejected(tmp_path):
    config(tmp_path/'lib/cmake/opencv4')
    config(tmp_path/'lib64/cmake/opencv4')
    with pytest.raises(ValueError,match='exactly one complete'):
        sdk.cmake_config_directory(tmp_path)


@pytest.fixture
def opencv_utils(tmp_path):
    path = tmp_path/'cmake/OpenCVUtils.cmake'
    path.parent.mkdir()
    with tarfile.open(ROOT/'third_party/sources/opencv-build-sources.tar.xz') as archive:
        with archive.extractfile(f'opencv-{sdk.COMMIT}/cmake/OpenCVUtils.cmake') as member:
            path.write_bytes(member.read())
    return path


@pytest.mark.parametrize('newline', [b'\n', b'\r\n'], ids=['lf', 'crlf'])
def test_prepare_code_only_install_rules(tmp_path, opencv_utils, newline):
    if newline == b'\r\n':
        opencv_utils.write_bytes(opencv_utils.read_bytes().replace(b'\n', newline))

    sdk.prepare_code_only_install_rules(tmp_path)

    adapted = opencv_utils.read_bytes()
    normalized = adapted.replace(b'\r\n', b'\n')
    assert normalized.replace(b'\n', newline) == adapted
    assert (
        b'  if(UNIX AND EXISTS "${OpenCV_SOURCE_DIR}/platforms/scripts/valgrind.supp" '
        b'AND EXISTS "${OpenCV_SOURCE_DIR}/platforms/scripts/valgrind_3rdparty.supp")\n'
        b'    install(FILES "${OpenCV_SOURCE_DIR}/platforms/scripts/valgrind.supp"'
    ) in normalized
    assert (
        b'    if(EXISTS "${filepath}")\n'
        b'      install(\n'
        b'        FILES "${filepath}"\n'
        b'        DESTINATION "${OPENCV_LICENSES_INSTALL_PATH}"\n'
        b'        COMPONENT licenses\n'
        b'        RENAME "${library}-${name}"\n'
        b'      )\n'
        b'    endif()\n'
    ) in normalized

    sdk.prepare_code_only_install_rules(str(tmp_path))
    assert opencv_utils.read_bytes() == adapted


@pytest.mark.parametrize('marker', [
    b'/platforms/scripts/valgrind_3rdparty.supp',
    b'function(ocv_install_3rdparty_licenses library)',
])
def test_prepare_code_only_install_rules_rejects_changed_block(tmp_path, opencv_utils, marker):
    original = opencv_utils.read_bytes()
    assert marker in original
    modified = original.replace(marker, b'changed-marker', 1)
    opencv_utils.write_bytes(modified)

    with pytest.raises(RuntimeError, match='Unexpected OpenCV .* install rule'):
        sdk.prepare_code_only_install_rules(tmp_path)

    assert opencv_utils.read_bytes() == modified
