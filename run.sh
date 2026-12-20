#!/bin/sh
set -eu
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target resonance -j 2
export PIPEWIRE_LATENCY="${PIPEWIRE_LATENCY:-128/48000}"
if [ "${1:-}" = "--scarlett" ]; then
    exec python3 ./check-scarlett.py --play
fi
exec pw-jack ./build/resonance "$@"
