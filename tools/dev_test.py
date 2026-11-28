#!/usr/bin/env python3
"""Developer build/test runner for qupathxx (stdlib only, Python 3.11+).

Subcommands: build, gui-fast, gui-live, ctest, bench. See docs/build-and-test.md.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
DEFAULT_BUILD_DIR = REPO / "build" / "native-format-closeout" / "validation-packet" / "configure-root-02"
GUI_TARGETS = [
    "qupathxx_gui_i18n_tests",
    "qupathxx_gui_shell_tests",
    "qupathxx_app",
    "qupathxx_gui_design_tests",
    "qupathxx_gui_organization_tests",
]
EXE = ".exe" if os.name == "nt" else ""
LIVE_TIMEOUT = 600


def venv_tool(name: str) -> str:
    """Return the repo .venv tool path, falling back to PATH, then the bare name."""
    candidates = [
        REPO / ".venv" / "Lib" / "site-packages" / "cmake" / "data" / "bin" / f"{name}{EXE}",
        REPO / ".venv" / "Scripts" / f"{name}{EXE}",
        REPO / ".venv" / "bin" / name,
    ]
    for c in candidates:
        if c.is_file():
            return str(c)
    w = shutil.which(f"{name}{EXE}") or shutil.which(name)
    return str(Path(w).resolve()) if w else name


def read_cache(build_dir: Path, key: str) -> str:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return ""
    pat = re.compile(rf"^{re.escape(key)}(?::\w+)?=(.*)$")
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        m = pat.match(line)
        if m:
            return m.group(1).strip()
    return ""


def check_config_mismatch(build_dir: Path, config: str) -> None:
    gen = read_cache(build_dir, "CMAKE_GENERATOR")
    config_types = read_cache(build_dir, "CMAKE_CONFIGURATION_TYPES")
    if "Visual Studio" not in gen and not config_types:
        cached_type = read_cache(build_dir, "CMAKE_BUILD_TYPE")
        if cached_type and config.lower() != cached_type.lower():
            print(
                f"note: single-config generator '{gen}' is configured for '{cached_type}', "
                f"--config '{config}' may not affect compilation.",
                file=sys.stderr,
            )


def run(cmd: list[str], *, env: dict | None = None, cwd: Path | None = None,
        timeout: float | None = None, capture: bool = False) -> subprocess.CompletedProcess:
    """Run argv list (never shell=True, so Windows quoting is handled by subprocess)."""
    print(f"$ {subprocess.list2cmdline(cmd)}", flush=True)
    try:
        return subprocess.run(
            cmd, env=env, cwd=cwd, timeout=timeout, check=False,
            capture_output=capture, text=capture, encoding="utf-8" if capture else None,
            errors="replace" if capture else None)
    except subprocess.TimeoutExpired as e:
        print(f"TIMEOUT after {timeout}s: {cmd[0]}", file=sys.stderr)
        return subprocess.CompletedProcess(cmd, 124, e.stdout or "", e.stderr or "")
    except OSError as e:
        print(f"cannot run {cmd[0]}: {e}", file=sys.stderr)
        return subprocess.CompletedProcess(cmd, 127, "", str(e))


def build_cmd(build_dir: Path, config: str, targets: list[str], jobs: int) -> list[str]:
    cmd = [venv_tool("cmake"), "--build", str(build_dir), "--config", config,
           "--parallel", str(jobs)]
    if targets:
        cmd += ["--target", *targets]
    gen = read_cache(build_dir, "CMAKE_GENERATOR")
    if "Visual Studio" in gen:
        cmd += ["--", f"/m:{jobs}", "/v:minimal"]
    return cmd


def do_build(build_dir: Path, config: str, targets: list[str], jobs: int) -> int:
    if not (build_dir / "CMakeCache.txt").is_file():
        print(f"error: {build_dir} is not a configured build directory", file=sys.stderr)
        return 2
    check_config_mismatch(build_dir, config)
    return run(build_cmd(build_dir, config, targets, jobs)).returncode


def exe_path(build_dir: Path, config: str, name: str) -> str:
    """Resolve executable path, checking multi-config <config> dir then root."""
    target = f"{name}{EXE}"
    cfg_path = build_dir / config / target
    if cfg_path.is_file():
        return str(cfg_path)
    root_path = build_dir / target
    if root_path.is_file():
        return str(root_path)
    # Default to config dir if present, else build root
    return str(cfg_path if (build_dir / config).is_dir() else root_path)


def contract_tests() -> list[str]:
    test_dir = REPO / "tests"
    files = sorted(str(p) for p in test_dir.glob("test_gui_*_contract.py"))
    ui_rules = test_dir / "test_gui_ui_rules.py"
    if ui_rules.is_file():
        files.append(str(ui_rules))
    return files


def pytest_cmd() -> list[str]:
    pytest_bin = venv_tool("pytest")
    return [pytest_bin, "-q", *contract_tests()]


def remove_stray_ini(allowed_existing: bool = False) -> None:
    p = REPO / "imgui.ini"
    if p.exists() and not allowed_existing:
        try:
            p.unlink()
            print("removed stray repo imgui.ini")
        except OSError as e:
            print(f"warning: cannot remove {p}: {e}", file=sys.stderr)


@contextmanager
def isolated_dir(prefix: str):
    d = Path(tempfile.mkdtemp(prefix=prefix))
    had_repo_ini = (REPO / "imgui.ini").exists()
    try:
        yield d
    finally:
        for _ in range(5):
            shutil.rmtree(d, ignore_errors=True)
            if not d.exists():
                break
            time.sleep(0.2)
        if d.exists():
            print(f"warning: failed to fully remove temp dir {d}", file=sys.stderr)
        remove_stray_ini(allowed_existing=had_repo_ini)


class Steps:
    def __init__(self) -> None:
        self.rows: list[tuple[str, float, int]] = []

    def run(self, name: str, fn) -> int:
        print(f"\n=== {name} ===", flush=True)
        t = time.perf_counter()
        try:
            rc = fn()
        except Exception as e:
            print(f"{name}: exception {e!r}", file=sys.stderr)
            rc = 1
        self.rows.append((name, time.perf_counter() - t, rc))
        return rc

    def summary(self) -> int:
        print("\n=== summary ===")
        first_fail = 0
        for n, s, rc in self.rows:
            print(f"{'PASS' if rc == 0 else 'FAIL':4}  {s:8.2f}s  {n}")
            if rc != 0 and first_fail == 0:
                first_fail = rc
        print(f"      {sum(s for _, s, _ in self.rows):8.2f}s  total")
        return first_fail


def organization_headless(exe: str) -> int:
    with isolated_dir("qpx-org-") as tmp:
        env = {k: v for k, v in os.environ.items() if k != "QUPATHXX_TEST_GUI"}
        r = run([exe], env=env, cwd=tmp, timeout=LIVE_TIMEOUT, capture=True)
        out = (r.stdout or "") + (r.stderr or "")
        sys.stdout.write(out)
        bad = [l for l in out.splitlines() if "Dock host" in l or "imgui-error" in l]
        if bad:
            print(f"FAIL: {len(bad)} Dock host/imgui-error line(s):", file=sys.stderr)
            for l in bad[:10]:
                print("  " + l, file=sys.stderr)
            return 1
        return r.returncode


def cmd_build(a) -> int:
    return do_build(a.build_dir, a.config, a.targets, a.jobs)


def cmd_gui_fast(a) -> int:
    steps = Steps()
    if not a.no_build:
        if steps.run("build", lambda: do_build(a.build_dir, a.config, GUI_TARGETS, a.jobs)):
            return steps.summary()
    steps.run("pytest gui contracts", lambda: run(pytest_cmd(), cwd=REPO).returncode)
    steps.run("gui_design_tests", lambda: run([exe_path(a.build_dir, a.config, "qupathxx_gui_design_tests")], timeout=LIVE_TIMEOUT).returncode)
    steps.run("gui_i18n_tests", lambda: run([exe_path(a.build_dir, a.config, "qupathxx_gui_i18n_tests")], timeout=LIVE_TIMEOUT).returncode)
    steps.run("app --smoke", lambda: run([exe_path(a.build_dir, a.config, "qupathxx_app"), "--smoke"], timeout=LIVE_TIMEOUT).returncode)
    steps.run("gui_organization_tests (headless)", lambda: organization_headless(exe_path(a.build_dir, a.config, "qupathxx_gui_organization_tests")))
    remove_stray_ini()
    return steps.summary()


def cmd_gui_live(a) -> int:
    steps = Steps()
    if not a.no_build:
        if steps.run("build", lambda: do_build(a.build_dir, a.config, GUI_TARGETS, a.jobs)):
            return steps.summary()
    env = {**os.environ, "QUPATHXX_TEST_GUI": "1"}
    org = exe_path(a.build_dir, a.config, "qupathxx_gui_organization_tests")
    shell = exe_path(a.build_dir, a.config, "qupathxx_gui_shell_tests")
    jobs: list[tuple[str, list[str], bool]] = [
        ("header-grouping", [org], True),
        ("jobs-progress", [org], True),
    ]
    if a.reasons_help:
        jobs.append(("reasons-help", [org], True))
    jobs.append(("gui_shell_tests", [shell], False))
    for name, base_cmd, pass_dir in jobs:
        def go(name=name, base_cmd=base_cmd, pass_dir=pass_dir):
            with isolated_dir("qpx-live-") as tmp:
                cmd = [*base_cmd, str(tmp), f"--{name}"] if pass_dir else [*base_cmd, str(tmp)]
                return run(cmd, env=env, cwd=tmp, timeout=LIVE_TIMEOUT).returncode
        steps.run(name, go)
    remove_stray_ini()
    return steps.summary()


def cmd_ctest(a) -> int:
    cmd = [venv_tool("ctest"), "--test-dir", str(a.build_dir), "-C", a.config,
           "--output-on-failure", "--parallel", str(a.jobs), "--no-tests=error"]
    if a.label:
        cmd += ["-L", a.label]
    return run(cmd).returncode


def cmd_bench(a) -> int:
    steps = Steps()
    steps.run("no-op build", lambda: do_build(a.build_dir, a.config, a.targets, a.jobs))
    steps.run("pytest gui contracts", lambda: run(pytest_cmd(), cwd=REPO).returncode)
    if a.touch_rcss:
        rcss = sorted((REPO / "assets" / "ui").rglob("*.rcss")) if (REPO / "assets" / "ui").is_dir() else []
        if not rcss:
            print("no .rcss files under assets/ui/; skipping --touch-rcss")
        else:
            f = rcss[0]
            st = f.stat()
            try:
                os.utime(f)  # touch
                steps.run(f"build after touching {f.name}",
                          lambda: do_build(a.build_dir, a.config, a.targets, a.jobs))
            finally:
                os.utime(f, ns=(st.st_atime_ns, st.st_mtime_ns))  # restore timestamp
            print("(check the build log above: 'CMake is re-running' must not appear)")
    return steps.summary()


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)

    def common(sp, targets=False):
        sp.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD_DIR)
        sp.add_argument("--config", default="Release")
        sp.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
        if targets:
            sp.add_argument("--targets", nargs="*", default=[])

    sp = sub.add_parser("build", help="cmake --build with parallelism"); common(sp, True); sp.set_defaults(fn=cmd_build)
    sp = sub.add_parser("gui-fast", help="headless GUI checks + timings"); common(sp); sp.add_argument("--no-build", action="store_true"); sp.set_defaults(fn=cmd_gui_fast)
    sp = sub.add_parser("gui-live", help="live GUI checks in temp dirs"); common(sp); sp.add_argument("--no-build", action="store_true"); sp.add_argument("--reasons-help", action="store_true"); sp.set_defaults(fn=cmd_gui_live)
    sp = sub.add_parser("ctest", help="run ctest"); common(sp); sp.add_argument("--label", default=None); sp.set_defaults(fn=cmd_ctest)
    sp = sub.add_parser("bench", help="time no-op build and GUI contracts"); common(sp, True); sp.add_argument("--touch-rcss", action="store_true"); sp.set_defaults(fn=cmd_bench)

    a = p.parse_args(argv)
    a.build_dir = a.build_dir.resolve()
    a.jobs = max(1, a.jobs)
    try:
        return a.fn(a)
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
