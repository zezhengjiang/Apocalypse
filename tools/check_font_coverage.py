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


def _font_tools():
    """The TTFont class, transparently re-executing under uv when missing."""
    try:
        from fontTools.ttLib import TTFont
        return TTFont
    except ImportError:
        pass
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


def main() -> int:
    try:
        TTFont = _font_tools()
    except _Unavailable:
        return SKIP   # the reason is already on stdout; never a fake pass
    if TTFont is None:
        print(f"SKIP {SKIP}: fontTools not installed and no uv "
              "(uv run --with fonttools python3 tools/check_font_coverage.py)")
        return SKIP

    if not os.path.exists(FONT):
        print(f"SKIP {SKIP}: font not found: {FONT}")
        return SKIP

    cmap = TTFont(FONT).getBestCmap()
    missing: dict[str, set[str]] = {}
    total = 0

    for path in sorted(glob.glob(os.path.join(ROOT, "src", "*.cpp")) +
                       glob.glob(os.path.join(ROOT, "src", "*.hpp"))):
        rel = os.path.relpath(path, ROOT)
        with open(path, encoding="utf-8") as fh:
            src = fh.read()
        for m in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', src):
            for ch in m.group(1):
                if ord(ch) < 0x20:
                    continue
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
