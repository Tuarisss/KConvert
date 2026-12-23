#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the GitHub and KDE Store release archives from a committed tree.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
cd -- "$root"
project_version=$(sed -nE 's/^project\(KConvert VERSION ([0-9]+\.[0-9]+\.[0-9]+) .*/\1/p' CMakeLists.txt)
[[ -n "$project_version" ]] || { echo 'Could not read the project version.' >&2; exit 1; }
version=${1:-$project_version}
output_dir=${2:-"$root/dist"}
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+([.-][A-Za-z0-9.-]+)?$ ]] || { echo 'Usage: scripts/package.sh VERSION [OUTPUT_DIRECTORY]' >&2; exit 1; }
[[ "$version" = "$project_version" ]] || { echo "Release version must match CMakeLists.txt ($project_version)." >&2; exit 1; }
[[ -z "$(git status --porcelain --untracked-files=normal)" ]] || { echo 'Commit the release tree before packaging. The archive must match the Git revision.' >&2; exit 1; }
commit=$(git rev-parse HEAD)
epoch=$(git show -s --format=%ct "$commit")
tmp=$(mktemp -d "${TMPDIR:-/tmp}/kconvert-release.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$output_dir" "$tmp/store"
source_name="KConvert-$version-source.tar.gz"
store_name="KConvert-$version-kde-store.tar.gz"
git archive --format=tar --prefix="KConvert-$version/" "$commit" | gzip -n > "$tmp/$source_name"
git archive --format=tar "$commit" | tar -xf - -C "$tmp/store"
# Dolphin's servicemenuinstaller recognizes these names inside an archive.
install -m 755 "$tmp/store/packaging/kde-store/install-it.sh" "$tmp/store/install-it.sh"
install -m 755 "$tmp/store/packaging/kde-store/uninstall.sh" "$tmp/store/uninstall.sh"
touch "$tmp/store/.kconvert-kde-store"
tar --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner -C "$tmp/store" -cf - . | gzip -n > "$tmp/$store_name"
install -m 644 "$tmp/$source_name" "$tmp/$store_name" "$output_dir/"
(cd "$output_dir" && sha256sum "$source_name" "$store_name" > SHA256SUMS)
printf 'Release commit: %s\n' "$commit"
printf 'Archives: %s\n' "$output_dir"
cat "$output_dir/SHA256SUMS"
