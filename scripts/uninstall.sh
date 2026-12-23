#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
# shellcheck source=common.sh
source "$(dirname -- "${BASH_SOURCE[0]}")/common.sh"
refresh=yes
if [[ "${1:-}" == --no-refresh ]]; then refresh=no; shift; fi
(( $# == 0 )) || die 'Usage: scripts/uninstall.sh [--no-refresh]'
require_user
read_origin
if [[ -z "$installed_origin" ]]; then
    echo 'No managed KConvert installation found; nothing removed.'
    exit 0
fi
if [[ "$origin" != "$installed_origin" ]]; then
    printf 'KConvert belongs to a %s installation. It was not removed.\n' "$installed_origin"
    exit 0
fi
# Remove only original named program/menu/metadata files; do not recurse into user folders.
for p in "${owned_paths[@]}"; do
    [[ ! -d "$p" || -L "$p" ]] || die "Unexpected directory at $p; nothing removed."
done
if ! run_preset_hook --remove-preset-menus; then
    if has_managed_preset_menus; then
        die 'Could not remove managed pinned preset menus. Nothing removed; reinstall the application or retry the preset-removal action first.'
    fi
fi
for p in "${owned_paths[@]}"; do rm -f -- "$p"; done
rm -f -- "$origin_file"
rmdir -- "$bin_dir" "$app_dir" 2>/dev/null || true
refresh_kde
echo 'KConvert removed. Your preferences, presets, source files and converted files were left untouched.'
