#!/bin/bash
# Check a native installation inside a disposable build container.
set -euo pipefail
app=/usr/lib/resonance-pedalboard
if [[ -f /etc/debian_version ]]; then
    cmp LICENSE /usr/share/doc/resonance-pedalboard/copyright
else
    cmp LICENSE /usr/share/licenses/resonance-pedalboard/LICENSE
fi
cmp check-scarlett.py "$app/check-scarlett.py"
test -r /usr/share/icons/hicolor/scalable/apps/resonance-pedalboard.svg
desktop-file-validate /usr/share/applications/resonance-pedalboard.desktop
for program in pw-jack pw-dump pw-loopback python3 amixer resonance-pedalboard; do
    command -v "$program"
done
deps=$(pw-jack ldd "$app/resonance")
if grep 'not found' <<<"$deps"; then exit 1; fi
grep 'libjack.so.0 =>' <<<"$deps"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp" QT_QPA_PLATFORM=offscreen XDG_RUNTIME_DIR="$tmp"
export XDG_CONFIG_HOME="$tmp/config" XDG_CACHE_HOME="$tmp/cache" XDG_DATA_HOME="$tmp/data"
export PIPEWIRE_REMOTE="$tmp/no-server"
status=0
timeout 3s resonance-pedalboard || status=$?
if [[ $status != 124 ]]; then
    echo "Application exited during the launch check (status $status)" >&2
    exit 1
fi
echo "Installed application launched successfully."
