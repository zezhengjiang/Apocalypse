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
build_log="$(mktemp)"
if ! cmake --build "$BUILD" -j"$(nproc)" >"$build_log" 2>&1; then
    say "FAIL: build failed. Last 40 lines:"
    tail -40 "$build_log"
    rm -f "$build_log"
    exit 1
fi
warn_count=$(grep -ci 'warning:' "$build_log" || true)
rm -f "$build_log"
say "      build ok, $warn_count warning(s)"

# ── 2. tests ────────────────────────────────────────────────────────────
say "[2/3] ctest"
test_log="$(mktemp)"
( cd "$BUILD" && ctest --output-on-failure "$@" ) >"$test_log" 2>&1
ctest_rc=$?

total=$(grep -oE 'out of [0-9]+' "$test_log" | tail -1 | grep -oE '[0-9]+')
passed=$(grep -oE '[0-9]+% tests passed' "$test_log" | tail -1 | grep -oE '^[0-9]+')
failed=$(grep -oE '[0-9]+ tests? failed' "$test_log" | tail -1 | grep -oE '^[0-9]+')
skipped=$(grep -c '\*\*\*Skipped' "$test_log" || true)
: "${total:=?}" "${passed:=?}" "${failed:=0}" "${skipped:=0}"

say "      $total test(s): $passed% passed, ${failed} failed, ${skipped} skipped"

if [ "$skipped" -gt 0 ]; then
    hr
    say "SKIPPED gates (did not run — not a pass):"
    grep -E '\*\*\*Skipped' "$test_log" \
        | sed -E 's/.*Test[[:space:]]+#[0-9]+:[[:space:]]*//; s/[[:space:]]*\*+Skipped.*//; s/[[:space:].]+$//' \
        | sed 's/^/  - /'
    say ""
    say "The APOC_* harnesses need an X display. On a headless/sandboxed box this"
    say "is expected; from a graphical session they execute for real."
    hr
fi

if [ "$ctest_rc" -ne 0 ]; then
    say "FAIL: at least one test failed. Output:"
    tail -60 "$test_log"
    rm -f "$test_log"
    exit 1
fi
rm -f "$test_log"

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
say "OK: build clean, no test failures${skipped:+, $skipped gate(s) skipped}"
exit 0
