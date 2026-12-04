#!/bin/sh
# Run a command inside the old-glibc base image with the repo mounted.
#
# Usage:  tools/in_old_image.sh <image> <script-to-run> [args...]
#         tools/in_old_image.sh ubuntu:22.04 tools/build_release.sh
#         APOC_RUNTIME=docker tools/in_old_image.sh ...   # pin the runtime
#
# Why this exists: the release must be compiled against an old glibc (see
# build_release.sh), which means the build cannot run on the developer's own
# distro. This wrapper is the only place that knows about the container
# runtime — it auto-detects podman (rootless, preferred) or docker, mounts
# the repo at /repo, and keeps the build tree outside the mount so CMake's
# file watching does not fight the overlay.
set -eu

IMAGE=${1:?usage: in_old_image.sh <image> <script> [args...]}
shift

RUNTIME=${APOC_RUNTIME:-}
if [ -z "$RUNTIME" ]; then
    if command -v podman >/dev/null 2>&1; then
        RUNTIME=podman
    elif command -v docker >/dev/null 2>&1; then
        RUNTIME=docker
    else
        echo "in_old_image.sh: neither podman nor docker is available" >&2
        exit 1
    fi
fi
command -v "$RUNTIME" >/dev/null 2>&1 || {
    echo "in_old_image.sh: APOC_RUNTIME=$RUNTIME is not on PATH" >&2
    exit 1
}

REPO=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

# Forward the knobs build_release.sh documents (its header lists them).
# Neither docker nor podman inherits this shell's environment, so a PKG_NAME
# pinned by release.yml used to DIE at this boundary: make_portable.py never
# saw --name, fell back to git describe, and that in turn failed under
# docker's root-over-checkout uid mismatch ("dubious ownership") — so a v*
# tag would have shipped an asset named Apocalypse-dev-linux-x86_64. The
# bare `-e VAR` form copies each knob from THIS environment; unset knobs
# stay absent, and every default in build_release.sh is written
# `${VAR:-...}`, so an empty value is equally harmless. The tokens are
# fixed literals (no values), which is why word-splitting them is safe.
ENV_ARGS=
for var in PKG_NAME WORK JOBS SFML_VER SFML_SHA CMAKE_VER; do
    ENV_ARGS="$ENV_ARGS -e $var"
done

# The build tree lives on the host (not in the container's writable layer)
# so a re-run reuses it; /tmp inside is used for the SFML build instead.
# shellcheck disable=SC2086  # $ENV_ARGS is literals only, see above.
exec "$RUNTIME" run --rm \
    -v "$REPO:/repo:rw" \
    -e REPO=/repo \
    $ENV_ARGS \
    -w /repo \
    "$IMAGE" \
    sh "$@"
