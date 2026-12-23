#!/bin/sh
# Builds build/tanglewood.3dsx in devkitPro's official container.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
[ -e "$root/TANGLEWOOD/bigevilframework" ] || { echo "The original source is missing. Get it with: git submodule update --init" >&2; exit 1; }
docker=docker
command -v docker >/dev/null 2>&1 || docker="flatpak-spawn --host docker"   # inside a Flatpak IDE
exec $docker run --rm --user "$(id -u):$(id -g)" -v "$root:/src:z" -w /src/port devkitpro/devkitarm:latest make -j"$(nproc)" "$@"
