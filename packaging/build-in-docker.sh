#!/bin/bash
# Export the committed tree only. Build and test in disposable containers.
set -euo pipefail
cd "$(dirname "$0")/.."
case "${1:-}" in
    arch)     image=archlinux:base-devel; runtime=archlinux:base ;;
    fedora)   image=fedora:45; runtime=$image ;;
    debian)   image=debian:trixie-slim; runtime=$image ;;
    ubuntu)   image=ubuntu:24.04; runtime=$image ;;
    *) echo "Usage: $0 arch|fedora|debian|ubuntu" >&2; exit 2 ;;
esac
work=$(mktemp -d)
containers=()
cleanup() {
    if (( ${#containers[@]} )); then docker rm -f "${containers[@]}" >/dev/null || true; fi
    rm -rf "$work"
}
trap cleanup EXIT
builder=$(docker run -d "$image" sleep 3600)
containers+=("$builder")
docker exec "$builder" mkdir /src
git archive HEAD | docker cp - "$builder:/src/"
docker exec -i "$builder" bash -se <<'BUILD'
source /etc/os-release
case "$ID" in
    arch)
        pacman -Syu --needed --noconfirm cmake qt6-base qt6-svg qt6-wayland libsndfile \
            pipewire-jack alsa-utils python ttf-dejavu ;;
    fedora)
        dnf -y --setopt=install_weak_deps=False install gcc-c++ make cmake qt6-qtbase-devel \
            qt6-qtsvg qt6-qtwayland libsndfile-devel pipewire-jack-audio-connection-kit \
            pipewire-utils python3 alsa-utils rpm-build ;;
    debian|ubuntu)
        export DEBIAN_FRONTEND=noninteractive
        apt-get update
        apt-get install -y --no-install-recommends build-essential cmake pkg-config file \
            qt6-base-dev qt6-qpa-plugins libqt6svg6 qt6-wayland libsndfile1-dev pipewire-jack \
            pipewire-bin libjack-jackd2-0 python3 alsa-utils ca-certificates fonts-dejavu-core ;;
esac
useradd -m builder
chown -R builder:builder /src
BUILD
docker exec -u builder -w /src -e JOBS="${JOBS:-4}" "$builder" bash packaging/build-linux.sh
docker cp "$builder:/src/dist/." "$work/"
testhost=$(docker run -d "$runtime" sleep 1800)
containers+=("$testhost")
docker exec "$testhost" mkdir /pkg
docker cp "$work/." "$testhost:/pkg/"
git archive HEAD LICENSE check-scarlett.py packaging/test-installed.sh | docker cp - "$testhost:/pkg/"
docker exec -i -w /pkg "$testhost" bash -se <<'INSTALL'
source /etc/os-release
case "$ID" in
    arch)
        pacman -Syu --noconfirm --needed desktop-file-utils diffutils ttf-dejavu
        pacman -U --noconfirm ./*.pkg.tar.zst
        pacman -Qkk resonance-pedalboard ;;
    fedora)
        dnf -y --setopt=install_weak_deps=False install desktop-file-utils diffutils ./*.rpm
        rpm -V resonance-pedalboard ;;
    debian|ubuntu)
        export DEBIAN_FRONTEND=noninteractive
        apt-get update
        apt-get install -y --no-install-recommends desktop-file-utils fonts-dejavu-core ./*.deb
        dpkg -V resonance-pedalboard ;;
esac
INSTALL
docker exec -u 1000:1000 -w /pkg "$testhost" bash packaging/test-installed.sh
mkdir -p dist
cp "$work"/resonance-pedalboard* dist/
