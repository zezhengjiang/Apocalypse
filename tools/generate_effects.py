#!/usr/bin/env python3
"""Generate the attack VFX textures: 4 directional slash arcs, hit impact, spark.

    python3 tools/generate_effects.py                      # Pillow is installed here
    uv run --with pillow python3 tools/generate_effects.py  # or pull Pillow on demand

Writes RGBA PNGs with full transparency into models/effects/ — copy_assets
ships the whole models/ tree next to the executable, so CMake needs no change.

Style brief (matches the game's flat 2D look + the postfx grade/vignette):
the effects are HOT — white core → gold → ember — so they stay readable on
the olive floor in daylight AND on the blue night gradient after the grade
passes over them. Everything is deterministic (fixed seed + pure math), so
re-running the script reproduces byte-identical files.

Canvas conventions
  slash   320×320, pivot at the exact centre (160,160) = the player's body
          centre. Drawn by the game at 0.5×, so the canvas radius band
          68..152 lands at 34..76 logical px from the player centre — just
          outside the ~20 px half-width of the body, well inside the 110 px
          melee reach.
  impact  192×192, centre (96,96). Drawn at 0.5× → 96 logical px across.
  spark   32×32, centre (16,16). Drawn at 0.5× → 16 logical px.
"""
import math
import os
import random

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repo root, whatever the CWD

OUT_DIR = os.path.join(ROOT, 'models', 'effects')

# Fixed seed: spike angles / jitter are identical on every run.
RND = random.Random(20261003)


# ── shared colour ramp ───────────────────────────────────────────────
EMBER = (232, 84, 30)     # deep, outermost — reads on the olive floor
GOLD = (255, 167, 64)     # mid
HOT = (255, 244, 224)     # near-white core
CORE = (255, 255, 255)


def clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else hi if v > hi else v


def smoothstep(a, b, x):
    t = clamp((x - a) / (b - a))
    return t * t * (3.0 - 2.0 * t)


def ramp(t):
    """Intensity 0..1 → (r, g, b): ember → gold → hot white."""
    t = clamp(t)
    if t < 0.45:
        k = smoothstep(0.0, 0.45, t)
        c = [EMBER[i] + (GOLD[i] - EMBER[i]) * k for i in range(3)]
    else:
        k = smoothstep(0.45, 1.0, t)
        c = [GOLD[i] + (HOT[i] - GOLD[i]) * k for i in range(3)]
    return tuple(int(round(v)) for v in c)


def put(px, idx, r, g, b, a):
    """Max-blend an additive effect pixel into the buffer (effects only ever
    add light, so overlapping streaks brighten instead of overwriting)."""
    or_, og, ob, oa = px[idx]
    nr = min(255, or_ + r)
    ng = min(255, og + g)
    nb = min(255, ob + b)
    na = min(255, oa + a)
    px[idx] = (nr, ng, nb, na)


# ── slash arc ────────────────────────────────────────────────────────
SLASH_SIZE = 320
SLASH_PIVOT = 160.0
SLASH_R0, SLASH_R1 = 84.0, 142.0   # canvas px → 42..71 logical at 0.5×
SLASH_SPAN = math.radians(58.0)     # half-angle of the crescent


def gen_slash(phi_deg):
    """One crescent pointing at phi (0 = right, 90 = down, …): a crisp blade
    edge (the hot line) with the band falling off behind it, tapering to
    points at BOTH tips. The bright end sits a little past the middle so the
    sprite's rotation animation (FX_SLASH_SWEEP* in config.hpp) reads as a
    blade travelling across the front of the player."""
    phi = math.radians(phi_deg)
    size = SLASH_SIZE
    px = [(0, 0, 0, 0)] * (size * size)
    rmid = (SLASH_R0 + SLASH_R1) * 0.5

    for y in range(size):
        dy = (y + 0.5) - SLASH_PIVOT
        for x in range(size):
            dx = (x + 0.5) - SLASH_PIVOT
            r = math.hypot(dx, dy)
            if r > SLASH_R1 + 34.0 or r < SLASH_R0 - 34.0:
                continue
            a = math.atan2(dy, dx) - phi
            a = (a + math.pi) % (2.0 * math.pi) - math.pi   # wrap to [-π, π]
            if abs(a) > SLASH_SPAN:
                continue
            u = a / SLASH_SPAN                                # -1 … +1

            # Radial body: crisp shoulders (a blade, not a cloud).
            band = smoothstep(SLASH_R0, SLASH_R0 + 9.0, r) * \
                (1.0 - smoothstep(SLASH_R1 - 13.0, SLASH_R1, r))
            core = math.exp(-((r - rmid) / 8.5) ** 2)         # the hot edge
            halo = math.exp(-((r - rmid) / 27.0) ** 2)        # modest bloom

            # Angular envelope: pointed tips (fades out well inside the span,
            # so the ±58° clip can never show as a hard cut), bright toward +u.
            env = max(0.0, 1.0 - u * u) ** 0.8 * \
                smoothstep(1.0, 0.70, abs(u))
            weight = 0.34 + 0.66 * smoothstep(-1.0, 1.0, u)

            body = env * weight * band
            lit = body * (0.48 + 0.80 * core) + env * weight * halo * 0.30
            if lit < 0.02:
                continue
            t = clamp(lit)
            r_, g_, b_ = ramp(t)
            # Alpha sits HIGH: the arc is only on screen for 0.18 s and has
            # to read over the olive floor AND over the burst it caused.
            a_ = int(round(255.0 * clamp(t * 1.4) ** 0.7))
            put(px, y * size + x, r_, g_, b_, a_)

    img = Image.new('RGBA', (size, size))
    img.putdata(px)
    return img


# ── hit impact ───────────────────────────────────────────────────────
IMPACT_SIZE = 192
IMPACT_C = 96.0


def gen_impact():
    """Eight tapered spikes + a hot core: a star burst, not a ring — it has
    to read as 'that connected' at 96 px in the middle of a crowded room."""
    size = IMPACT_SIZE
    px = [(0, 0, 0, 0)] * (size * size)

    spikes = []
    for i in range(8):
        ang = i * (2.0 * math.pi / 8.0) + RND.uniform(-0.14, 0.14)
        length = (86.0, 58.0, 79.0, 53.0, 88.0, 61.0, 75.0, 57.0)[i] \
            + RND.uniform(-4.0, 4.0)
        spikes.append((ang, length))

    for y in range(size):
        dy = (y + 0.5) - IMPACT_C
        for x in range(size):
            dx = (x + 0.5) - IMPACT_C
            r = math.hypot(dx, dy)
            if r > 96.0:
                continue
            a = math.atan2(dy, dx)

            lit = math.exp(-((r - 2.0) / 9.5) ** 2)            # hot core
            lit += 0.18 * math.exp(-(r / 34.0) ** 2)            # soft bloom
            for ang, length in spikes:
                if r > length:
                    continue
                d = (a - ang + math.pi) % (2.0 * math.pi) - math.pi
                # Taper: HALF-WIDTH IN PIXELS at radius r, converted to an
                # ANGLE (px / r) — mixing the two units collapses every
                # spike into one white disc (measured).
                half_w = ((1.0 - r / length) * 8.0 + 1.6) / max(r, 4.0)
                lit += math.exp(-(d / (half_w * 0.78)) ** 2) * \
                    (1.0 - r / length) ** 1.05
            if lit < 0.03:
                continue
            t = clamp(lit * 0.80)
            r_, g_, b_ = ramp(clamp(lit))
            a_ = int(round(255.0 * clamp(t * 1.3) ** 0.8))
            put(px, y * size + x, r_, g_, b_, a_)

    img = Image.new('RGBA', (size, size))
    img.putdata(px)
    return img


# ── spark (particle scatter) ─────────────────────────────────────────
SPARK_SIZE = 32


def gen_spark():
    size = SPARK_SIZE
    px = [(0, 0, 0, 0)] * (size * size)
    for y in range(size):
        dy = (y + 0.5) - 16.0
        for x in range(size):
            dx = (x + 0.5) - 16.0
            r = math.hypot(dx, dy)
            if r > 15.5:
                continue
            lit = math.exp(-(r / 6.4) ** 2)
            if lit < 0.03:
                continue
            t = clamp(lit)
            r_, g_, b_ = ramp(t)
            a_ = int(round(255.0 * clamp(t * 1.15) ** 0.9))
            put(px, y * size + x, r_, g_, b_, a_)
    img = Image.new('RGBA', (size, size))
    img.putdata(px)
    return img


# ── write ────────────────────────────────────────────────────────────
def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    # Dir order must match `enum class Dir` (Down, Up, Left, Right) so the
    # game can index the textures with static_cast<int>(dir).
    files = [
        ('slash_down.png', gen_slash(90.0)),
        ('slash_up.png', gen_slash(-90.0)),
        ('slash_left.png', gen_slash(180.0)),
        ('slash_right.png', gen_slash(0.0)),
        ('impact.png', gen_impact()),
        ('spark.png', gen_spark()),
    ]
    for name, img in files:
        path = os.path.join(OUT_DIR, name)
        img.save(path, 'PNG', optimize=True)
        print(f'Created {path} ({img.size[0]}×{img.size[1]})')
    print(f'Done! {len(files)} effect textures generated.')


if __name__ == '__main__':
    main()
