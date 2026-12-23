#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the audited source in an official native Tumbleweed environment.
# Usage: build-rpm.sh <exported-source-dir> <output-dir>
set -euo pipefail
export LC_ALL=C
if (( $# != 2 )); then
    echo "Usage: $0 <exported-source-dir> <output-dir>" >&2
    exit 2
fi
src=$(realpath -- "$1")
mkdir -p -- "$2"
out=$(realpath -- "$2")
spec_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
version=$(sed -nE 's/^project\(KConvert VERSION ([0-9.]+) LANGUAGES CXX\)$/\1/p' "$src/CMakeLists.txt")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid source version: $version" >&2; exit 1; }
if [[ -n "${KCONVERT_EXPECT_VERSION:-}" && "$version" != "$KCONVERT_EXPECT_VERSION" ]]; then
    echo "Expected v$KCONVERT_EXPECT_VERSION source, got $version" >&2; exit 1
fi
[[ -f "$src/LICENSE" && -f "$src/src/backends/pdf_pages_main.cpp" ]] || { echo 'Incomplete source export' >&2; exit 1; }
# shellcheck source=/dev/null
source /etc/os-release
[[ "$ID" == opensuse-tumbleweed && "$VERSION_ID" =~ ^[0-9]{8}$ ]] || { echo 'Build only in openSUSE Tumbleweed' >&2; exit 1; }
[[ "$(uname -m)" == x86_64 ]] || { echo 'This release job targets x86_64' >&2; exit 1; }
work=$(mktemp -d "$out/.kconvert-rpm-build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}
cp -- "$spec_dir/kconvert.spec" "$work/SPECS/kconvert.spec"
tar_opts=(--sort=name --owner=0 --group=0 --numeric-owner)
if [[ "${SOURCE_DATE_EPOCH:-}" =~ ^[0-9]+$ ]]; then
    tar_opts+=(--mtime="@${SOURCE_DATE_EPOCH}")
fi
# The caller supplies a clean export of the exact source tag, not a local build tree.
tar "${tar_opts[@]}" --exclude=./.git --exclude=./build --exclude=./dist \
  --transform="s,^\\.,kconvert-$version," -C "$src" -cf - . |
  gzip -n > "$work/SOURCES/kconvert-$version.tar.gz"

mesh_args=()
if pkg-config --exists 'lib3mf >= 2.0' libzip; then
    mesh_args+=(--with mesh3mf)
fi
export KCONVERT_BUILD_JOBS="${KCONVERT_BUILD_JOBS:-1}"
[[ "$KCONVERT_BUILD_JOBS" =~ ^[1-9][0-9]*$ ]] || exit 2
rpmbuild -ba --define "_topdir $work" --define "kconvert_snapshot $VERSION_ID" --define "kconvert_version $version" \
    --define "_buildhost opensuse-tumbleweed-x86_64" \
    "${mesh_args[@]}" "$work/SPECS/kconvert.spec"
binary="$work/RPMS/x86_64/kconvert-$version-1.tw$VERSION_ID.x86_64.rpm"
source_rpm="$work/SRPMS/kconvert-$version-1.tw$VERSION_ID.src.rpm"
[[ -s "$binary" && -s "$source_rpm" ]]
rpm -K "$binary"
install -m 0644 "$binary" "$out/"
install -m 0644 "$source_rpm" "$out/"
rpm -qp --qf '%{NAME} %{VERSION}-%{RELEASE} %{ARCH}\n' "$binary"
rpm -qpR "$binary"
