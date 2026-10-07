#!/bin/bash
# Capture one APOC_SHOTS screenshot set from a game binary (deterministic A/B).
#
#   tools/shoot.sh <binary> <outdir> [ENV=VAL ...]
#   tools/shoot.sh build/Apocalypse /tmp/cap_day APOC_AUTOSTART=1 APOC_TOD=0.5
#
# What it guarantees (these are the traps, not conveniences):
#   * waits for any PREVIOUS Apocalypse window to close first — under a
#     tiling WM each new window halves the tile, and comparing different
#     window sizes is meaningless (see tools/README.md);
#   * runs from the build/ dir so assets resolve, waits for frame_*_on.png,
#     sleeps 0.5 s (so the on/off twin pair both land), then kills the game;
#   * saves this run's spawn checkpoint as <outdir>.slot.apoc and clears
#     build/saves/, so the deterministic save can be compared byte-for-byte
#     (filenames embed a wall-clock epoch — compare CONTENT, not names).
set -u

BIN="${1:?usage: tools/shoot.sh <binary> <outdir> [ENV=VAL ...]}"
OUT="${2:?usage: tools/shoot.sh <binary> <outdir> [ENV=VAL ...]}"
shift 2
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
case "$BIN" in /*) ;; *) BIN="$PWD/$BIN" ;; esac

# Wait for an existing game window (a previous run that did not die cleanly).
for _ in $(seq 1 200); do pgrep -x Apocalypse >/dev/null || break; sleep 0.05; done

rm -rf "$OUT" "$OUT.log" "$OUT.slot.apoc"
mkdir -p "$(dirname "$OUT")"

( cd "$ROOT/build" && env "$@" APOC_SHOTS="$OUT" timeout 90 "$BIN" > "$OUT.log" 2>&1 ) &
PID=$!
for _ in $(seq 1 600); do
    ls "$OUT"/frame_*_on.png >/dev/null 2>&1 && { sleep 0.5; break; }
    kill -0 $PID 2>/dev/null || break
    sleep 0.1
done
kill "$PID" 2>/dev/null
wait "$PID" 2>/dev/null
# rm -f the BACKGROUND subshell: `kill $PID` targets the env-wrapper, not
# the game it spawned (set -m is off in a script), so the binary itself can
# outlive its parent and the next shot would open a SECOND window and be
# halved by the tiling WM. rm -f so "no such file" never fails the script;
# same name precision as the pgrep -x sweeps around it (never a partial
# match — /tmp/Apocalypse.helper etc. stays untouched).
pkill -x Apocalypse 2>/dev/null
rm -f Apocalypse
for _ in $(seq 1 200); do pgrep -x Apocalypse >/dev/null || break; sleep 0.05; done

# The spawn checkpoint this run wrote (startRun clears the store first, so
# exactly one slot exists after a fresh run).
slot=$(ls -1 "$ROOT"/build/saves/*.apoc 2>/dev/null | head -1)
[ -n "$slot" ] && cp "$slot" "$OUT.slot.apoc"
rm -rf "$ROOT/build/saves"

python3 -c "
from PIL import Image
import glob, sys
files = sorted(glob.glob('$OUT/*.png'))
print('$OUT', [Image.open(f).size for f in files])
sys.exit(0 if files else 1)"
