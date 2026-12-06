#!/bin/sh
# Verify the portable tarball the way a player's machine would: inside a
# container that has no SFML, no compiler and no repo.
#
# Why this is a file instead of an inline step in release.yml: it used to
# live inside the workflow's single-quoted `bash -ec '...'` string, and one
# apostrophe in a comment ("runner's") closed that string early. The
# container then ran the first half of the script and the HOST ran the
# second half — a perfectly healthy package failed with
# "grep: README.txt: No such file" while `ls -la /game` (also on the host)
# showed nothing, and ./Apocalypse was reported missing against the
# runner's temp script. As a real file this can be parsed (`sh -n`),
# run locally (the same command CI runs), and the container half is fed
# through a quoted here-doc whose body is literal by construction — no
# apostrophe anywhere near it can split the two worlds again.
#
# Usage:  tools/verify_portable.sh [dist-dir]        (default: dist)
# Env:    APOC_RUNTIME = docker|podman               (default: auto-detect,
#         podman first, exactly like tools/in_old_image.sh)
#         VERIFY_IMAGE = ubuntu:22.04                (the clean machine)
#
# What it asserts, and why each failure looks the way it does:
#   0. exactly one tarball, with a top directory — `tar xzf *.tar.gz` with
#      two matches treats the second file as a member filter and extracts
#      NOTHING (exit 2), and a top-less archive plus --strip-components=1
#      also extracts nothing; both otherwise surface much later as a bare
#      "No such file" with no hint why;
#   1. BARE binary, headless → exit 77 + "Cannot open a window". This is
#      the strict one: DT_RUNPATH would not satisfy it (it does not apply
#      to indirect deps, so libharfbuzz — a dep of libfreetype — would be
#      missing), which is why the build asks for DT_RPATH. Only a launcher
#      script set LD_LIBRARY_PATH would mask that, so the bare executable
#      is checked first, on purpose;
#   2. same, through ./run.sh — the documented entry point;
#   3. under Xvfb → "uiFontOk=1" and "[font] ... ok", which only happens
#      after the subsetted font, the item art and the shaders load. This is
#      what catches a subset that dropped a glyph-bearing table;
#   4. README.txt's first line is a real version (never the "dev"
#      fallback git_version() produces when it cannot describe the
#      checkout) and the fonts/README.md it points at is inside the
#      package — the document a recipient reads must not lie or dangle.
#   5. NO compiler runtime in lib/ (libstdc++/libgcc_s). A bundled copy
#      poisons every system library dlopened at run time, because the
#      bundle's DT_RPATH is transitive: on a modern host mesa's GLX stack
#      (libgallium → libSPIRV-Tools, gcc13+, GLIBCXX_3.4.32) resolves
#      libstdc++.so.6 through $ORIGIN/lib first, the version lookup
#      fails, and the game dies as `X_CreateColormap BadMatch` — while
#      this script's clean ubuntu:22.04 container, whose mesa is the same
#      generation as the build image, stays green. The full measured
#      chain lives in make_portable.py's _OS_PREFIXES.
#   6. HOST phase: the very same tarball runs again on THIS machine with
#      THIS machine's GL stack — headless (DISPLAY unset) must exit 77,
#      and a real window must pass the debug gate with font and shader
#      loaded. This is the only step that can see failure class 5.
#      Needs DISPLAY or xvfb-run; fails loudly when neither exists —
#      a skipped host phase would be exactly the fake pass this project
#      refuses to ship.
set -eu

DIST=${1:-dist}
IMAGE=${VERIFY_IMAGE:-ubuntu:22.04}

RUNTIME=${APOC_RUNTIME:-}
if [ -z "$RUNTIME" ]; then
    if command -v podman >/dev/null 2>&1; then
        RUNTIME=podman
    elif command -v docker >/dev/null 2>&1; then
        RUNTIME=docker
    else
        echo "verify_portable: neither podman nor docker is on PATH" >&2
        exit 1
    fi
fi
command -v "$RUNTIME" >/dev/null 2>&1 || {
    echo "verify_portable: APOC_RUNTIME=$RUNTIME is not on PATH" >&2
    exit 1
}

# ── 0. exactly one archive, with the structure extraction depends on ──────
set -- "$DIST"/*.tar.gz
if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
    echo "verify_portable: expected exactly one tarball in $DIST/, got $#" >&2
    printf '  %s\n' "$@" >&2
    exit 1
fi
TARBALL=$1
echo "testing $TARBALL"

echo "--- first entries ---"
tar tzf "$TARBALL" | head -12
echo "--- total entries: $(tar tzf "$TARBALL" | wc -l) ---"
if ! tar tzf "$TARBALL" | head -1 | grep -q '/$'; then
    echo "archive has no top directory — --strip-components=1 would extract nothing" >&2
    exit 1
fi

# The mount must be the directory this tarball is in, resolved on the host:
# a relative or wrong path makes docker CREATE an empty source dir, and the
# container then globs nothing.
DIST_ABS=$(cd "$DIST" && pwd)

echo "--- running in $RUNTIME ($IMAGE): a machine without SFML ---"
"$RUNTIME" run --rm -i \
    -v "$DIST_ABS:/dist:ro" \
    "$IMAGE" bash -s <<'VERIFY_EOF'
set -eu
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
  xvfb xauth libgl1-mesa-dri libgl1 libx11-6 libxrandr2 libxcursor1 \
  libxi6 libxext6 libxfixes3 libxrender1 libudev1 ca-certificates

echo "--- SFML present? (must be nothing) ---"
if ls /usr/lib/libsfml-* >/dev/null 2>&1; then
  echo "SFML leaked into the verification image — this test would prove nothing"
  exit 1
fi
echo "  (none — the bundle must supply every SFML symbol)"

# What the container actually sees, before and after extracting: a silent
# empty /game (wrong mount, strip eating everything) otherwise surfaces
# much later as a bare "No such file" with no hint why.
echo "--- /dist as mounted ---"
ls -la /dist
mkdir /game
tar xzf /dist/*.tar.gz -C /game --strip-components=1
echo "--- /game after extraction ---"
ls -la /game
cd /game

# README.txt must greet the player with a real version. git_version() falls
# back to "dev" when git cannot describe the checkout — docker runs the
# build as root over the runner files, which git rejects as dubious
# ownership — and "dev" on a shipped package is a lie read before anything
# else runs. The tarball NAME is asserted on the host; this is its twin
# inside the package, where the value comes from a second git probe.
if grep -q "^Apocalypse dev " README.txt; then
  echo "README.txt says dev — git describe failed in the build container"
  exit 1
fi
echo "version line: $(head -1 README.txt)"

# README.txt points readers at fonts/README.md (license, upstream source,
# why the shipped face is 0.3 MB) — the reference must resolve inside the
# package, not only in the repo.
test -f fonts/README.md || {
  echo "README.txt points at fonts/README.md but the package does not carry it"
  exit 1
}

# Assertion 5: the compiler runtime belongs to the running system, never to
# the bundle. This container would HIDE the bug (its mesa is the build's
# generation), so the check is structural: the files must not be here at
# all. The failure they cause on a modern host is documented in the header
# and in make_portable.py.
for f in lib/libstdc++.so.6 lib/libgcc_s.so.1; do
  if [ -e "$f" ]; then
    echo "bundle ships $f — it poisons dlopened system libs on modern hosts"
    exit 1
  fi
done
echo "no compiler runtime in lib/ (system provides libstdc++/libgcc_s)"

headless_check() {
  local label=$1; shift
  echo "--- $label ---"
  set +e
  local out rc
  out=$("$@" 2>&1); rc=$?
  set -e
  printf "%s\n" "$out"
  [ "$rc" -eq 77 ] || { echo "expected exit 77, got $rc"; exit 1; }
  printf "%s" "$out" | grep -q "Cannot open a window" || {
    echo "never reached main() — a library failed to load"; exit 1; }
}

headless_check "1. bare binary (no run.sh, no LD_LIBRARY_PATH)" ./Apocalypse
headless_check "2. documented entry point (./run.sh)" ./run.sh

echo "--- 3. Xvfb: assets and subsetted font must load ---"
out=$(APOC_AUTOSTART=1 APOC_TOD=0.5 \
      xvfb-run -a -s "-screen 0 1024x768x24 +extension GLX" \
      timeout 60 ./run.sh 2>&1) || true
printf "%s\n" "$out" | head -30
printf "%s" "$out" | grep -q "uiFontOk=1" || {
  echo "font did not load from the package"; exit 1; }
printf "%s" "$out" | grep -q "\[font\] NotoSansCJKsc-Regular ok" || {
  echo "subsetted font rejected"; exit 1; }
# The subset is only half the risk: the item art and the shader must also
# resolve from inside the tarball, or a package that ships a perfect font
# still renders an empty world. The count is matched as "n/n" (BRE
# backreference) rather than "23/23": the assertion is that EVERY icon
# loaded, and pinning the number here would turn every new item into a red
# workflow nobody associates with the icon table.
printf "%s" "$out" | grep -q "\[itemtex\] \([0-9][0-9]*\)/\1 loaded" || {
  echo "item artwork did not load"; exit 1; }
printf "%s" "$out" | grep -q "\[shader\] available=1" || {
  echo "shader did not load"; exit 1; }
printf "%s" "$out" | grep -q "\[autosave\] ok" || {
  echo "could not write a save beside the executable"; exit 1; }
echo "--- package verified ---"
VERIFY_EOF

# ── 6. host phase: the same tarball on THIS machine, with THIS GL ────────
# The container above proves the bundle is complete on a clean old machine;
# it structurally cannot see class-5 failures (its mesa is the build's
# generation). This phase runs the package where the bug actually lived:
# a modern host whose dlopened GL stack must resolve its dependencies
# through our transitive RPATH without picking up a stale runtime.
echo "--- host phase: $TARBALL on this machine ---"
HOST_TMP=$(mktemp -d)
trap 'rm -rf "$HOST_TMP"' EXIT
tar xzf "$TARBALL" -C "$HOST_TMP" --strip-components=1
cd "$HOST_TMP"

# Headless first: DISPLAY must be the ONLY reason a window fails. Unsetting
# it (rather than needing a headless machine) makes this assertion run
# anywhere — even on the workstation that is about to run phase 3 windowed.
host_headless() {
  label=$1; shift
  echo "--- host: $label ---"
  set +e
  out=$(env -u DISPLAY "$@" 2>&1); rc=$?
  set -e
  printf "%s\n" "$out"
  [ "$rc" -eq 77 ] || { echo "expected exit 77, got $rc"; exit 1; }
  printf "%s" "$out" | grep -q "Cannot open a window" || {
    echo "never reached main() — a library failed to load"; exit 1; }
}
host_headless "bare binary, no DISPLAY" ./Apocalypse
host_headless "run.sh, no DISPLAY" ./run.sh

# Windowed run: real display when there is one, Xvfb otherwise. Refusing to
# continue when neither exists keeps the no-skip promise of the header.
if [ -z "${DISPLAY:-}" ] && ! command -v xvfb-run >/dev/null 2>&1; then
  echo "verify_portable: host phase needs DISPLAY or xvfb-run on PATH" >&2
  exit 1
fi
run_windowed() {
  if [ -n "${DISPLAY:-}" ]; then
    "$@"
  else
    xvfb-run -a -s "-screen 0 1024x768x24 +extension GLX" "$@"
  fi
}

echo "--- host: windowed debug gate (font, art, shader, saves, this GL) ---"
set +e
out=$(run_windowed env APOC_DEBUG_TEST=1 timeout 120 ./run.sh 2>&1); rc=$?
set -e
printf "%s\n" "$out" | tail -25
[ "$rc" -eq 0 ] || { echo "host windowed run failed (rc=$rc)"; exit 1; }
printf "%s" "$out" | grep -q "\[debug\] PASS" || {
  echo "debug gate did not pass on the host"; exit 1; }
printf "%s" "$out" | grep -q "uiFontOk=1" || {
  echo "font did not load from the package on the host"; exit 1; }
printf "%s" "$out" | grep -q "\[shader\] available=1" || {
  echo "shader unavailable against the host GL stack"; exit 1; }
echo "--- host phase verified ---"

echo "verify_portable: OK ($TARBALL)"
