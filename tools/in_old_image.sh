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

# The build tree lives on the host (not in the container's writable layer)
# so a re-run reuses it; /tmp inside is used for the SFML build instead.
exec "$RUNTIME" run --rm \
    -v "$REPO:/repo:rw" \
    -e REPO=/repo \
    -w /repo \
    "$IMAGE" \
    sh "$@"
