# SPDX-License-Identifier: GPL-3.0-or-later
%bcond_with mesh3mf
%{!?kconvert_snapshot:%global kconvert_snapshot 0}
%{!?kconvert_version:%global kconvert_version 0.3.0}
Name:           kconvert
Version:        %{kconvert_version}
Release:        1.tw%{kconvert_snapshot}
Summary:        Local file converter and size-target compressor for KDE Plasma
License:        GPL-3.0-or-later
Group:          Productivity/File utilities
Source0:        %{name}-%{version}.tar.gz
BuildRequires:  cmake
BuildRequires:  gcc-c++
BuildRequires:  ninja
BuildRequires:  pkgconf
BuildRequires:  qt6-base-devel
BuildRequires:  zxing-cpp-devel
BuildRequires:  kf6-kio-devel
BuildRequires:  desktop-file-utils
BuildRequires:  dbus-1
BuildRequires:  ImageMagick
BuildRequires:  poppler-tools
BuildRequires:  qpdf
BuildRequires:  ghostscript
BuildRequires:  qrencode
%if %{with mesh3mf}
BuildRequires:  pkgconfig(lib3mf) >= 2.0
BuildRequires:  pkgconfig(libzip)
%endif
Requires:       kf6-kio
Suggests:       ImageMagick
Suggests:       ffmpeg
Suggests:       libreoffice
Suggests:       poppler-tools
Suggests:       blender
Suggests:       qpdf
Suggests:       ghostscript
Suggests:       qrencode
%global debug_package %{nil}

%description
KConvert provides native KDE Plasma and Dolphin context-menu actions for
local conversion and strict size-target compression of supported files.
Original files are preserved. Available output formats depend on optional
conversion tools installed locally. This package contains ready-to-run
binaries, including the validated all-page PDF export worker, desktop
metadata, icon and KIO service menus.

%prep
%setup -q

%build
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=%{_prefix} \
  -DCMAKE_INSTALL_LIBDIR=%{_libdir} \
  -DBUILD_TESTING=OFF
cmake --build build --parallel "${KCONVERT_BUILD_JOBS:-1}"

%install
DESTDIR=%{buildroot} cmake --install build

%check
export QT_QPA_PLATFORM=offscreen
export XDG_RUNTIME_DIR="$(mktemp -d)"
trap 'rm -rf -- "$XDG_RUNTIME_DIR"' EXIT
chmod 700 "$XDG_RUNTIME_DIR"
build/kconvert --version

%files
%license LICENSE
%doc README.md
%{_bindir}/kconvert
%{_bindir}/kconvert-pdf-pages
%{_bindir}/kconvert-image-pdf
%{_bindir}/kconvert-pdf-text
%{_bindir}/kconvert-pdf-tools
%if %{with mesh3mf}
%{_bindir}/kconvert-mesh3mf
%endif
%{_datadir}/applications/org.kconvert.KConvert.desktop
%{_datadir}/icons/hicolor/scalable/apps/org.kconvert.KConvert.svg
%{_datadir}/metainfo/org.kconvert.KConvert.metainfo.xml
%{_datadir}/kio/servicemenus/org.kconvert.KConvert-*.desktop
