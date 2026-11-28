# Build and test quick reference

## CMake presets

`CMakePresets.json` defines configure presets `dev-vs-gui` (Visual Studio 17 2022),
`dev-ninja-gui` and `dev-core-fast`, all with `QUPATHXX_BUILD_PYTHON=OFF`, plus test
presets `fast`, `gui-fast` and `core`. List them with `cmake --list-presets`, then
`cmake --preset dev-vs-gui`, `cmake --build --preset ...`, `ctest --preset gui-fast`.

## Build options

| Option | Default | Effect |
| --- | --- | --- |
| `QUPATHXX_USE_PCH` | ON | Precompiled headers for `qupathxx_core`, `qupathxx_gui` and GUI tests. `/fp:strict` sources (`imagej_gaussian.cpp`, `rgb_nominal.cpp`) and third-party ImGui sources skip the PCH. |
| `QUPATHXX_MSVC_MP` | ON | `/MP` per-file parallel compile with Visual Studio generators. |

Editing `.cpp`/`.hpp`/`.rcss` must not trigger "CMake is re-running"; the build manifest
is regenerated at build time with copy-if-different.

## CTest labels

`core`, `gui`, `gui-fast`, `format`, `project`, `omero`. Example:
`python tools/dev_test.py ctest --label gui-fast`.

## `tools/dev_test.py`

Stdlib-only Python 3.11+. Defaults: build dir
`build/native-format-closeout/validation-packet/configure-root-02`, config `Release`,
jobs = CPU count. Uses the `.venv` cmake/ctest when present, else PATH. MSBuild gets
`-- /m /v:minimal` automatically (detected from `CMakeCache.txt`).

| Command | What it does |
| --- | --- |
| `build [--targets ...]` | `cmake --build` with `--parallel`. |
| `gui-fast [--no-build]` | Builds the 5 GUI targets, runs GUI contract pytest, design/i18n tests, `qupathxx_app --smoke`, headless organization tests (fails on `Dock host`/`imgui-error` lines); prints per-step timings. |
| `gui-live [--no-build] [--reasons-help]` | Sets `QUPATHXX_TEST_GUI=1`; runs `--header-grouping`, `--jobs-progress`, shell tests in fresh `%TEMP%` dirs, always removed, plus any stray `imgui.ini`. |
| `ctest [--label L]` | `ctest --test-dir ... -C ... --output-on-failure --parallel`. |
| `bench [--touch-rcss]` | Times a no-op build and the GUI contract tests; `--touch-rcss` touches one `.rcss`, rebuilds, then restores its timestamp. |

Exit code is non-zero if any step fails (124 timeout, 127 missing executable).
