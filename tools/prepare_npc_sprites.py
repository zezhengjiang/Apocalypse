#!/usr/bin/env python3
"""Turn the raw AI character art into game sprites.

The source files (1536x2304, RGB, opaque WHITE background, figure not
touching the canvas bottom) are not directly usable: the game needs RGBA
sprites on the PLAYER's canvas (190x307, the same size as
models/player/face_*.png) with the feet ON the bottom edge, so one anchor and
one scale serve both.

What this does, per file, deterministically:
  1. flood-fill the near-white background from the four corners
     (ImageDraw.floodfill, threshold 24 — safe because the palest garment in
     this set is ~(216, 210, 196), well below white),
  2. key the filled colour out to alpha 0,
  3. crop to the remaining content,
  4. scale UNIFORMLY to fit 190x307 (never stretch),
  5. centre horizontally and sit the content's bottom edge on the canvas
     bottom.

Run from anywhere; ROOT is resolved from this file's location.

    python3 tools/prepare_npc_sprites.py            # writes models/npc/*.png
    python3 tools/prepare_npc_sprites.py --src DIR  # read originals elsewhere
"""
import os
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "models", "npc")
CANVAS = (190, 307)          # the player's sprite size (models/player/face_*.png)
KEY = (255, 0, 255)          # flood-fill marker; removed to alpha 0 afterwards
THRESH = 24                  # near-white tolerance (see the docstring)
NAMES = ["settler", "trader", "medic", "guard", "librarian"]


def strip_white(im: Image.Image) -> Image.Image:
    """Flood the white background from every corner, then key it out."""
    rgb = im.convert("RGB")
    w, h = rgb.size
    for corner in [(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)]:
        try:
            ImageDraw.floodfill(rgb, corner, KEY, thresh=THRESH)
        except Exception:  # a corner that is not white: nothing to fill
            pass
    out = rgb.convert("RGBA")
    px = out.load()
    for y in range(h):
        for x in range(w):
            if px[x, y][:3] == KEY:
                px[x, y] = (0, 0, 0, 0)
    return out


def fit(im: Image.Image) -> Image.Image:
    """Crop to content, scale uniformly into CANVAS, feet on the bottom edge."""
    bbox = im.getbbox()
    if bbox is None:
        return Image.new("RGBA", CANVAS, (0, 0, 0, 0))
    content = im.crop(bbox)
    cw, ch = content.size
    scale = min(CANVAS[0] / cw, CANVAS[1] / ch)
    nw, nh = max(1, round(cw * scale)), max(1, round(ch * scale))
    content = content.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new("RGBA", CANVAS, (0, 0, 0, 0))
    canvas.paste(content, ((CANVAS[0] - nw) // 2, CANVAS[1] - nh))
    return canvas


def main() -> int:
    src = ROOT
    if "--src" in sys.argv[1:]:
        src = sys.argv[sys.argv.index("--src") + 1]
    os.makedirs(OUT_DIR, exist_ok=True)
    made = 0
    for name in NAMES:
        path = os.path.join(src, name + ".png")
        if not os.path.exists(path):
            print(f"Skip {name}: {path} not found")
            continue
        with Image.open(path) as raw:
            sprite = fit(strip_white(raw))
        dst = os.path.join(OUT_DIR, name + ".png")
        sprite.save(dst, optimize=True)
        # Evidence line: alpha coverage proves the strip worked, and the
        # bbox bottom proves the feet reached the canvas edge.
        bb = sprite.getbbox()
        opaque = sum(1 for p in sprite.getdata() if p[3] > 8)
        print(f"{name:10s} -> {dst}  bbox={bb}  "
              f"opaque={100.0 * opaque / (CANVAS[0] * CANVAS[1]):.1f}%")
        made += 1
    print(f"Done: {made} sprite(s).")
    return 0 if made else 1


if __name__ == "__main__":
    sys.exit(main())
