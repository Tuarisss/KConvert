#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
# shellcheck source=common.sh
source "$(dirname -- "${BASH_SOURCE[0]}")/common.sh"

usage() {
    cat <<'HELP'
KConvert per-user installer

Usage: ./scripts/install.sh [options]

Build from local source and install into XDG user data directories.
No network downloads or elevated permissions unless explicitly requested.

  --install-deps     Offer to install required build packages via your distro manager.
                     Requires an interactive terminal and explicit confirmation.
  --dependencies    Print suggested required and optional package commands only.
  --binary FILE     Deploy an already-built, trusted kconvert binary (skip compilation).
  --build-dir DIR   Keep and reuse this build directory (default: a temporary build).
  --no-refresh      Skip KDE's optional service metadata refresh.
  --uninstall       Remove this installation, leaving your settings and files untouched.
  --help            Show help.
HELP
}
install_deps=no
refresh=yes
binary=''
build_dir=''
while (( $# )); do
    case "$1" in
        --help|-h) usage; exit 0 ;;
        --dependencies) print_dependency_help; exit 0 ;;
        --install-deps) install_deps=yes; shift ;;
        --binary) (( $# > 1 )) || die '--binary needs a path'; binary=$2; shift 2 ;;
        --build-dir) (( $# > 1 )) || die '--build-dir needs a path'; build_dir=$2; shift 2 ;;
        --no-refresh) refresh=no; shift ;;
        --uninstall|--remove|--deinstall|--delete) exec bash "$source_root/scripts/uninstall.sh" ;;
        --local|--local-install|--install) shift ;; # Some older KDE Store installers pass these.
        *) die "Unknown option: $1" ;;
    esac
done
require_user
read_origin
if [[ -n "$installed_origin" && "$installed_origin" != "$origin" ]]; then
    die "KConvert was installed via $installed_origin. Uninstall that installation before switching to $origin."
fi
# Do not overwrite pre-existing files from manual or unrelated installations.
for p in "${owned_paths[@]}"; do
    if [[ -L "$p" || (-e "$p" && ! -f "$p") ]]; then
        die "Refusing to overwrite a symlink or non-file: $p"
    elif [[ -z "$installed_origin" && -e "$p" ]]; then
        die "An unmanaged file already exists: $p. Nothing changed."
    fi
done
if [[ "$install_deps" == yes ]]; then
    [[ "$origin" == manual ]] || die "KDE Store installation never requests administrative privileges. Install the build packages separately."
    [[ -t 0 && -t 1 ]] || die '--install-deps requires an interactive terminal.'
    get_dependency_commands
    (( ${#dep_cmd[@]} )) || die "Unknown distribution. Run --dependencies for guidance."
    command -v sudo >/dev/null || die 'sudo is not available; install build dependencies yourself.'
    printf 'Install required distribution packages?\n  sudo'
    printf ' %q' "${dep_cmd[@]}"
    printf '\nProceed [y/N]? '
    read -r answer
    [[ "$answer" == y || "$answer" == Y || "$answer" == yes ]] || die 'Cancelled; nothing installed.'
    sudo "${dep_cmd[@]}"
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/kconvert-install.XXXXXXXX")
changed=()
success=no
cleanup() {
    local ec=$? i dst backup
    trap - EXIT
    if [[ "$success" != yes ]]; then
        for ((i=${#changed[@]}-1;i>=0;i--)); do
            dst=${changed[i]}
            backup="$tmp/backup/$i"
            if [[ -f "$backup" ]]; then
                cp -p -- "$backup" "$dst" || printf 'KConvert: restore failed: %s\n' "$dst" >&2
            else
                rm -f -- "$dst" || true
            fi
        done
    fi
    rm -rf -- "$tmp"
    exit "$ec"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
mkdir -p "$tmp/backup" "$tmp/stage"

if [[ -z "$binary" ]]; then
    command -v cmake >/dev/null || { print_dependency_help >&2; die 'CMake is missing.'; }
    command -v c++ >/dev/null || { print_dependency_help >&2; die 'C++ compiler is missing.'; }
    [[ -n "$build_dir" ]] || build_dir="$tmp/build"
    printf 'Building KConvert from local source...\n'
    if ! cmake -S "$source_root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF; then
        print_dependency_help >&2
        die 'Configuration failed. Install the required development packages and try again.'
    fi
    if ! cmake --build "$build_dir" --config Release --parallel "${KCONVERT_BUILD_JOBS:-2}"; then
        die 'Compilation failed; the previous installation (if any) was not changed.'
    fi
    binary="$build_dir/kconvert"
fi
[[ -f "$binary" && -x "$binary" ]] || die "The compiled executable does not exist: $binary"
binary=$(realpath -- "$binary")
helper="$(dirname -- "$binary")/kconvert-mesh3mf"
# Validate every mandatory sibling before changing any installed file.
for helper_name in "${required_helpers[@]}"; do
    required_helper="$(dirname -- "$binary")/$helper_name"
    [[ -f "$required_helper" && -x "$required_helper" ]] || die "Required helper missing next to compiled application: $required_helper"
    install -m 755 -- "$required_helper" "$tmp/stage/$helper_name"
done
install -m 755 -- "$binary" "$tmp/stage/kconvert"
if [[ -x "$helper" && -f "$helper" ]]; then
    install -m 755 -- "$helper" "$tmp/stage/kconvert-mesh3mf"
fi

# KDE looks up the service action from Dolphin and Folder View, regardless of PATH.
# Render only the known Exec prefix; never interpolate file arguments into shell strings.
render_desktop() {
    local template=$1 dest=$2 line
    while IFS= read -r line || [[ -n "$line" ]]; do
        case "$line" in
            Exec=kconvert\ *) printf 'Exec="%s"%s\n' "$bin_dir/kconvert" "${line#Exec=kconvert}" ;;
            *) printf '%s\n' "$line" ;;
        esac
    done < "$template" > "$dest"
}
render_desktop "$source_root/data/$app_id.desktop" "$tmp/stage/$app_id.desktop"
for name in "${menu_names[@]}"; do
    render_desktop "$source_root/data/servicemenus/$app_id-$name.desktop" "$tmp/stage/$app_id-$name.desktop"
done
cp -- "$source_root/data/$app_id.svg" "$source_root/data/$app_id.metainfo.xml" "$tmp/stage/"
printf '%s\n' "$origin" > "$tmp/stage/install-origin"

# Perform a bounded transaction over the files we own. Roll back on a later write error.
deploy() {
    local src=$1 dest=$2 mode=$3 local_tmp n=${#changed[@]}
    mkdir -p -- "$(dirname -- "$dest")"
    if [[ -e "$dest" ]]; then cp -p -- "$dest" "$tmp/backup/$n"; fi
    changed+=("$dest")
    local_tmp=$(mktemp "$(dirname -- "$dest")/.kconvert-install.XXXXXXXX")
    if ! install -m "$mode" -- "$src" "$local_tmp"; then rm -f -- "$local_tmp"; return 1; fi
    if ! mv -fT -- "$local_tmp" "$dest"; then rm -f -- "$local_tmp"; return 1; fi
}
remove_old_optional() {
    local dest=$1 n=${#changed[@]}
    if [[ -e "$dest" ]]; then
        cp -p -- "$dest" "$tmp/backup/$n"
        changed+=("$dest")
        rm -f -- "$dest"
    fi
}

deploy "$tmp/stage/kconvert" "$bin_dir/kconvert" 755
for helper_name in "${required_helpers[@]}"; do
    deploy "$tmp/stage/$helper_name" "$bin_dir/$helper_name" 755
done
if [[ -e "$tmp/stage/kconvert-mesh3mf" ]]; then
    deploy "$tmp/stage/kconvert-mesh3mf" "$bin_dir/kconvert-mesh3mf" 755
else
    remove_old_optional "$bin_dir/kconvert-mesh3mf"
fi
deploy "$tmp/stage/$app_id.desktop" "$applications_dir/$app_id.desktop" 644
deploy "$tmp/stage/$app_id.svg" "$icons_dir/$app_id.svg" 644
deploy "$tmp/stage/$app_id.metainfo.xml" "$metainfo_dir/$app_id.metainfo.xml" 644
for name in "${menu_names[@]}"; do
    deploy "$tmp/stage/$app_id-$name.desktop" "$menu_dir/$app_id-$name.desktop" 755
done
deploy "$tmp/stage/install-origin" "$origin_file" 644
success=yes
if ! run_preset_hook --refresh-presets; then
    printf 'KConvert: static installation succeeded, but pinned preset menus could not refresh. Open KConvert or run its --refresh-presets action to retry.\n' >&2
fi
refresh_kde
printf '\nKConvert installed for the current user.\n'
printf 'Right-click supported files in Dolphin or a Plasma Folder View desktop for conversion, compression, PDF/media tools, pinned presets or folder QR generation.\n'
printf 'You can also launch KConvert from the application menu. Installed files persist after reboot; no background process or autostart is needed. If a running Plasma session caches the menu, reopen it or log out and back in.\n'
report_optional_tools
