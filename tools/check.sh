#!/bin/bash
# One command: configure (if needed), build, and run every gate.
#
#   tools/check.sh              # the whole suite
#   tools/check.sh -R render    # extra args are forwarded to ctest (-R regex)
#   APOC_BUILD_DIR=out tools/check.sh
#
# Why this exists: the suite is now twelve gates, nine of which need a real
# display. On a headless box they SKIP (exit 77) by design — that is a correct
# outcome, not a pass, and this script says so explicitly instead of printing a
# green line that hides the fact that nine checks never ran.
#
# Exit codes: 0 = build ok and no test failed; 1 = build failure or test failure.
# Skips never fail locally (CI is where a skip is treated as a failure).
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${APOC_BUILD_DIR:-$ROOT/build}"
cd "$ROOT" || exit 1

say() { printf '%s\n' "$*"; }
hr() { printf '%s\n' "────────────────────────────────────────────────────────"; }

# ── 1. configure + build ────────────────────────────────────────────────
if [ ! -f "$BUILD/CMakeCache.txt" ]; then
    say "[1/3] configure ($BUILD)"
    if ! cmake -S "$ROOT" -B "$BUILD"; then
        say "FAIL: configure failed"
        exit 1
    fi
else
    say "[1/3] configure (cached)"
fi

say "[1/3] build"
build_log="$BUILD/check-build.log"
# Stream while keeping a log: a silent two-minute build is indistinguishable
# from a hang, which is exactly how this script first failed its user.
if ! cmake --build "$BUILD" -j"$(nproc)" 2>&1 | tee "$build_log" | sed 's/^/      /'; then
    say "FAIL: build failed (full log: $build_log)"
    exit 1
fi
warn_count=$(grep -ci 'warning:' "$build_log" || true)
say "      build ok, $warn_count warning(s)"

# ── 2. tests ────────────────────────────────────────────────────────────
say "[2/3] ctest"
t_start=$SECONDS
say "      Output is live and NOT piped on purpose: every gate boots the"
say "      engine (font + textures + audio) and the APOC_* ones open a real"
say "      window, so this takes tens of seconds. Piping it through tee/sed"
say "      would block-buffer ctest's progress lines and look exactly like a"
say "      hang. Ctrl-C is safe."
#
# ctest writes straight to the terminal; the structured result comes from
# --output-junit instead of from scraping captured text.
junit="$BUILD/check-junit.xml"
rm -f "$junit"
( cd "$BUILD" && ctest --output-on-failure --output-junit "$junit" "$@" )
ctest_rc=$?

# Counts/names from the junit report (CMake guarantees python3 when the
# Python gates are registered; without it we simply skip the extra summary,
# because ctest already printed the same facts live).
summary=$(python3 - "$junit" <<'PY' 2>/dev/null || true
import sys, xml.etree.ElementTree as ET
try:
    root = ET.parse(sys.argv[1]).getroot()
except Exception:
    sys.exit(0)
cases = list(root.iter("testcase"))
skipped = [c.get("name") for c in cases if c.find("skipped") is not None]
failed = [c.get("name") for c in cases
          if c.find("failure") is not None or c.find("error") is not None]
print(len(cases), len(failed), len(skipped))
for n in skipped:
    print("S", n)
for n in failed:
    print("F", n)
PY
)
total=$(printf '%s\n' "$summary" | sed -n '1s/^\([0-9]*\) .*/\1/p')
failed=$(printf '%s\n' "$summary" | sed -n '1s/^[0-9]* \([0-9]*\) .*/\1/p')
skipped=$(printf '%s\n' "$summary" | sed -n '1s/^[0-9]* [0-9]* \([0-9]*\).*/\1/p')
: "${total:=?}" "${failed:=?}" "${skipped:=?}"

if [ "$total" != "?" ]; then
    say "      summary: $total gate(s), ${failed} failed, ${skipped} skipped" \
        "in $((SECONDS - t_start))s"
fi

if [ "$skipped" != "?" ] && [ "$skipped" -gt 0 ]; then
    hr
    say "SKIPPED gates (did not run — not a pass):"
    printf '%s\n' "$summary" | sed -n 's/^S //p' | sed 's/^/  - /'
    say ""
    say "The APOC_* harnesses need an X display. On a headless/sandboxed box this"
    say "is expected; from a graphical session they execute for real."
    hr
fi

if [ "$ctest_rc" -ne 0 ]; then
    say "FAIL: at least one test failed."
    if [ "$failed" != "?" ] && [ "$failed" -gt 0 ]; then
        say "      failing gate(s):"
        printf '%s\n' "$summary" | sed -n 's/^F //p' | sed 's/^/  - /'
    fi
    say "      structured result: $junit"
    exit 1
fi
# Logs/reports stay in the build tree (gitignored) rather than /tmp: this
# project already points its temp files there because /tmp fills up here.

# ── 3. CMake lint (not a ctest gate; ruff is gate #11 already) ──────────
say "[3/3] cmake-lint"
if command -v cmake-lint >/dev/null 2>&1; then
    if ( cd "$ROOT" && cmake-lint CMakeLists.txt >/dev/null 2>&1 ); then
        say "      clean"
    else
        say "      FAIL — run: cmake-lint CMakeLists.txt"
        ( cd "$ROOT" && cmake-lint CMakeLists.txt ) | tail -20
        exit 1
    fi
else
    say "      not installed — skipping"
    say "      (uv tool run --from cmakelang --with pyyaml cmake-lint CMakeLists.txt)"
fi

hr
if [ "$skipped" != "?" ] && [ "$skipped" -gt 0 ]; then
    say "OK: build clean, no test failures — but $skipped gate(s) SKIPPED (see above)"
else
    say "OK: build clean, every gate ran and passed"
fi
exit 0
