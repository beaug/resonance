#!/bin/sh
# Build a local installer for the current Pop!_OS architecture.
set -eu
umask 022
cd "$(dirname "$0")"
cmake -S . -B build/deb -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build/deb --target resonance -j "${JOBS:-2}"
out=$(mktemp -d "$PWD/build/deb/package.XXXXXX")
cpack -G DEB --config build/deb/CPackConfig.cmake -B "$out"
mkdir -p dist
install -m 644 "$out"/resonance-pedalboard_*.deb dist/
printf 'Installer: %s/dist/%s\n' "$PWD" "$(basename "$out"/*.deb)"
