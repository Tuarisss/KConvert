#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Called only by the disposable container release wrapper.
set -euo pipefail
[[ ${KCONVERT_RELEASE_CONTAINER:-} == yes && -f /.dockerenv && $EUID == 0 ]]
dnf -y --setopt=install_weak_deps=False --setopt=tsflags=nodocs --setopt=max_parallel_downloads=4 install \
  gcc-c++ cmake ninja-build qt6-qtbase-devel kf6-kio-devel extra-cmake-modules \
  rpm-build redhat-rpm-config pkgconf-pkg-config lib3mf-devel libzip-devel zxing-cpp-devel \
  desktop-file-utils appstream ImageMagick poppler-utils qpdf ghostscript qrencode dbus-daemon shadow-utils
