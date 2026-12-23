#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Native Arch package from a pinned, supplied release archive.
# Usage: build.sh SOURCE_ARCHIVE VERSION SOURCE_COMMIT SHA256 OUTPUT_DIR
# Run as an ordinary user with dependencies already installed. No sudo.
set -euo pipefail
export LC_ALL=C
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
[[ $# == 5 ]] || { echo 'Usage: build.sh SOURCE_ARCHIVE VERSION SOURCE_COMMIT SHA256 OUTPUT_DIR' >&2; exit 1; }
(( EUID != 0 )) || { echo 'makepkg must run as an unprivileged user' >&2; exit 1; }
archive=$(realpath -- "$1"); version=$2; commit=$3; digest=$4; output=$(realpath -m -- "$5")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && "$commit" =~ ^[0-9a-f]{40}$ && "$digest" =~ ^[0-9a-f]{64}$ ]]
[[ "$(sha256sum "$archive" | cut -d' ' -f1)" == "$digest" ]]
[[ "$(uname -m)" == x86_64 ]] || { echo 'This recipe is for native x86_64 only.' >&2; exit 1; }

# Conservatively record the actual build ABI floors, not the current user's
# source-build minimum. A rolling Arch image may contain newer Qt/KF6 libs.
version_of() {
  local v
  v=$(pacman -Q "$1" | awk '{print $2}')
  v=${v%-*}
  [[ "$v" =~ ^[A-Za-z0-9.+:_~-]+$ ]] || { echo "Unexpected package version: $1" >&2; exit 1; }
  printf '%s' "$v"
}
qt=$(version_of qt6-base)
kio=$(version_of kio)
kc=$(version_of kcoreaddons)
lib3mf=$(version_of lib3mf)
zxing=$(version_of zxing-cpp)
glibc=$(version_of glibc)
stdcpp=$(version_of libstdc++)
libzip=$(pacman -Qi libzip | sed -nE 's/^Provides[[:space:]]*:[[:space:]]*(libzip\.so=[0-9]+-[0-9]+).*/\1/p')
[[ "$libzip" =~ ^libzip\.so=[0-9]+-[0-9]+$ ]] || { echo 'Cannot determine libzip ABI provider.' >&2; exit 1; }

url_line='# No public source URL supplied.'
if [[ -n "${KCONVERT_UPSTREAM_URL:-}" ]]; then
  [[ "$KCONVERT_UPSTREAM_URL" =~ ^https://github\.com/[A-Za-z0-9][A-Za-z0-9-]*/[A-Za-z0-9][A-Za-z0-9_.-]*$ ]] || {
    echo 'Unexpected upstream URL' >&2; exit 1; }
  url_line="url='$KCONVERT_UPSTREAM_URL'"
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/kconvert-arch-release.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/home" "$tmp/out" "$tmp/work" "$tmp/sources" "$output"
sed -e "s|@VERSION@|$version|g" \
    -e "s|@SOURCE_COMMIT@|$commit|g" \
    -e "s|@SOURCE_SHA256@|$digest|g" \
    -e "s|@URL_LINE@|$url_line|g" \
    -e "s|@QT_MIN@|$qt|g" \
    -e "s|@KIO_MIN@|$kio|g" \
    -e "s|@KCOREADDONS_MIN@|$kc|g" \
    -e "s|@LIB3MF_MIN@|$lib3mf|g" \
    -e "s|@ZXING_MIN@|$zxing|g" \
    -e "s|@GLIBC_MIN@|$glibc|g" \
    -e "s|@LIBSTDCPP_MIN@|$stdcpp|g" \
    -e "s|@LIBZIP_ABI@|$libzip|g" \
    "$here/PKGBUILD.in" > "$tmp/PKGBUILD"
cp -- "$archive" "$tmp/KConvert-$version-source.tar.gz"
cd "$tmp"
export HOME="$tmp/home" XDG_CONFIG_HOME="$tmp/home/config" XDG_CACHE_HOME="$tmp/home/cache" XDG_DATA_HOME="$tmp/home/data"
export PKGDEST="$tmp/out" BUILDDIR="$tmp/work" SRCDEST="$tmp/sources"
export CMAKE_BUILD_PARALLEL_LEVEL="${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
export PACKAGER="${KCONVERT_PACKAGER:-KConvert Contributors <maintainers@kconvert.invalid>}"
makepkg --printsrcinfo > "$output/arch-package.SRCINFO"
cp -- PKGBUILD "$output/arch-PKGBUILD"
makepkg --cleanbuild --clean --noconfirm
name="kconvert-$version-1-x86_64.pkg.tar.zst"
test -f "$tmp/out/$name"
install -m 644 -- "$tmp/out/$name" "$output/$name"
{
  pacman -Qip "$output/$name"
  pacman -Qlp "$output/$name"
} > "$output/arch-package-inspection.txt"
if command -v namcap >/dev/null; then
  namcap "$output/$name" > "$output/arch-namcap.txt"
fi
mkdir "$tmp/stage"
bsdtar -xf "$output/$name" -C "$tmp/stage"
for executable in kconvert kconvert-pdf-pages kconvert-image-pdf kconvert-pdf-text kconvert-pdf-tools kconvert-mesh3mf; do
  test -x "$tmp/stage/usr/bin/$executable"
  if ldd "$tmp/stage/usr/bin/$executable" | grep 'not found'; then
    echo "Missing runtime library: $executable" >&2; exit 1
  fi
done
test "$(find "$tmp/stage/usr/share/kio/servicemenus" -type f -name 'org.kconvert.KConvert-*.desktop' -executable | wc -l)" -eq 28
ldd "$tmp/stage/usr/bin/kconvert" | grep -i 'libzxing' >/dev/null
desktop-file-validate "$tmp/stage/usr/share/applications/org.kconvert.KConvert.desktop"
QT_QPA_PLATFORM=offscreen "$tmp/stage/usr/bin/kconvert" --version | grep -Fx "KConvert $version"
# Separate precompiled /usr payload for a future binary package recipe.
# Exclude pacman transaction metadata; do not imply cross-distro portability.
epoch=${SOURCE_DATE_EPOCH:-0}
[[ "$epoch" =~ ^[0-9]+$ ]]
prebuilt="$output/KConvert-$version-arch-x86_64-bin.tar.gz"
tar --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
    -C "$tmp/stage" -cf - usr | gzip -n > "$prebuilt"
printf 'Native Arch package verified: %s\n' "$output/$name"
printf 'Arch-only binary payload: %s\n' "$prebuilt"
