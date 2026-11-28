#!/usr/bin/env python3
"""Generate placeholder PNG icons for the items WITHOUT real art yet.

Writes to models/things/<TypeName>.png — the exact names kItemTexNames[]
loads in game_assets.cpp (Bread/CannedFood/Water/Medkit already have real
art and are NOT touched: this script skips any file that exists).

Covers every type added by the items batch (step B materials, step C
weapons, step D craftables, plus the herb line):
  Cloth, Plank, MetalParts, Alcohol        (step B — materials)
  Bat, IronPipe, Knife                     (step C — weapons)
  Bandage, Torch                           (step D — craftables)
  Herb, Poultice                           (content batch)

Never overwrites unless --force: the shipped originals (once real art
lands) are curated, exactly like generate_placeholders.py (project fix ①).
Pure stdlib (struct/zlib) — no Pillow.

    python3 tools/generate_item_placeholders.py            # fill the gaps
    python3 tools/generate_item_placeholders.py --force    # replace all 11

WHY 128x128 (4x the 32 px draw size) — this used to author 32x32, which was
exactly the hotbar's inner box (SIZE 44 - PAD 6*2 = 32), so it looked correct
at the default window and was still the wrong choice: the sprite is drawn at
32 LOGICAL px, and the game can now run with a framebuffer larger than
800x800 (APOC_WIN_SCALE / fullscreen), where those 32 texels are magnified to
64+ device pixels while the player art (190x308 source) stays sharp. Authoring
at 4x keeps the icons sampled from real detail at every supported scale —
4x is the top of the glyph-density range, so it is the useful ceiling.

Shapes are drawn from signed distance fields and rasterised with a 1 px
analytic coverage ramp (anti-aliased) instead of whole-pixel rectangle fills,
and each icon gets a grown outline pass, a vertical fill gradient and a small
top-left highlight. Deterministic: same input, byte-identical output.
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
    # Content batch 2 — colours mirror the kItemDefs rows in items.cpp, so the
    # floor colour square, the hotbar icon and the fallback all read the same.
    "Rope":       ((196, 174, 124), (150, 128,  84)),
    "Spear":      ((170, 148, 108), (110,  92,  62)),
    "Antiseptic": ((120, 200, 190), ( 70, 150, 140)),
    "BearTrap":   ((120, 116, 112), (168, 166, 160)),
    "Campfire":   ((240, 170,  60), (168,  92,  40)),
    "Molotov":    ((226, 121,  58), (150,  64,  30)),
    "Rattle":     ((222, 184,  92), (150, 112,  48)),
    # The librarian's promise — the salvaged hardcover, traded for bread.
    "Book":       ((108,  96, 156), ( 74,  64, 116)),
}

SIZE = 128          # authored 4x the 32 px draw size (see the module docstring)
GRID = 32.0         # shape coordinates below are written on a 32-unit grid
K = SIZE / GRID     # grid → pixel scale


# ── signed distance fields (pixel units; negative = inside) ──────────────
def sd_round_box(px, py, cx, cy, hw, hh, r):
    qx = abs(px - cx) - (hw - r)
    qy = abs(py - cy) - (hh - r)
    ax = max(qx, 0.0)
    ay = max(qy, 0.0)
    return (ax * ax + ay * ay) ** 0.5 + min(max(qx, qy), 0.0) - r


def sd_circle(px, py, cx, cy, r):
    return ((px - cx) ** 2 + (py - cy) ** 2) ** 0.5 - r


def sd_capsule(px, py, ax, ay, bx, by, r):
    """Distance to the segment a→b, inflated by r (a stadium)."""
    vx, vy = bx - ax, by - ay
    wx, wy = px - ax, py - ay
    vv = vx * vx + vy * vy
    t = 0.0 if vv <= 0.0 else max(0.0, min(1.0, (wx * vx + wy * vy) / vv))
    dx, dy = wx - vx * t, wy - vy * t
    return (dx * dx + dy * dy) ** 0.5 - r


def sd_ellipse(px, py, cx, cy, rx, ry):
    """Cheap ellipse: scale to a unit circle, then back out to pixels.

    Exact enough for icon work (the error is <0.5 px inside), and it keeps
    this file free of the iterative closest-point solve a true ellipse SDF
    needs.
    """
    nx = (px - cx) / rx
    ny = (py - cy) / ry
    d = (nx * nx + ny * ny) ** 0.5
    return (d - 1.0) * min(rx, ry)


def coverage(d):
    """1 px analytic anti-aliasing ramp from a signed distance."""
    return min(1.0, max(0.0, 0.5 - d))


# ── tiny float RGBA canvas (premultiplied-free, straight alpha) ──────────
def blank():
    return [[0.0, 0.0, 0.0, 0.0] for _ in range(SIZE * SIZE)]


def paint(canvas, sdf, rgb, strength=1.0, clip=None):
    """Composite `sdf` in `rgb` over the canvas with AA coverage.

    `clip` (another SDF) masks the pass to an existing shape. Detail strokes
    like grain lines and wraps are unbounded by nature — without a clip they
    run edge to edge and CLIP against the icon border, which the verifier
    catches as opaque border pixels.
    """
    r, g, b = float(rgb[0]), float(rgb[1]), float(rgb[2])
    for idx in range(SIZE * SIZE):
        x = (idx % SIZE) + 0.5
        y = (idx // SIZE) + 0.5
        a = coverage(sdf(x, y)) * strength
        if a <= 0.0:
            continue
        if clip is not None:
            a *= coverage(clip(x, y))
            if a <= 0.0:
                continue
        dst = canvas[idx]
        out_a = a + dst[3] * (1.0 - a)
        if out_a <= 0.0:
            continue
        for i, src in enumerate((r, g, b)):
            dst[i] = (src * a + dst[i] * dst[3] * (1.0 - a)) / out_a
        dst[3] = out_a


def shade(canvas, top=1.10, bottom=0.86):
    """Vertical fill gradient: lit from the top, like every other asset here."""
    for idx in range(SIZE * SIZE):
        px = canvas[idx]
        if px[3] <= 0.0:
            continue
        y = (idx // SIZE) / float(SIZE - 1)
        f = top + (bottom - top) * y
        px[0] = min(255.0, px[0] * f)
        px[1] = min(255.0, px[1] * f)
        px[2] = min(255.0, px[2] * f)


def to_rgba(canvas):
    out = bytearray(SIZE * SIZE * 4)
    for idx, px in enumerate(canvas):
        o = idx * 4
        out[o] = int(round(min(255.0, px[0])))
        out[o + 1] = int(round(min(255.0, px[1])))
        out[o + 2] = int(round(min(255.0, px[2])))
        out[o + 3] = int(round(max(0.0, min(1.0, px[3])) * 255.0))
    return out


# ── the icons ───────────────────────────────────────────────────────────
def draw_icon(name, fill, accent):
    """Build one icon as an ordered list of paint passes over a float canvas."""
    c = blank()

    def body(sdf):
        """Rounded body with a grown accent rim; returns the FILL sdf so the
        detail passes can be clipped to it."""
        paint(c, sdf, accent, 1.0)
        inner = lambda x, y: sdf(x, y) + 1.6 * K
        paint(c, inner, fill, 1.0)
        return inner

    if name in ("Cloth", "Bandage"):
        b = body(lambda x, y: sd_round_box(x, y, 16 * K, 16 * K, 9.5 * K, 9.5 * K, 2.2 * K))
        # Folded band lines + the cross that says "bandage", clipped to the pad.
        for i in range(3):
            yy = (12.0 + i * 4.0) * K
            paint(c, lambda x, y, yy=yy: abs(y - yy) - 0.9 * K, accent, 0.85, clip=b)
        paint(c, lambda x, y: sd_round_box(x, y, 16 * K, 16 * K, 1.3 * K, 5.0 * K, 0.6 * K),
              (232, 228, 214), 0.9, clip=b)
        paint(c, lambda x, y: sd_round_box(x, y, 16 * K, 16 * K, 5.0 * K, 1.3 * K, 0.6 * K),
              (232, 228, 214), 0.9, clip=b)
    elif name == "Plank":
        b = body(lambda x, y: sd_round_box(x, y, 16 * K, 16 * K, 11.0 * K, 4.0 * K, 0.8 * K))
        for nx in (9.0, 23.0):
            paint(c, lambda x, y, nx=nx: sd_circle(x, y, nx * K, 16 * K, 1.1 * K), accent, 1.0, clip=b)
        # Grain: two thin darker streaks along the board.
        for yy in (14.2, 17.8):
            paint(c, lambda x, y, yy=yy: abs(y - yy * K) - 0.35 * K, accent, 0.55, clip=b)
    elif name == "MetalParts":
        b = body(lambda x, y: sd_round_box(x, y, 16 * K, 16 * K, 8.0 * K, 8.0 * K, 1.6 * K))
        for yy in (4.5, 27.5):
            paint(c, lambda x, y, yy=yy: sd_round_box(x, y, 16 * K, yy * K, 3.0 * K, 1.6 * K, 0.7 * K),
                  accent)
        paint(c, lambda x, y: sd_circle(x, y, 16 * K, 16 * K, 2.0 * K), accent, 1.0, clip=b)
        paint(c, lambda x, y: sd_circle(x, y, 16 * K, 16 * K, 1.0 * K), fill, 0.7, clip=b)
    elif name == "IronPipe":
        # Its own silhouette (it used to share MetalParts' block): a pipe run
        # with a flange at each end and a collar in the middle. The flange
        # geometry is kept inside 1..31 grid units — the first version put one
        # at 32.6, which the verifier caught as cut-off border pixels.
        b = body(lambda x, y: sd_capsule(x, y, 6.0 * K, 21.0 * K, 26.5 * K, 11.0 * K, 2.6 * K))
        for fx, fy in ((6.0, 21.0), (26.5, 11.0)):
            paint(c, lambda x, y, fx=fx, fy=fy: sd_capsule(
                x, y, fx * K, fy * K,
                (fx + 1.8) * K, (fy - 0.9) * K, 3.2 * K), accent)
        paint(c, lambda x, y: sd_circle(x, y, 16.0 * K, 16.0 * K, 2.2 * K), accent, 1.0, clip=b)
    elif name == "Alcohol":
        # Bottle: body + shoulder + neck + label band.
        body(lambda x, y: sd_round_box(x, y, 16 * K, 18.5 * K, 6.0 * K, 8.0 * K, 1.8 * K))
        paint(c, lambda x, y: sd_round_box(x, y, 16 * K, 8.0 * K, 2.2 * K, 3.2 * K, 0.5 * K), accent)
        paint(c, lambda x, y: sd_round_box(x, y, 16 * K, 9.5 * K, 3.0 * K, 0.7 * K, 0.3 * K), fill)
        paint(c, lambda x, y: sd_round_box(x, y, 16 * K, 16.5 * K, 5.6 * K, 1.6 * K, 0.4 * K),
              accent, 0.9)
        paint(c, lambda x, y: sd_round_box(x, y, 16 * K, 4.2 * K, 1.6 * K, 0.8 * K, 0.3 * K),
              accent)
    elif name == "Bat":
        # Tapered barrel from handle (left) to tip (right).
        paint(c, lambda x, y: sd_capsule(x, y, 4.5 * K, 20.0 * K, 26.0 * K, 12.5 * K, 2.6 * K),
              accent)
        paint(c, lambda x, y: sd_capsule(x, y, 5.5 * K, 19.6 * K, 25.0 * K, 12.9 * K, 1.8 * K),
              fill)
        paint(c, lambda x, y: sd_round_box(x, y, 4.6 * K, 20.0 * K, 1.7 * K, 1.7 * K, 0.6 * K),
              accent)
    elif name == "Knife":
        # Blade (right) + guard + wrapped handle (left).
        paint(c, lambda x, y: sd_round_box(x, y, 17.0 * K, 15.0 * K, 7.5 * K, 2.2 * K, 0.6 * K),
              accent)
        paint(c, lambda x, y: sd_round_box(x, y, 17.0 * K, 15.2 * K, 7.0 * K, 1.4 * K, 0.4 * K),
              fill)
        paint(c, lambda x, y: sd_round_box(x, y, 9.0 * K, 15.5 * K, 0.9 * K, 4.2 * K, 0.5 * K),
              accent)
        handle = lambda x, y: sd_round_box(x, y, 4.6 * K, 15.5 * K, 3.8 * K, 1.9 * K, 1.2 * K)
        paint(c, handle, fill)
        for i in range(3):
            xx = (3.2 + i * 1.6) * K
            paint(c, lambda x, y, xx=xx: abs(x - xx) - 0.35 * K, accent, 0.7, clip=handle)
    elif name == "Torch":
        # Shaft + wrapped head + flame (two stacked lobes).
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 20.0 * K, 2.2 * K, 8.0 * K, 1.0 * K),
              accent)
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 20.2 * K, 1.3 * K, 7.4 * K, 0.6 * K),
              fill)
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 11.5 * K, 3.4 * K, 2.2 * K, 1.4 * K),
              (198, 150, 92))
        paint(c, lambda x, y: sd_ellipse(x, y, 16.0 * K, 7.2 * K, 2.6 * K, 4.0 * K),
              (240, 170, 60))
        paint(c, lambda x, y: sd_ellipse(x, y, 16.0 * K, 5.4 * K, 1.4 * K, 2.4 * K),
              (255, 226, 140))
    elif name == "Herb":
        # Leaf + stem: an ellipse on a diagonal plus a mid-rib.
        paint(c, lambda x, y: sd_ellipse(x, y, 15.5 * K, 14.0 * K, 8.5 * K, 5.6 * K),
              accent)
        paint(c, lambda x, y: sd_ellipse(x, y, 15.5 * K, 14.0 * K, 7.6 * K, 4.7 * K), fill)
        paint(c, lambda x, y: sd_capsule(x, y, 9.0 * K, 18.0 * K, 23.0 * K, 9.5 * K, 0.7 * K),
              accent, 0.85)
        paint(c, lambda x, y: sd_capsule(x, y, 16.0 * K, 19.0 * K, 16.0 * K, 26.0 * K, 1.0 * K),
              fill)
    elif name == "Poultice":
        # Jar: body + lid + label, plus a dab of the green paste on top.
        body(lambda x, y: sd_round_box(x, y, 16.0 * K, 19.0 * K, 6.2 * K, 6.6 * K, 2.0 * K))
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 11.8 * K, 6.6 * K, 1.8 * K, 0.8 * K),
              accent)
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 19.5 * K, 4.4 * K, 2.6 * K, 0.8 * K),
              (232, 244, 226), 0.9)
        paint(c, lambda x, y: sd_ellipse(x, y, 16.0 * K, 8.6 * K, 2.6 * K, 1.6 * K),
              (120, 186, 100))
    elif name == "Rope":
        # A coil: a flattened ring with a wrap band across it. The ring is
        # |ellipse SDF| - thickness, which is one subtraction away from the
        # same primitive the other icons use.
        ring = lambda x, y: abs(sd_ellipse(x, y, 16.0 * K, 16.0 * K, 9.0 * K, 7.0 * K)) - 1.9 * K
        paint(c, ring, accent)
        paint(c, lambda x, y: abs(sd_ellipse(x, y, 16.0 * K, 16.0 * K, 9.0 * K, 7.0 * K))
              - 1.2 * K, fill)
        # The wrap: a short band over the coil so it reads as bound rope.
        paint(c, lambda x, y: sd_round_box(x, y, 24.5 * K, 16.0 * K, 1.6 * K, 5.4 * K, 1.2 * K),
              accent, 1.0)
        paint(c, lambda x, y: sd_round_box(x, y, 24.5 * K, 16.0 * K, 0.8 * K, 4.6 * K, 0.6 * K),
              fill, 0.8)
    elif name == "Spear":
        # Shaft (wood) + metal head + binding: the reach weapon, drawn along
        # the same diagonal the Bat uses so the two read as one family.
        paint(c, lambda x, y: sd_capsule(x, y, 5.0 * K, 26.0 * K, 23.5 * K, 7.5 * K, 1.3 * K),
              fill)
        paint(c, lambda x, y: sd_capsule(x, y, 22.0 * K, 9.0 * K, 27.5 * K, 3.5 * K, 2.3 * K),
              accent)
        paint(c, lambda x, y: sd_capsule(x, y, 23.2 * K, 7.8 * K, 27.0 * K, 4.0 * K, 1.2 * K),
              (206, 206, 214), 0.9)
        # Binding where the head meets the shaft.
        paint(c, lambda x, y: sd_capsule(x, y, 20.6 * K, 10.4 * K, 22.4 * K, 8.6 * K, 1.0 * K),
              accent, 0.9)
    elif name == "Antiseptic":
        # Squat bottle + cap + a medical cross, so it cannot be confused with
        # the tall Alcohol bottle (which has a label band instead).
        body(lambda x, y: sd_round_box(x, y, 16.0 * K, 19.5 * K, 5.8 * K, 6.2 * K, 1.9 * K))
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 12.4 * K, 3.2 * K, 1.9 * K, 0.7 * K),
              accent)
        plus = (238, 246, 244)
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 19.5 * K, 3.1 * K, 0.95 * K, 0.5 * K),
              plus, 0.95)
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 19.5 * K, 0.95 * K, 3.1 * K, 0.5 * K),
              plus, 0.95)
    elif name == "BearTrap":
        # A closed jaw seen from above: a dark base plate, a toothed ring and
        # a bright trigger pan in the middle. The ring is |ellipse SDF| minus
        # a thickness (the same subtraction Rope uses), so it reads as a
        # spring ring rather than a solid disc. A short chain link at the
        # bottom edge tells it apart from the rope coil at a glance.
        body(lambda x, y: sd_round_box(x, y, 16.0 * K, 16.5 * K, 10.0 * K, 7.6 * K, 4.0 * K))
        ring = lambda x, y: abs(sd_ellipse(x, y, 16.0 * K, 16.0 * K, 8.2 * K, 6.2 * K)) - 1.9 * K
        paint(c, ring, accent)
        paint(c, lambda x, y: abs(sd_ellipse(x, y, 16.0 * K, 16.0 * K, 8.2 * K, 6.2 * K))
              - 1.1 * K, fill)
        # Teeth: four short studs on the ring's cardinal points.
        for tx, ty in ((16.0, 9.6), (16.0, 22.4), (7.6, 16.0), (24.4, 16.0)):
            paint(c, lambda x, y, tx=tx, ty=ty: sd_circle(x, y, tx * K, ty * K, 1.0 * K),
                  accent, 0.95)
        # Trigger pan + its pin.
        paint(c, lambda x, y: sd_circle(x, y, 16.0 * K, 16.0 * K, 3.0 * K), (198, 196, 190))
        paint(c, lambda x, y: sd_circle(x, y, 16.0 * K, 16.0 * K, 1.4 * K), accent)
        # Chain link peeking out of the bottom of the plate.
        paint(c, lambda x, y: abs(sd_circle(x, y, 16.0 * K, 25.2 * K, 2.6 * K)) - 1.0 * K,
              accent, 0.9)
    elif name == "Campfire":
        # Two crossed logs at the base and a three-tongue flame above: the
        # fire you leave standing (v18). Logs are capsules like the Bat's
        # shaft; the flame is a union of vertical teardrops — the middle one
        # tallest — so the silhouette reads "bonfire", not "torch".
        wood = (128, 84, 48)
        for a, b in ((6.5, 22.0), (25.5, 10.0)):
            paint(c, lambda x, y, a=a, b=b: sd_capsule(
                x, y, a * K, 24.5 * K, b * K, 18.5 * K, 2.6 * K), wood)
        # Flame body: three overlapping teardrops, hot core inside.
        flame = lambda x, y: min(
            sd_capsule(x, y, 16.0 * K, 22.0 * K, 16.0 * K, 10.5 * K, 4.6 * K),
            sd_capsule(x, y, 11.5 * K, 22.5 * K, 10.5 * K, 15.5 * K, 3.4 * K),
            sd_capsule(x, y, 20.5 * K, 22.5 * K, 21.5 * K, 14.0 * K, 3.4 * K))
        paint(c, flame, accent)
        core = lambda x, y: sd_capsule(
            x, y, 16.0 * K, 22.5 * K, 16.0 * K, 16.5 * K, 2.6 * K)
        paint(c, core, (255, 226, 138), 0.95)
    elif name == "Molotov":
        # The Alcohol bottle silhouette (same body/shoulder/neck grid) with
        # a burning rag in its neck — the still's contents turned to
        # offense (v19). All geometry stays inside 1..31 grid units so the
        # verifier never sees a cut-off border pixel.
        body(lambda x, y: sd_round_box(x, y, 16.0 * K, 21.0 * K, 6.0 * K, 7.0 * K, 1.8 * K))
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 12.5 * K, 2.2 * K, 3.0 * K, 0.5 * K),
              accent)
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 20.0 * K, 5.6 * K, 1.6 * K, 0.4 * K),
              accent, 0.9)
        # Rag wick stuffed in the neck, leaning right.
        paint(c, lambda x, y: sd_capsule(x, y, 16.0 * K, 9.5 * K, 19.5 * K, 6.5 * K, 1.5 * K),
              (228, 222, 208), 0.9)
        # Flame: one tall tongue plus two shorter sides, hot core inside.
        flame = lambda x, y: min(
            sd_capsule(x, y, 16.0 * K, 8.5 * K, 16.0 * K, 4.5 * K, 2.4 * K),
            sd_capsule(x, y, 13.5 * K, 8.5 * K, 13.0 * K, 5.5 * K, 1.6 * K),
            sd_capsule(x, y, 18.5 * K, 8.5 * K, 19.0 * K, 5.5 * K, 1.6 * K))
        paint(c, flame, (245, 150, 55))
        paint(c, lambda x, y: sd_capsule(x, y, 16.0 * K, 8.0 * K, 16.0 * K, 6.0 * K, 1.1 * K),
              (255, 226, 138), 0.95)
    elif name == "Rattle":
        # A tin can on a string with a sound arc on each side: the fourth
        # outdoor leg (v20), spent to pull the pack off your back. All
        # geometry stays inside 1..31 grid units — the verifier treats a
        # cut-off border pixel as a failure.
        body(lambda x, y: sd_round_box(x, y, 16.0 * K, 18.5 * K, 7.0 * K, 7.0 * K, 2.0 * K))
        # Lid seam across the top of the can.
        paint(c, lambda x, y: sd_round_box(x, y, 16.0 * K, 12.6 * K, 7.0 * K, 1.3 * K, 0.5 * K),
              accent, 0.95)
        # The string loop it hangs from (top edge at 3.8 grid units).
        paint(c, lambda x, y: abs(sd_circle(x, y, 16.0 * K, 7.4 * K, 3.2 * K)) - 0.9 * K,
              accent, 0.95)
        # Two sound arcs, one each side, clipped to the bands beside the can
        # so they never wrap around it: the ring you can SEE.
        arc = lambda x, y: abs(sd_circle(x, y, 16.0 * K, 18.5 * K, 10.6 * K)) - 0.9 * K
        for band in (27.0, 5.0):
            clip = lambda x, y, band=band: sd_round_box(
                x, y, band * K, 18.5 * K, 4.0 * K, 7.5 * K, 1.0 * K)
            paint(c, arc, accent, 0.95, clip=clip)
    else:  # generic block (future types)
        body(lambda x, y: sd_round_box(x, y, 16.0 * K, 16.0 * K, 10.0 * K, 10.0 * K, 2.4 * K))

    # Rim highlight along the top-left arc: a soft inset sheen that reads as
    # a light source without adding a second lighting pass.
    paint(c, lambda x, y: sd_round_box(x, y, 13.5 * K, 13.0 * K, 6.0 * K, 6.0 * K, 2.0 * K),
          (255, 255, 255), 0.10)

    shade(c)
    return to_rgba(c)


def create_png(width, height, pixels):
    def chunk(ctype, data):
        c = ctype + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xffffffff)

    raw = b""
    for y in range(height):
        raw += b"\x00" + bytes(pixels[y * width * 4:(y + 1) * width * 4])
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) +
            chunk(b"IEND", b""))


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
        with open(path, "wb") as fh:
            fh.write(create_png(SIZE, SIZE, draw_icon(name, fill, accent)))
        created += 1
        print(f"Created {path}")
    print(f"Done! {created} icon(s) generated, {skipped} kept.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
