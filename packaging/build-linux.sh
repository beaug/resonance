#!/bin/bash
# Run in a clean source checkout on the target OS after installing build dependencies.
set -euo pipefail
cd "$(dirname "$0")/.."
source /etc/os-release
out="$PWD/dist"
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case "$ID" in
    arch)
        version=$(sed -n 's/^project(Resonance VERSION \([^ ]*\) .*/\1/p' CMakeLists.txt)
        archive="$work/resonance-pedalboard-$version.tar.gz"
        tar --transform='s,^,source/,' -czf "$archive" CMakeLists.txt LICENSE \
            *.cpp *.h check-scarlett.py test_scarlett.py packaging
        hash=$(sha256sum "$archive" | cut -d' ' -f1)
        sed -e "s/@VERSION@/$version/g" -e "s/@CHECKSUM@/$hash/g" \
            packaging/PKGBUILD.in > "$work/PKGBUILD"
        (cd "$work" && PACKAGER="Resonance Project" makepkg --noconfirm)
        cp "$work"/resonance-pedalboard-*.pkg.tar.zst "$out/"
        ;;
    debian|ubuntu|pop|fedora)
        format=DEB
        copyright=ON
        if [[ "$ID" == fedora ]]; then format=RPM; copyright=OFF; fi
        cmake -S . -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
            -DRESONANCE_DEBIAN_COPYRIGHT="$copyright"
        cmake --build "$work/build" --parallel "${JOBS:-4}"
        ctest --test-dir "$work/build" --output-on-failure --timeout 90
        cpack -G "$format" --config "$work/build/CPackConfig.cmake" -B "$work/pkg"
        if [[ "$format" == RPM ]]; then
            cp "$work/pkg"/resonance-pedalboard-*.rpm "$out/"
        else
            package=("$work/pkg"/resonance-pedalboard_*.deb)
            target="$ID$VERSION_ID"
            if [[ "$ID" == pop ]]; then target="ubuntu$VERSION_ID"; fi
            cp "${package[0]}" "$out/$(basename "${package[0]}" .deb)-$target.deb"
        fi
        ;;
    *) echo "Unsupported build host: $ID" >&2; exit 1 ;;
esac
