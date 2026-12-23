#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build inside an official Debian 13 or Ubuntu 26.04 build container/rootfs.
# The caller installs development/test dependencies; this script never invokes sudo.
set -euo pipefail
src=$(realpath -- "${1:?Usage: build-deb.sh SOURCE_DIR OUTPUT_DIR debian13|ubuntu26.04}")
out=$(realpath -m -- "${2:?Output directory is required}")
flavor="${3:?Distribution flavor is required}"
case "$flavor" in debian13|ubuntu26.04) ;; *) echo "Unsupported ABI target: $flavor" >&2; exit 2 ;; esac
. /etc/os-release
case "$flavor:$ID:$VERSION_ID" in debian13:debian:13|ubuntu26.04:ubuntu:26.04) ;; *)
    echo "Build root OS $ID $VERSION_ID does not match $flavor" >&2; exit 2 ;; esac
version=$(sed -nE 's/^project\(KConvert VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES CXX\)$/\1/p' "$src/CMakeLists.txt")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid project version" >&2; exit 2; }
arch=$(dpkg --print-architecture)
[[ "$arch" = amd64 ]] || { echo "Only amd64 is tested by this recipe" >&2; exit 2; }
debversion="$version-1~$flavor"
maintainer="${DEB_MAINTAINER:-KConvert Contributors <maintainers@kconvert.invalid>}"
[[ "$maintainer" != *$'\n'* && "$maintainer" != *$'\r'* && "$maintainer" = *'<'*'>' ]] || { echo "Invalid Maintainer field" >&2; exit 2; }
if [[ "$maintainer" = *'@kconvert.invalid>' ]]; then
    echo "Using a placeholder Maintainer contact; set DEB_MAINTAINER to a public project contact before an official release." >&2
fi
jobs="${KCONVERT_BUILD_JOBS:-1}"
[[ "$jobs" =~ ^[1-9][0-9]*$ ]] || { echo "Invalid KCONVERT_BUILD_JOBS" >&2; exit 2; }
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(stat -c %Y "$src/CMakeLists.txt")}"
export LC_ALL=C.UTF-8 LANG=C.UTF-8
mkdir -p "$out"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/kconvert-deb-build.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
build="$tmp/build"
stage="$tmp/package"
mkdir -p "$stage/DEBIAN"
cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_TESTING=OFF
cmake --build "$build" --parallel "$jobs"
QT_QPA_PLATFORM=offscreen "$build/kconvert" --version
DESTDIR="$stage" cmake --install "$build" --prefix /usr
# Derive hard ELF library dependencies from the actual binaries and target distro.
mkdir -p "$tmp/debian"
cat > "$tmp/debian/control" <<CONTROL
Source: kconvert
Section: utils
Priority: optional
Maintainer: $maintainer
Standards-Version: 4.7.0

Package: kconvert
Architecture: any
Description: local KDE file conversion and compression utility
CONTROL
for exe in kconvert kconvert-pdf-pages kconvert-image-pdf kconvert-pdf-text kconvert-pdf-tools; do
    [[ -x "$stage/usr/bin/$exe" ]] || { echo "Missing required executable: $exe" >&2; exit 1; }
done
declare -a elf_args=()
for bin in "$stage"/usr/bin/kconvert*; do
    [[ -f "$bin" && -x "$bin" ]] || continue
    strip --strip-unneeded "$bin"
    elf_args+=("-e$bin")
done
(( ${#elf_args[@]} >= 5 )) || { echo "Application or a required document/image helper is missing" >&2; exit 1; }
shlibs=$(cd "$tmp" && dpkg-shlibdeps -O "${elf_args[@]}")
deps=$(printf '%s\n' "$shlibs" | sed -n 's/^shlibs:Depends=//p')
[[ -n "$deps" ]] || { echo "Could not derive shared library dependencies" >&2; exit 1; }
# Qt display platform plugins are dynamically loaded (not visible to ELF analysis).
deps="$deps, qt6-qpa-plugins, kio6"
mkdir -p "$stage/usr/share/doc/kconvert"
install -m 644 "$src/LICENSE" "$stage/usr/share/doc/kconvert/COPYING"
gzip -n -9 < "$src/README.md" > "$stage/usr/share/doc/kconvert/README.md.gz"
cat > "$stage/usr/share/doc/kconvert/copyright" <<'COPYRIGHT'
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: KConvert
Files: *
Copyright: KConvert Contributors
License: GPL-3+
 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.
 .
 On Debian and Ubuntu systems, the full text of the GNU GPL version 3
 is available at /usr/share/common-licenses/GPL-3.
COPYRIGHT
{
    printf 'kconvert (%s) unstable; urgency=medium\n\n' "$debversion"
    printf '  * Native KConvert %s release for %s amd64.\n\n' "$version" "$flavor"
    printf ' -- %s  %s\n' "$maintainer" "$(date -u -d "@$SOURCE_DATE_EPOCH" -R)"
} | gzip -n -9 > "$stage/usr/share/doc/kconvert/changelog.Debian.gz"
size=$(du -sk "$stage" | cut -f 1)
cat > "$stage/DEBIAN/control" <<CONTROL
Package: kconvert
Version: $debversion
Architecture: $arch
Maintainer: $maintainer
Section: utils
Priority: optional
Installed-Size: $size
Depends: $deps
Recommends: imagemagick, ffmpeg, poppler-utils
Suggests: libreoffice, blender, dcraw, dolphin, qpdf, ghostscript, qrencode
Description: local file conversion and compression for KDE Plasma and Dolphin
 KConvert offers native Qt 6 batch conversion and strict size-target
 compression through KDE context menus and an options dialog.
 Original files are preserved. Supported formats depend on installed
 conversion engines. All operations run locally.
CONTROL
find "$stage" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
artifact="$out/kconvert_${debversion}_${arch}.deb"
dpkg-deb --root-owner-group --build -Zxz "$stage" "$artifact"
dpkg-deb --info "$artifact"
dpkg-deb --contents "$artifact"
{
    printf 'Source SHA: %s\n' "${KCONVERT_SOURCE_SHA:-not-specified}"
    printf 'Package: %s\n' "$(basename "$artifact")"
    printf 'Distribution: %s\n' "$PRETTY_NAME"
    printf 'CMake: %s\n' "$(cmake --version | head -1)"
    printf 'Compiler: %s\n' "$(c++ --version | head -1)"
    dpkg-query -W qt6-base-dev libkf6kio-dev 2>/dev/null || true
    if [[ -x "$stage/usr/bin/kconvert-mesh3mf" ]]; then
        printf 'Native 3MF helper: included\n'
    else
        printf 'Native 3MF helper: not included (requires official lib3mf >= 2 and libzip development packages)\n'
    fi
    printf 'Public source build: version smoke passed\n'
    printf 'Depends: %s\n' "$deps"
    sha256sum "$artifact"
} > "$out/kconvert_${debversion}_${arch}.provenance.txt"
printf 'Built: %s\n' "$artifact"
