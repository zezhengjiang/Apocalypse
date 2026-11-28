#!/usr/bin/env python3
"""Check the repo's art assets are actually usable sprites.

Why this exists: models/things/*.png is a MIXED directory — four curated
330-350 px artworks (Bread / CannedFood / Medkit / Water) and eleven
placeholders produced by tools/generate_item_placeholders.py. The placeholders
used to be authored at 32x32, which happened to equal the hotbar's inner box
(44 - 6*2) and so looked fine at the default window — but the game can run
with a framebuffer larger than 800x800 (APOC_WIN_SCALE / fullscreen), where a
32 px icon is magnified while the player art stays sharp.

This gate pins the properties that make the difference measurable, so a future
run of the generator (or a hand-replaced file) cannot quietly regress them:

  1. enough pixels for the 4x authoring scale (>= 64, i.e. 2x the draw box);
  2. anti-aliased where the art needs it (curves/diagonals are not stair-steps);
  3. not empty and not a solid blob (opaque coverage inside a sane band);
  4. not clipped — nothing opaque touches the border ring;
  5. distinct silhouettes — no two placeholders are the same image.

Read-only: it never writes to the repo. It also does NOT check determinism of
the generator (that would mean regenerating files); run
`generate_item_placeholders.py --force` twice and compare hashes if you need
that.

Exit codes follow the repo convention: 0 = ok, 1 = a real problem,
77 = SKIPPED (Pillow unavailable — same "missing checker SKIPS" rule as the
font gate).

    python3 tools/verify_item_icons.py
"""
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
THINGS = os.path.join(ROOT, "models", "things")
SKIP = 77

# The types generate_item_placeholders.py covers — its ICONS table is the
# source of truth, so a new placeholder belongs in BOTH lists. The curated
# artworks are deliberately NOT in this list: their resolution is a curation
# decision, and Bread.png (348x192) would fail a "square icon" expectation
# by design.
PLACEHOLDERS = ["Cloth", "Plank", "MetalParts", "Alcohol", "Bat", "IronPipe",
                "Knife", "Bandage", "Torch", "Herb", "Poultice",
                # content batch 2: rope → spear line + the antiseptic heal
                "Rope", "Spear", "Antiseptic",
                # combat prep: the placed bear trap + campfire, thrown molotov
                "BearTrap", "Campfire", "Molotov",
                # diversion: the thrown rattle
                "Rattle",
                # the librarian's promise: the salvaged hardcover
                "Book"]

MIN_SIDE = 64        # 2x the 32 px hotbar box: the floor for high-DPI use
MIN_PARTIAL = 20     # see the note in the report about rectilinear icons
COVERAGE_BAND = (0.04, 0.70)


class _Unavailable(Exception):
    """Pillow could not be obtained here — the check did not run."""


def _pillow():
    """The Image module, re-executing under uv when Pillow is missing.

    Same pattern as check_font_coverage.py / lint_python.py: the gate pulls its
    own optional dependency so a developer's `ctest` actually runs it, and only
    SKIPs when neither the module nor uv is available. A check that cannot run
    must never report success (and must not report failure either: uv failing
    to start says nothing about this repo's art).
    """
    try:
        from PIL import Image
        return Image
    except ImportError:
        pass
    if "--via-uv" not in sys.argv[1:] and shutil.which("uv"):
        cmd = ["uv", "run", "--with", "pillow",
               "--python", sys.executable,
               os.path.abspath(__file__), "--via-uv"]
        print("Pillow missing → re-running under uv:", " ".join(cmd))
        rc = subprocess.call(cmd)
        # Pass through a real verdict; anything else means uv never got the
        # checker running, which is a skip rather than a failed check.
        if rc not in (0, 1, SKIP):
            print(f"SKIP {SKIP}: uv could not run the checker (uv exit {rc}) "
                  "— the check did not run")
            raise _Unavailable
        sys.exit(rc)
    return None


def main() -> int:
    try:
        Image = _pillow()
    except _Unavailable:
        return SKIP   # the reason is already on stdout
    if Image is None:
        print(f"SKIP {SKIP}: Pillow not installed and no uv "
              "(uv run --with pillow python3 tools/verify_item_icons.py)")
        return SKIP

    missing = [n for n in PLACEHOLDERS
               if not os.path.exists(os.path.join(THINGS, n + ".png"))]
    if missing:
        print(f"FAIL: missing placeholder(s): {', '.join(missing)}")
        print("      run tools/generate_item_placeholders.py")
        return 1

    fails = []
    seen = {}
    print(f"{'icon':11s} {'size':11s} {'opaque%':8s} {'AA px':7s} {'border':7s} hash")
    for name in PLACEHOLDERS:
        path = os.path.join(THINGS, name + ".png")
        with open(path, "rb") as fh:
            raw = fh.read()
        im = Image.open(path).convert("RGBA")
        w, h = im.size
        px = im.load()

        opaque = partial = border = 0
        for y in range(h):
            for x in range(w):
                a = px[x, y][3]
                if a == 255:
                    opaque += 1
                elif a > 0:
                    partial += 1
                if (x in (0, w - 1) or y in (0, h - 1)) and a > 0:
                    border += 1
        coverage = opaque / float(w * h)
        digest = hashlib.sha256(raw).hexdigest()[:16]
        seen.setdefault(digest, []).append(name)
        print(f"{name:11s} {w}x{h:<6d} {100*coverage:7.1f}% {partial:7d} "
              f"{border:7d} {digest}")

        if min(w, h) < MIN_SIDE:
            fails.append(f"{name}: {w}x{h} is below {MIN_SIDE}px — it will be "
                         "magnified on a high-DPI window")
        if partial < MIN_PARTIAL:
            fails.append(f"{name}: {partial} partial-alpha px — curves and "
                         "diagonals are not anti-aliased")
        if not (COVERAGE_BAND[0] <= coverage <= COVERAGE_BAND[1]):
            fails.append(f"{name}: opaque coverage {coverage:.2f} outside "
                         f"{COVERAGE_BAND} (empty or a solid blob)")
        if border:
            fails.append(f"{name}: {border} opaque border px — the art is "
                         "clipped by the canvas")

    for digest, names in seen.items():
        if len(names) > 1:
            fails.append(f"identical images: {', '.join(names)}")

    # ── World art: NPC + chest sprites ──────────────────────────────────
    # These have an ANCHOR contract the renderer depends on: NPC art is
    # authored on the player's canvas (190x307) with the feet ON the bottom
    # edge, and chests are bottom-flush in a square canvas. Break that (for
    # example by re-running tools/prepare_npc_sprites.py with a different
    # crop) and every survivor floats or sinks — silently, because it still
    # "looks like art". Hence: measured here, not eyeballed.
    npc_path = os.path.join(ROOT, "models", "npc")
    chest_path = os.path.join(ROOT, "models", "chests")
    npc_names = ["settler", "trader", "medic", "guard", "librarian"]
    for name in npc_names:
        path = os.path.join(npc_path, name + ".png")
        if not os.path.exists(path):
            fails.append(f"npc/{name}.png missing")
            continue
        im = Image.open(path).convert("RGBA")
        w, h = im.size
        bbox = im.getbbox()
        alph = im.getchannel("A")
        transparent = sum(1 for v in alph.getdata() if v < 8)
        if (w, h) != (190, 307):
            fails.append(f"npc/{name}.png is {w}x{h}, expected 190x307 "
                         "(the player canvas the anchor maths assumes)")
        if bbox is None:
            fails.append(f"npc/{name}.png is fully transparent")
            continue
        if bbox[3] != h:
            fails.append(f"npc/{name}.png content stops {h - bbox[3]}px above "
                         "the bottom edge — the feet must sit ON it")
        if bbox[1] > h * 0.1:
            fails.append(f"npc/{name}.png head starts {bbox[1]}px down — "
                         "there is dead space above the figure")
        if transparent < (w * h) // 10:
            fails.append(f"npc/{name}.png has almost no transparent pixels — "
                         "background was not keyed out")
        print(f"npc/{name:10s} {w}x{h} bbox={bbox} "
              f"feet={h - bbox[3]}px above bottom")

    for name, want_open in (("chest_closed", False), ("chest_open", True)):
        path = os.path.join(chest_path, name + ".png")
        if not os.path.exists(path):
            fails.append(f"chests/{name}.png missing")
            continue
        im = Image.open(path).convert("RGBA")
        w, h = im.size
        bbox = im.getbbox()
        if (w, h) != (128, 128):
            fails.append(f"chests/{name}.png is {w}x{h}, expected 128x128")
        if bbox is None:
            fails.append(f"chests/{name}.png is fully transparent")
            continue
        if bbox[3] != h:
            fails.append(f"chests/{name}.png does not reach the bottom edge "
                         "(the chest must sit on the floor)")
        if bbox[2] - bbox[0] < w * 0.8:
            fails.append(f"chests/{name}.png content is only "
                         f"{bbox[2] - bbox[0]}px wide — it should fill the "
                         "canvas width")
        print(f"chests/{name:12s} {w}x{h} bbox={bbox}")

    print()
    if fails:
        print(f"FAIL ({len(fails)}):")
        for f in fails:
            print("  -", f)
        return 1
    print(f"OK: {len(PLACEHOLDERS)} item icons + {len(npc_names)} NPC sprites + "
          "2 chest frames, all sized, anchored and transparent where required")
    return 0


if __name__ == "__main__":
    sys.exit(main())
