#!/usr/bin/env python3
"""Lint the Python half of this repo against tools/ruff.toml.

Usage:  python3 tools/lint_python.py   (from anywhere; ROOT is resolved)

Ruff is pulled on demand: if the local interpreter lacks it and `uv` is
installed the check re-runs itself under `uv run --with ruff`. This mirrors
tools/check_font_coverage.py deliberately — the two gates should be read the
same way.

Exit codes follow the same convention as every other gate here:
  0  = clean
  1  = real lint findings (gates the build)
  77 = SKIPPED — ruff could not be obtained, or uv exists but could not run.
       A check that did not run is NEVER reported as a pass. It is also
       never reported as a failure: a read-only ~/.cache/uv or an
       unreachable index says nothing about this repo's code.
"""
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repo root, whatever the CWD
TARGET = os.path.join(ROOT, "tools")      # ruff.toml lives beside the scripts
CONFIG = os.path.join(TARGET, "ruff.toml")
SKIP = 77  # CTest SKIP_RETURN_CODE (autotools' SKIP convention)


class _Unavailable(Exception):
    """ruff could not be obtained here — the check did not run."""


def _ruff_elsewhere() -> str | None:
    """A ruff binary outside PATH.

    Package managers keep tools in their own venvs, and uv keeps the
    environments it built for `uv run --with ruff` in a content-addressed
    cache. A machine can therefore HAVE ruff while `ruff` is not on PATH and
    uv itself is gone — which is exactly when the old code skipped a lint it
    could have run.
    """
    import glob
    patterns = [
        "~/.local/share/uv/tools/*/bin/ruff",
        "~/.local/share/pipx/venvs/*/bin/ruff",
        "~/.cargo/bin/ruff",
        "~/.cache/uv/archive-v0/*/bin/ruff",
    ]
    found = []
    for pattern in patterns:
        found.extend(glob.glob(os.path.expanduser(pattern)))
    # Newest first: uv's cache keeps several versions around.
    for cand in sorted(found, key=lambda p: os.path.getmtime(p), reverse=True):
        if os.access(cand, os.X_OK):
            return cand
    return None


def _ruff_cmd() -> list[str]:
    """The argv that runs `ruff check` on tools/, or raise _Unavailable."""
    if shutil.which("ruff"):
        return ["ruff"]
    other = _ruff_elsewhere()
    if other:
        print(f"ruff not on PATH → using {other}")
        return [other]
    if "--via-uv" in sys.argv[1:] or not shutil.which("uv"):
        raise _Unavailable
    # --python pins the interpreter so the child runs the SAME one; ruff
    # comes from --with. Same reasoning as check_font_coverage.py.
    cmd = ["uv", "run", "--with", "ruff", "--python", sys.executable,
           os.path.abspath(__file__), "--via-uv"]
    print("ruff missing → re-running under uv:", " ".join(cmd))
    rc = subprocess.call(cmd)
    # Pass through a real verdict (0 = clean, 1 = findings). Anything else
    # means uv never got ruff running; that is a skip, not a failed lint.
    if rc not in (0, 1, SKIP):
        print(f"SKIP {SKIP}: uv could not run ruff (uv exit {rc}) "
              "— the lint did not run, so it is neither a pass nor a failure")
        raise _Unavailable
    sys.exit(rc)


def main() -> int:
    if not os.path.exists(CONFIG):
        print(f"SKIP {SKIP}: no ruff config at {CONFIG}")
        return SKIP
    try:
        cmd = _ruff_cmd()
    except _Unavailable:
        print(f"SKIP {SKIP}: no ruff (PATH, uv/pipx venvs, uv cache) and no uv "
              "to fetch it — install the `ruff` package")
        return SKIP

    # noqa: S603 - argv is built here, not from user input
    return subprocess.call(cmd + ["check", TARGET, "--config", CONFIG])


if __name__ == "__main__":
    sys.exit(main())