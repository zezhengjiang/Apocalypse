#!/usr/bin/env python3
"""Pixel-compare two PNG frames (behaviour-equivalence evidence).

    python3 tools/png_diff.py a.png b.png

Exit codes: 0 = byte-identical, 1 = differs (stats printed), 2 = size
mismatch (comparing those proves nothing).

Statistics printed per comparison:
  * differing pixels / total (and %)
  * max per-channel delta
  * mean delta over the differing pixels

How to read it (this game's render paths behave differently ON PURPOSE):
  * APOC_NO_SHADER frames and menu frames are DETERMINISTIC — baseline vs
    refactor must be byte-identical (exit 0).
  * Shader-path frames carry the intentional animated grain
    (shaders/postfx.frag hash12 + fract(uTime), ±1.3/255), so even the
    SAME binary run twice differs: expect max delta <= 3/255 and
    mean-over-diff ~1.3. Always measure the baseline's own noise floor
    first (shoot the old binary twice) and require the comparison to sit
    INSIDE it.

Requires Pillow.
"""
import hashlib
import sys

try:
    from PIL import Image
except ImportError:
    print("SKIP: Pillow not installed (uv run --with pillow)")
    sys.exit(2)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    a_path, b_path = sys.argv[1], sys.argv[2]

    def sha(p: str) -> str:
        with open(p, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()

    if sha(a_path) == sha(b_path):
        print(f"BYTE-IDENTICAL (sha256 {sha(a_path)[:16]})  {a_path} == {b_path}")
        return 0

    a = Image.open(a_path).convert("RGBA")
    b = Image.open(b_path).convert("RGBA")
    if a.size != b.size:
        print(f"SIZE MISMATCH {a.size} vs {b.size} — not comparable")
        return 2

    pa, pb = a.tobytes(), b.tobytes()
    diff_px = max_delta = sum_delta = 0
    total = len(pa) // 4
    for i in range(0, len(pa), 4):
        d = max(abs(pa[i] - pb[i]), abs(pa[i + 1] - pb[i + 1]),
                abs(pa[i + 2] - pb[i + 2]), abs(pa[i + 3] - pb[i + 3]))
        if d:
            diff_px += 1
            max_delta = max(max_delta, d)
            sum_delta += d
    print(f"DIFF {a_path} vs {b_path}: differing px {diff_px}/{total} "
          f"({100.0 * diff_px / total:.4f}%), max delta {max_delta}/255, "
          f"mean-over-diff {sum_delta / max(diff_px, 1):.3f}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
