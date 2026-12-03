#!/usr/bin/env python3
"""Audit UI string coverage against the bundled font.

Usage:  python3 tools/check_font_coverage.py   (from the repo root)

Scans every string literal in src/*.cpp and src/*.hpp and reports any
character the UI font has no glyph for (those render as tofu/empty boxes
in game — see fonts/ notes).

fontTools is pulled on demand: if the local interpreter lacks it and `uv`
is installed the check re-runs itself under `uv run --with fonttools`.
Exit codes: 0 = OK, 1 = missing glyph (gates CI), 77 = SKIPPED (no
fontTools and no uv — CTest's SKIP_RETURN_CODE, never a fake pass).
"""
import glob
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repo root, whatever the CWD
FONT = os.path.join(ROOT, "fonts", "NotoSansCJKsc-Regular.otf")
SKIP = 77  # CTest SKIP_RETURN_CODE (autotools' SKIP convention)


class _Unavailable(Exception):
    """fontTools could not be obtained here — the check did not run."""


def _other_interpreters():
    """Interpreters that commonly carry fontTools, besides sys.executable.

    Package managers install docs/CLI tools into their own venvs (uv tool,
    pipx), so a machine can have fontTools WITHOUT the interpreter running
    this script having it — and WITHOUT uv on PATH any more. Looking there is
    the difference between "the gate ran" and "the gate skipped while the
    dependency sat on disk".
    """
    import glob
    # Dedup by PATH, not realpath: a venv's `python3` is a SYMLINK to the same
    # base binary (so realpath is identical to sys.executable), but the venv
    # flag makes it see the venv's site-packages — which is where the module
    # is. Comparing real paths skipped exactly the interpreters we want.
    seen = {os.path.abspath(sys.executable)}
    patterns = [
        os.path.expanduser("~/.local/share/uv/tools/*/bin/python3"),
        os.path.expanduser("~/.local/share/pipx/venvs/*/bin/python3"),
        os.path.expanduser("~/.local/bin/python3*"),
    ]
    for pattern in patterns:
        for cand in sorted(glob.glob(pattern)):
            if os.path.abspath(cand) in seen or not os.access(cand, os.X_OK):
                continue
            seen.add(os.path.abspath(cand))
            yield cand


def _font_tools():
    """The TTFont class, re-executing under an interpreter that has it."""
    try:
        from fontTools.ttLib import TTFont
        return TTFont
    except ImportError:
        pass
    if "--via-python" not in sys.argv[1:]:
        for cand in _other_interpreters():
            try:
                probe = subprocess.call(
                    [cand, "-c", "import fontTools"],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            except OSError:
                continue  # a venv whose base interpreter is gone
            if probe == 0:
                print(f"fontTools lives in {cand} → re-running there")
                rc = subprocess.call([cand, os.path.abspath(__file__),
                                      "--via-python"])
                sys.exit(rc)   # the child owns the 0/1/77 verdict
    if "--via-uv" not in sys.argv[1:] and shutil.which("uv"):
        # --python pins the interpreter so the child runs the SAME one (uv's
        # default env is a different interpreter and would still lack the
        # module); fontTools comes from --with.
        cmd = ["uv", "run", "--with", "fonttools",
               "--python", sys.executable,
               os.path.abspath(__file__), "--via-uv"]
        print("fontTools missing → re-running under uv:", " ".join(cmd))
        rc = subprocess.call(cmd)   # child does the real check
        # Propagate only a verdict the child actually reached (0 = OK,
        # 1 = missing glyph, 77 = its own SKIP). Anything else means uv itself
        # never got the checker running — a read-only ~/.cache/uv, an
        # unreachable index, a lock it cannot take. Forwarding uv's exit code
        # verbatim would surface as a RED test for a check that never ran;
        # that is the fake-failure twin of the fake pass this script refuses
        # to fake, so it SKIPs instead.
        if rc not in (0, 1, SKIP):
            print(f"SKIP {SKIP}: uv could not run the checker (uv exit {rc}) "
                  "— the check did not run, so it is neither a pass nor a failure")
            raise _Unavailable
        sys.exit(rc)
    return None


def iter_ui_chars():
    """Yield (character, source file) for every char the UI can print.

    Single source of truth for "what text exists": this gate checks the
    bundled font has a glyph for each one, and tools/make_portable.py subsets
    the release font to exactly this set. One scanner, two consumers — a
    drift between them would ship a font that passes the gate but renders
    tofu in the package, which is precisely how the last in-repo subset
    failed (see fonts/README.md).

    String literals only: the game prints no text it did not compile in
    (district names, dialogue and toasts are all literals; the only runtime
    values are numbers, which the packager adds as printable ASCII).
    """
    for path in sorted(glob.glob(os.path.join(ROOT, "src", "*.cpp")) +
                       glob.glob(os.path.join(ROOT, "src", "*.hpp"))):
        rel = os.path.relpath(path, ROOT)
        with open(path, encoding="utf-8") as fh:
            src = fh.read()
        for m in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', src):
            for ch in m.group(1):
                if ord(ch) < 0x20:
                    continue
                yield ch, rel


def main() -> int:
    try:
        TTFont = _font_tools()
    except _Unavailable:
        return SKIP   # the reason is already on stdout; never a fake pass
    if TTFont is None:
        print(f"SKIP {SKIP}: fontTools not installed (looked in PATH, uv tool and "
              "pipx venvs) and no uv — install python-fonttools or uv")
        return SKIP

    if not os.path.exists(FONT):
        print(f"SKIP {SKIP}: font not found: {FONT}")
        return SKIP

    cmap = TTFont(FONT).getBestCmap()
    missing: dict[str, set[str]] = {}
    total = 0

    for ch, rel in iter_ui_chars():
        total += 1
        if ord(ch) not in cmap:
            missing.setdefault(ch, set()).add(rel)

    print(f"font glyphs: {len(cmap)}   UI chars checked: {total}")
    if not missing:
        print("OK: all UI characters present")
        return 0

    print(f"MISSING ({len(missing)}):")
    for ch in sorted(missing, key=ord):
        where = ", ".join(sorted(missing[ch]))
        print(f"  U+{ord(ch):04X} {ch!r}  <- {where}")
    print("\nThose characters will render as empty boxes. "
          "Regenerate the font (see fonts/README) or avoid them.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
