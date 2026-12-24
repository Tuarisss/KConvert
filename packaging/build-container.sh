#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Disposable official distro container ONLY. Installs build dependencies and the
# resulting package for testing; never run it on a normal workstation.
set -euo pipefail
[[ ${KCONVERT_RELEASE_CONTAINER:-} == yes && -f /.dockerenv && $EUID == 0 ]] || {
  echo 'Run only in the disposable GitHub release Docker container.' >&2; exit 2; }
flavor=${1:?Distribution flavor required}
version=${KCONVERT_VERSION:?}; commit=${KCONVERT_SOURCE_SHA:?}; digest=${KCONVERT_SOURCE_SHA256:?}
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && "$commit" =~ ^[0-9a-f]{40}$ && "$digest" =~ ^[0-9a-f]{64}$ ]]
archive="/input/KConvert-$version-source.tar.gz"
[[ "$(sha256sum "$archive" | cut -d' ' -f1)" == "$digest" ]]
mkdir -p /work/source /work/out /out
# The input archive is produced by git archive from the selected source SHA.
tar -xf "$archive" -C /work/source
src="/work/source/KConvert-$version"
test -f "$src/CMakeLists.txt"
export LC_ALL=C LANG=C KCONVERT_BUILD_JOBS=2 CMAKE_BUILD_PARALLEL_LEVEL=2
export DEBIAN_FRONTEND=noninteractive
case "$flavor" in
  arch)
    pacman -Syu --noconfirm --needed base-devel cmake ninja qt6-base kio extra-cmake-modules \
      imagemagick ffmpeg poppler qpdf ghostscript qrencode lib3mf libzip zxing-cpp desktop-file-utils dbus namcap
    useradd -m builder
    chown -R builder:builder /work/out
    runuser -u builder -- env KCONVERT_PACKAGER="${KCONVERT_PACKAGER:-KConvert Contributors <maintainers@kconvert.invalid>}" \
      KCONVERT_UPSTREAM_URL="${KCONVERT_UPSTREAM_URL:-}" CMAKE_BUILD_PARALLEL_LEVEL=2 \
      SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:?}" bash /recipes/arch/build.sh \
      "$archive" "$version" "$commit" "$digest" /work/out
    pacman -U --noconfirm /work/out/kconvert-*.pkg.tar.zst
    pacman -Q > /out/installed-packages.txt
    ;;
  debian13|ubuntu26.04)
    apt-get update
    apt-get -o Acquire::Retries=2 -o Dpkg::Use-Pty=0 --no-install-recommends -y install \
      build-essential cmake ninja-build qt6-base-dev libkf6kio-dev extra-cmake-modules \
      pkg-config desktop-file-utils dbus-daemon ffmpeg imagemagick poppler-utils qpdf ghostscript qrencode libzxing-dev
    bash /recipes/debian/build-deb.sh "$src" /work/out "$flavor"
    apt-get --no-install-recommends -y install /work/out/kconvert_*.deb
    dpkg-query -W > /out/installed-packages.txt
    ;;
  fedora44)
    . /etc/os-release
    [[ "$ID:$VERSION_ID" == fedora:44 ]]
    bash /recipes/fedora/install-build-deps.sh
    bash /recipes/fedora/build-rpm.sh "$src" /work/out
    rpm -U /work/out/kconvert-*.fc44.x86_64.rpm
    rpm -qa | sort > /out/installed-packages.txt
    ;;
  tumbleweed)
    zypper --non-interactive refresh
    zypper --non-interactive install gcc-c++ cmake ninja qt6-base-devel kf6-kio-devel \
      rpm-build desktop-file-utils dbus-1 poppler-tools ImageMagick qpdf ghostscript qrencode libzip-devel zxing-cpp-devel pkgconf
    bash /recipes/tumbleweed/build-rpm.sh "$src" /work/out
    rpm -U /work/out/kconvert-*.tw*.x86_64.rpm
    rpm -qa | sort > /out/installed-packages.txt
    ;;
  *) echo "Unsupported distribution: $flavor" >&2; exit 2 ;;
esac
# Actual system-package installation in the disposable container. The source
# tests already exercise KFileItemActions and exact menu argv; this verifies
# the package really delivered the executable and persistent service files.
for executable in kconvert kconvert-pdf-pages kconvert-image-pdf kconvert-pdf-text kconvert-pdf-tools; do
  test -x "/usr/bin/$executable"
  if ldd "/usr/bin/$executable" | grep 'not found'; then exit 1; fi
done
if [[ -x /usr/bin/kconvert-mesh3mf ]]; then
  if ldd /usr/bin/kconvert-mesh3mf | grep 'not found'; then exit 1; fi
fi
test "$(find /usr/share/kio/servicemenus -type f -executable -name 'org.kconvert.KConvert-*.desktop' | wc -l)" -eq 28
ldd /usr/bin/kconvert | grep -i 'libzxing' >/dev/null || { echo 'Native package lacks compiled QR/barcode support.' >&2; exit 1; }
desktop-file-validate /usr/share/applications/org.kconvert.KConvert.desktop
test -s /usr/share/metainfo/org.kconvert.KConvert.metainfo.xml
test -s /usr/share/icons/hicolor/scalable/apps/org.kconvert.KConvert.svg
# Run a no-notification headless strict-size conversion as a fresh user session.
useradd -m kconvert-smoke
smoke=$(mktemp -d /work/kconvert-smoke.XXXXXXXX)
chown -R kconvert-smoke:kconvert-smoke "$smoke"
install -d -m 700 -o kconvert-smoke -g kconvert-smoke "$smoke/runtime"
cat > "$smoke/image.ppm" <<'PPM'
P3
3 3
255
255 0 0 0 255 0 0 0 255
255 255 0 0 255 255 255 0 255
0 0 0 128 128 128 255 255 255
PPM
original=$(sha256sum "$smoke/image.ppm" | cut -d' ' -f1)
runuser -u kconvert-smoke -- env HOME="$smoke" XDG_CONFIG_HOME="$smoke/config" XDG_DATA_HOME="$smoke/data" \
  XDG_CACHE_HOME="$smoke/cache" XDG_RUNTIME_DIR="$smoke/runtime" QT_QPA_PLATFORM=offscreen \
  /usr/bin/kconvert --version | grep -Fx "KConvert $version"
runuser -u kconvert-smoke -- env HOME="$smoke" XDG_CONFIG_HOME="$smoke/config" XDG_DATA_HOME="$smoke/data" \
  XDG_CACHE_HOME="$smoke/cache" XDG_RUNTIME_DIR="$smoke/runtime" QT_QPA_PLATFORM=offscreen \
  timeout 60s /usr/bin/kconvert --headless --format image:jpeg --target-bytes 50000 -- "$smoke/image.ppm"
test -s "$smoke/image.jpg"
test "$(stat -c %s "$smoke/image.jpg")" -le 50000
[[ "$(sha256sum "$smoke/image.ppm" | cut -d' ' -f1)" == "$original" ]]
# Release output is copied only after the actual build and installed
# package smoke succeed. Logs remain in the job output if the build fails.
cp -a /work/out/. /out/
{
  printf 'Source SHA: %s\nSource archive SHA-256: %s\n' "$commit" "$digest"
  printf 'Target: %s\nArchitecture: %s\n' "$flavor" "$(uname -m)"
  cat /etc/os-release
  printf '\nCMake: %s\nCompiler: %s\n' "$(cmake --version | head -n1)" "$(c++ --version | head -n1)"
  printf 'Native QR/barcode support: included (ZXing-C++)\n'
  printf 'Native 3MF helper: '; if [[ -x /usr/bin/kconvert-mesh3mf ]]; then echo included; else echo unavailable; fi
  printf 'Package installation: PASS\nFresh-user version and JPEG target-size smoke: PASS\nInstalled KIO service files and desktop launcher: PASS\n'
  printf 'Physical Plasma desktop session: not tested in container\n'
} > /out/BUILD-ENV.txt
