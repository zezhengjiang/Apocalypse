#!/bin/sh
# Build the portable release — SFML, the game, and the package — inside an
# OLD-glibc base image, so the result runs on more than this machine.
#
# Usage:  tools/build_release.sh [dist-dir]
#
# Why an old base image at all: on a current distro the linker picks the
# default symbol versions from the installed libc/libm, so a binary built on
# Arch (glibc 2.44) references GLIBC_2.43 and refuses to start on Debian 12
# (2.36) or Ubuntu 24.04 (2.39) — with "version `GLIBC_2.43' not found",
# before any of our bundled libraries matter. Nothing in this repo causes
# that; it is purely where the compiler ran. The fix is the standard one
# (what manylinux does for Python wheels): compile against an old glibc, run
# everywhere newer.
#
# No distribution ships SFML 3 (Debian 13 has 2.6.2, Ubuntu 24.04 has
# 2.6.1), so SFML is built from source here too — pinned by version and
# checksum, not floating on a branch.
#
# Run it through tools/in_old_image.sh, which picks the image and mounts the
# repo; this script assumes it is already inside that image.
#
# Env knobs: REPO, SFML_VER, SFML_SHA, CMAKE_VER, JOBS, PKG_NAME.
set -eu

REPO=${REPO:-/repo}            # mounted read-write by in_old_image.sh
SFML_VER=${SFML_VER:-3.1.0}
SFML_SHA=${SFML_SHA:-91209a112c2bd0bc6f4ce0d5f3e413cfb48b57c0de59f5507dc81f71b1ad7a5c}
WORK=${WORK:-/tmp/build-release}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}

echo "== build_release: base image =="
. /etc/os-release
echo "   ${PRETTY_NAME:-unknown}  glibc $(ldd --version | head -1 | grep -oE '[0-9]+\.[0-9]+$')"

echo "== apt packages =="
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    build-essential cmake git pkg-config ca-certificates curl \
    python3 python3-pip \
    libx11-dev libxrandr-dev libxcursor-dev libxi-dev libxinerama-dev \
    libudev-dev libgl1-mesa-dev \
    libfreetype-dev libharfbuzz-dev libpng-dev \
    libopenal-dev libflac-dev libvorbis-dev libogg-dev >/dev/null
echo "   $(g++ --version | head -1)"

# SFML 3.1 requires CMake >= 3.28, but Ubuntu 22.04 ships 3.22 — and 22.04
# is the newest LTS whose glibc (2.35) is old enough to be worth building
# against. So CMake comes from PyPI, which carries Kitware's own binary
# rather than a distro rebuild. Pinned: an unpinned toolchain means the same
# commit builds differently next month.
#
# git is not optional either: SFML's Graphics module FetchContent-clones
# sheenbidi at configure time, and the base image ships without git — the
# failure reads like a CMake bug ("could not find git for clone") rather than
# a missing package.
#
# --break-system-packages exists only from pip 23.1; 22.04 ships 22.0, where
# the flag is a hard usage error. Probe rather than guess, since the failing
# invocation prints a whole usage block that reads like a real error.
CMAKE_VER=${CMAKE_VER:-3.31.6}
if python3 -m pip install --help 2>/dev/null | grep -q -- --break-system-packages; then
    PIP_FLAGS=--break-system-packages
else
    PIP_FLAGS=
fi
python3 -m pip install --quiet $PIP_FLAGS "cmake==${CMAKE_VER}"
hash -r
echo "   cmake $(cmake --version | head -1)"

echo "== SFML ${SFML_VER} =="
mkdir -p "$WORK"
cd "$WORK"
if [ ! -f "SFML-${SFML_VER}.tar.gz" ]; then
    curl -sSL --retry 5 --retry-all-errors \
        -o "SFML-${SFML_VER}.tar.gz" \
        "https://github.com/SFML/SFML/archive/refs/tags/${SFML_VER}.tar.gz"
fi
echo "$SFML_SHA  SFML-${SFML_VER}.tar.gz" | sha256sum -c -
rm -rf "SFML-${SFML_VER}"
tar xzf "SFML-${SFML_VER}.tar.gz"
cmake -S "SFML-${SFML_VER}" -B sfml-build \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/opt/sfml \
      -DBUILD_SHARED_LIBS=ON \
      -DSFML_BUILD_EXAMPLES=OFF -DSFML_BUILD_DOC=OFF \
      -DSFML_BUILD_TEST_SUITE=OFF -DSFML_BUILD_NETWORK=OFF \
      -DSFML_USE_SYSTEM_DEPS=ON
cmake --build sfml-build -j"$JOBS"
cmake --install sfml-build

echo "== game =="
cmake -S "$REPO" -B "$WORK/game-build" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/opt/sfml \
      -DAPOC_PORTABLE_RPATH=ON
cmake --build "$WORK/game-build" -j"$JOBS"

echo "== package =="
# Resolve a relative output dir against the REPO, not the CWD: this script
# cd'd into $WORK for the SFML build and never came back, so a bare "dist"
# would land in /tmp/build-release/dist — inside the container's writable
# layer, where the host's `ls dist/*.tar.gz` cannot see it. Absolute paths
# pass through untouched, so /repo/dist keeps working too.
OUT=${1:-dist}
case "$OUT" in
    /*) ;;
    *) OUT="$REPO/$OUT" ;;
esac
python3 -m pip install --quiet $PIP_FLAGS fonttools
# The name is NOT defaulted here: with --name absent, make_portable.py derives
# Apocalypse-<git describe>-linux-x86_64, which is what the README documents.
# Forwarding PKG_NAME only when the caller pinned it (release.yml pins the
# stable, versionless name so releases/latest/download/<name> never rots)
# keeps a locally built package carrying its version instead of collapsing
# to the unversioned Apocalypse-linux-x86_64.
set -- --bin "$WORK/game-build/Apocalypse" --out "$OUT"
if [ -n "${PKG_NAME:-}" ]; then
    set -- "$@" --name "$PKG_NAME"
fi
# make_portable.py calls git describe for the version it prints in
# README.txt (and for the package name when PKG_NAME is unset). git refuses
# a checkout owned by another uid — which is exactly what this container
# sees, root over the runner's files under docker — and the probe then
# silently falls back to "dev", putting a fake version on a tagged release.
# The exemption is scoped to this one repo, inside a container that is
# discarded when this command exits.
git config --global --add safe.directory "$REPO" >/dev/null 2>&1 || true
python3 "$REPO/tools/make_portable.py" "$@"

echo "== build_release: done =="
