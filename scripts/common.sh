#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Shared installer helpers. Not a public entry point.
set -euo pipefail

app_id=org.kconvert.KConvert
source_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
data_home=${XDG_DATA_HOME:-"$HOME/.local/share"}
# XDG requires absolute paths. Ignore a relative setting, as other XDG tools do.
[[ "$data_home" = /* ]] || data_home="$HOME/.local/share"
# Do not create a desktop Exec line whose special characters could change its meaning.
case "$data_home" in
    *$'\n'*|*$'\r'*|*$'\t'*|*\\*|*\"*|*\$*|*\`*|*%*)
        printf 'KConvert: XDG data path contains unsupported desktop Exec characters: %s\n' "$data_home" >&2
        exit 1 ;;
esac
[[ "$data_home" != / ]] || { echo 'KConvert: invalid XDG data path.' >&2; exit 1; }
app_dir="$data_home/kconvert"
bin_dir="$app_dir/bin"
menu_dir="$data_home/kio/servicemenus"
applications_dir="$data_home/applications"
icons_dir="$data_home/icons/hicolor/scalable/apps"
metainfo_dir="$data_home/metainfo"
origin_file="$app_dir/install-origin"
origin=manual
[[ ! -e "$source_root/.kconvert-kde-store" ]] || origin=kde-store

# Only these installed files are managed; user settings and converted data are not.
menu_names=(general images audio video documents pdf models compress-images compress-audio compress-video)
owned_paths=("$bin_dir/kconvert" "$bin_dir/kconvert-pdf-pages" "$bin_dir/kconvert-mesh3mf"
    "$applications_dir/$app_id.desktop" "$icons_dir/$app_id.svg"
    "$metainfo_dir/$app_id.metainfo.xml")
for name in "${menu_names[@]}"; do
    owned_paths+=("$menu_dir/$app_id-$name.desktop")
done

die() { printf 'KConvert: %s\n' "$*" >&2; exit 1; }
require_user() {
    (( EUID != 0 )) || die "Run as your regular user (not as root). The installer only changes your own XDG data directories."
}
read_origin() {
    installed_origin=''
    if [[ -e "$origin_file" || -L "$origin_file" ]]; then
        [[ -f "$origin_file" && ! -L "$origin_file" ]] || die "Invalid installation ownership marker; nothing changed."
        IFS= read -r installed_origin < "$origin_file" || true
        case "$installed_origin" in manual|kde-store) ;; *) die "Unrecognized installation ownership marker; nothing changed.";; esac
    fi
}
refresh_kde() {
    if [[ "${refresh:-yes}" == yes ]] && command -v kbuildsycoca6 >/dev/null 2>&1 && [[ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]]; then
        kbuildsycoca6 >/dev/null 2>&1 || true
    fi
}
# Package names on Plasma 6 distributions. Print concrete commands, do not elevate by default.
get_dependency_commands() {
    local ID='' ID_LIKE=''
    if [[ -r /etc/os-release ]]; then
        # os-release is maintained by the OS, not the source archive.
        # shellcheck disable=SC1091
        . /etc/os-release
    fi
    case " $ID $ID_LIKE " in
        *' arch '*) dep_cmd=(pacman -S --needed base-devel cmake ninja qt6-base kio extra-cmake-modules)
            optional_tools='sudo pacman -S --needed imagemagick ffmpeg libreoffice-fresh poppler blender lib3mf libzip' ;;
        *' fedora '*|*' rhel '*) dep_cmd=(dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel kf6-kio-devel extra-cmake-modules)
            optional_tools='sudo dnf install ImageMagick ffmpeg-free libreoffice poppler-utils blender lib3mf-devel libzip-devel' ;;
        *' suse '*|*' opensuse '*|*' opensuse-tumbleweed '*|*' opensuse-leap '*) dep_cmd=(zypper install gcc-c++ cmake ninja qt6-base-devel kf6-kio-devel extra-cmake-modules)
            optional_tools='sudo zypper install ImageMagick ffmpeg libreoffice poppler-tools blender lib3mf-devel libzip-devel' ;;
        *' debian '*|*' ubuntu '*) dep_cmd=(apt-get install build-essential cmake ninja-build qt6-base-dev libkf6kio-dev extra-cmake-modules)
            optional_tools='sudo apt-get install imagemagick ffmpeg libreoffice poppler-utils blender lib3mf-dev libzip-dev pkg-config' ;;
        *) dep_cmd=(); optional_tools='Install ImageMagick, FFmpeg, LibreOffice, Poppler, Blender, and optionally lib3mf using your package manager.' ;;
    esac
}
print_dependency_help() {
    get_dependency_commands
    printf '\nRequired to compile: C++20 compiler, CMake, Qt 6 development files, KDE Frameworks 6 KIO development files.\n'
    if (( ${#dep_cmd[@]} )); then
        printf 'Build dependencies (review for your distribution/release):\n  sudo'
        printf ' %q' "${dep_cmd[@]}"
        printf '\n'
    else
        printf 'Install the build dependencies from your distribution package repository.\n'
    fi
    printf '\nOptional conversion engines (package names/codecs vary by release and repositories):\n  %s\n' "$optional_tools"
}
report_optional_tools() {
    local missing=()
    command -v magick >/dev/null || command -v convert >/dev/null || missing+=('ImageMagick')
    command -v ffmpeg >/dev/null && command -v ffprobe >/dev/null || missing+=('FFmpeg')
    command -v libreoffice >/dev/null || command -v soffice >/dev/null || missing+=('LibreOffice')
    command -v pdftoppm >/dev/null && command -v pdfinfo >/dev/null || missing+=('Poppler (pdftoppm and pdfinfo for PDF rendering)')
    command -v blender >/dev/null || missing+=('Blender')
    [[ -x "$bin_dir/kconvert-mesh3mf" ]] || missing+=('lib3mf 2.x and libzip development files (optional 3MF helper)')
    if (( ${#missing[@]} )); then
        printf 'Optional tools not found; corresponding features may be unavailable:\n'
        printf '  - %s\n' "${missing[@]}"
        printf 'Run scripts/install.sh --dependencies for distribution-specific suggestions.\n'
    fi
}
