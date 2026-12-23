#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build inside the matching official Fedora release image; no sudo.
# Usage: build-rpm.sh SOURCE_DIR OUTPUT_DIR
set -euo pipefail
src=$(realpath -- "${1:?Usage: build-rpm.sh SOURCE_DIR OUTPUT_DIR}")
out=$(realpath -m -- "${2:?Output directory required}")
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
. /etc/os-release
[[ "$ID:$VERSION_ID:$(uname -m)" == fedora:44:x86_64 ]]
version=$(sed -nE 's/^project\(KConvert VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES CXX\)$/\1/p' "$src/CMakeLists.txt")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Invalid upstream version.' >&2; exit 2; }
mkdir -p "$out"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/kconvert-fedora-release.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}
opts=(--sort=name --owner=0 --group=0 --numeric-owner)
if [[ ${SOURCE_DATE_EPOCH:-} =~ ^[0-9]+$ ]]; then opts+=(--mtime="@$SOURCE_DATE_EPOCH"); fi
tar "${opts[@]}" --exclude=./.git --exclude=./build --exclude=./dist \
  --transform="s,^\\.,kconvert-$version," -C "$src" -cf - . | gzip -n > "$tmp/SOURCES/kconvert-$version.tar.gz"
cp -- "$here/kconvert.spec" "$tmp/SPECS/kconvert.spec"
export KCONVERT_BUILD_JOBS="${KCONVERT_BUILD_JOBS:-1}"
[[ "$KCONVERT_BUILD_JOBS" =~ ^[1-9][0-9]*$ ]]
rpmbuild -ba --define "_topdir $tmp" --define "kconvert_version $version" --define "kconvert_source_dir kconvert-$version" "$tmp/SPECS/kconvert.spec"
binary="$tmp/RPMS/x86_64/kconvert-$version-1.fc44.x86_64.rpm"
srpm="$tmp/SRPMS/kconvert-$version-1.fc44.src.rpm"
test -s "$binary" && test -s "$srpm"
rpm -K "$binary"
install -m 644 "$binary" "$srpm" "$out/"
rpm -qp --qf '%{NAME} %{VERSION}-%{RELEASE} %{ARCH}\n' "$binary"
rpm -qpR "$binary"
