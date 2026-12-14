#!/usr/bin/env bash
# Build the PS3 app inside the ps3dev toolchain container.
# Usage (from Git Bash):  docker/build.sh [make targets...]   e.g. docker/build.sh  |  docker/build.sh pkg  |  docker/build.sh clean
# The image (docker/Dockerfile) is built on first use. zeldin/ps3dev-docker has no amd64 build,
# so it is based on hldtux/ps3dev with NVIDIA's Cg library added for the shader compiler.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
IMAGE="${PS3DEV_IMAGE:-moonlight-ps3-build:latest}"
if [ -z "${PS3DEV_IMAGE:-}" ] && ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  docker build -t "$IMAGE" "$HERE"
fi
ROOT="$(cd "$HERE/.." && pwd -W 2>/dev/null || pwd)"
MSYS_NO_PATHCONV=1 docker run --rm -v "$ROOT:/src" -w /src "$IMAGE" \
  bash -lc 'export PS3DEV=${PS3DEV:-/usr/local/ps3dev}; export PSL1GHT=${PSL1GHT:-$PS3DEV}; export PATH=$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin; if [ "${1:-}" != clean ]; then make -s -f ports/ps3/third_party.mk -j8 || exit 1; fi; make "$@"' make "$@"
