#!/usr/bin/env python3
"""Generate placeholder PNG icons for the items WITHOUT real art yet.

Writes to models/things/<TypeName>.png — the exact names kItemTexNames[]
loads in game_assets.cpp (Bread/CannedFood/Water/Medkit already have real
art and are NOT touched: this script skips any file that exists).

Covers every type added by the items batch (step B materials now, step C
weapons and step D craftables later), so one run pre-arms the whole tree:
  Cloth, Plank, MetalParts, Alcohol        (step B — materials)
  Bat, IronPipe, Knife                     (step C — weapons)
  Bandage, Torch                           (step D — craftables)

Never overwrites unless --force: the shipped originals (once real art
lands) are curated, exactly like generate_placeholders.py (project fix ①).
Pure stdlib (struct/zlib) — no Pillow.

    python3 tools/generate_item_placeholders.py            # fill the gaps
    python3 tools/generate_item_placeholders.py --force    # replace all 9
"""
import os
import struct
import sys
import zlib

# Repo root, so the script works from any CWD (same anchoring as the
# other tools/*.py scripts).
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "models", "things")

# name → (fill RGB, accent RGB) — matches items.cpp's ItemDef colours closely
# enough that placeholder-on-floor and placeholder-in-hotbar read the same.
ICONS = {
    "Cloth":      ((206, 200, 178), (150, 144, 124)),
    "Plank":      ((166, 124,  70), (120,  86,  44)),
    "MetalParts": ((146, 152, 162), (102, 108, 120)),
    "Alcohol":    ((214, 216, 232), (150, 156, 200)),
    "Bat":        ((150, 112,  64), (104,  76,  40)),
    "IronPipe":   ((130, 136, 146), ( 84,  90, 102)),
    "Knife":      ((176, 182, 192), (110, 116, 128)),
    "Bandage":    ((236, 232, 222), (200,  96,  88)),
    "Torch":      ((122,  86,  52), (240, 170,  60)),
    "Herb":       ((110, 176,  96), ( 74, 128,  66)),
    "Poultice":   ((168, 214, 150), (200, 228, 196)),
}

SIZE = 32


def create_png(width, height, pixels):
    def chunk(ctype, data):
        c = ctype + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xffffffff)

    raw = b""
    for y in range(height):
        raw += b"\x00" + bytes(
            v for x in range(width) for v in pixels[y * width + x])
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) +
            chunk(b"IEND", b""))


def draw_icon(name, fill, accent):
    px = [(0, 0, 0, 0)] * (SIZE * SIZE)

    def put(x, y, rgb, a=255):
        if 0 <= x < SIZE and 0 <= y < SIZE:
            px[y * SIZE + x] = (rgb[0], rgb[1], rgb[2], a)

    def rect(x0, y0, x1, y1, rgb):
        for y in range(y0, y1):
            for x in range(x0, x1):
                put(x, y, rgb)

    def outline(x0, y0, x1, y1, rgb):
        for x in range(x0, x1):
            put(x, y0, rgb); put(x, y1 - 1, rgb)
        for y in range(y0, y1):
            put(x0, y, rgb); put(x1 - 1, y, rgb)

    # One shared readable silhouette per category, tinted per item —
    # recognisable at the 26 px floor box and the 44 px hotbar slot.
    if name in ("Cloth", "Bandage"):            # folded square + band line
        rect(7, 8, 25, 24, fill); outline(7, 8, 25, 24, accent)
        for i in range(6):
            rect(7, 14 + i, 25, 15 + i, accent) if i < 3 else None
        rect(12, 9, 20, 23, accent)
    elif name == "Plank":                       # plank + two nail holes
        rect(5, 12, 27, 20, fill); outline(5, 12, 27, 20, accent)
        put(9, 15, accent); put(9, 16, accent)
        put(22, 15, accent); put(22, 16, accent)
    elif name in ("MetalParts", "IronPipe"):    # gear-ish block + notch
        rect(8, 8, 24, 24, fill); outline(8, 8, 24, 24, accent)
        rect(13, 4, 19, 8, accent)   # top lug
        rect(13, 24, 19, 28, accent) # bottom lug
        put(16, 16, accent)
    elif name == "Alcohol":                     # bottle silhouette
        rect(13, 5, 19, 10, accent)   # neck
        rect(10, 10, 22, 26, fill); outline(10, 10, 22, 26, accent)
        rect(11, 15, 21, 18, accent)  # label band
    elif name == "Bat":                         # tapered bat
        rect(6, 14, 26, 18, fill); outline(6, 14, 26, 18, accent)
        rect(4, 13, 8, 19, accent)    # handle
    elif name == "Knife":                       # blade + handle
        rect(8, 14, 24, 18, fill)
        for x in range(8, 24):
            put(x, 13, accent)          # spine
        rect(3, 13, 8, 19, accent)     # handle
    elif name == "Torch":                       # shaft + flame tip
        rect(14, 12, 18, 27, fill)
        rect(12, 4, 20, 12, accent)     # flame block
        rect(14, 2, 18, 4, accent)
    else:                                       # generic block (future types)
        rect(6, 6, 26, 26, fill); outline(6, 6, 26, 26, accent)
    return px


def main() -> int:
    force = "--force" in sys.argv[1:]
    os.makedirs(OUT_DIR, exist_ok=True)
    created = skipped = 0
    for name, (fill, accent) in ICONS.items():
        path = os.path.join(OUT_DIR, name + ".png")
        if os.path.exists(path) and not force:
            skipped += 1
            print(f"Skipped {path} (exists — pass --force to overwrite)")
            continue
        with open(path, "wb") as f:
            f.write(create_png(SIZE, SIZE, draw_icon(name, fill, accent)))
        created += 1
        print(f"Created {path}")
    print(f"Done! {created} icon(s) generated, {skipped} kept.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
