#!/usr/bin/env python3
"""Audit UI string coverage against the bundled font.

Usage:  python3 tools/check_font_coverage.py   (from the repo root)

Scans every string literal in src/*.cpp and src/*.hpp and reports any
character the UI font has no glyph for (those render as tofu/empty boxes
in game — see fonts/ notes).

Requires fontTools:  uv tool install fonttools   (or any python with it)
Exits 1 if any glyph is missing, so it can gate CI.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repo root, whatever the CWD
FONT = os.path.join(ROOT, "fonts", "NotoSansCJKsc-Regular.otf")


def main() -> int:
    try:
        from fontTools.ttLib import TTFont
    except ImportError:
        print("SKIP: fontTools not installed (uv tool install fonttools)")
        return 0

    if not os.path.exists(FONT):
        print(f"SKIP: font not found: {FONT}")
        return 0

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
