%{!?kconvert_version:%global kconvert_version 0.1.2}
%{!?kconvert_source_dir:%global kconvert_source_dir KConvert-%{kconvert_version}}
%global debug_package %{nil}
%global _lto_cflags %{nil}
# Public source archives omit the internal test suite; internal QA uses --with tests.
%bcond_with tests

Name:           kconvert
Version:        %{kconvert_version}
Release:        1%{?dist}
Summary:        Local file conversion and compression for KDE Plasma and Dolphin
License:        GPL-3.0-or-later
URL:            https://github.com/Tuarisss/KConvert
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc-c++
BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  qt6-qtbase-devel
BuildRequires:  kf6-kio-devel
BuildRequires:  extra-cmake-modules
BuildRequires:  pkgconf-pkg-config
BuildRequires:  lib3mf-devel
BuildRequires:  libzip-devel
BuildRequires:  desktop-file-utils
%if %{with tests}
BuildRequires:  dbus-daemon
BuildRequires:  ImageMagick
BuildRequires:  poppler-utils
BuildRequires:  ffmpeg-free
%endif

# The executable's shared-library dependencies are generated automatically
# by RPM. KIO workers are needed for desktop:/ and file: URLs.
Requires:       kf6-kio
Requires:       coreutils
Recommends:     qt6-qtwayland
Suggests:       ImageMagick
Suggests:       ffmpeg-free
Suggests:       poppler-utils
Suggests:       libreoffice
Suggests:       blender

%description
KConvert is a local batch file-conversion and compression utility for KDE
Plasma and Dolphin. It integrates with KIO service menus on files and the
desktop. Choose an output format, quality and file size; originals are
preserved. Supported formats depend on optional installed converter tools.

%prep
%autosetup -n %{kconvert_source_dir}

%build
%set_build_flags
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=%{_prefix} \
    -DCMAKE_INSTALL_LIBDIR=%{_libdir} \
%if %{with tests}
    -DBUILD_TESTING=ON
%else
    -DBUILD_TESTING=OFF
%endif
cmake --build build --parallel "${KCONVERT_BUILD_JOBS:-1}"

%install
DESTDIR=%{buildroot} cmake --install build
desktop-file-validate %{buildroot}%{_datadir}/applications/org.kconvert.KConvert.desktop

%check
%if %{with tests}
export QT_QPA_PLATFORM=offscreen
export XDG_RUNTIME_DIR="$(mktemp -d)"
chmod 700 "$XDG_RUNTIME_DIR"
dbus-run-session -- ctest --test-dir build --output-on-failure --parallel 1
%endif

%files
%license LICENSE
%doc README.md
%{_bindir}/kconvert
%{_bindir}/kconvert-*
%{_datadir}/applications/org.kconvert.KConvert.desktop
%{_datadir}/icons/hicolor/scalable/apps/org.kconvert.KConvert.svg
%{_datadir}/metainfo/org.kconvert.KConvert.metainfo.xml
%{_datadir}/kio/servicemenus/org.kconvert.KConvert-*.desktop

%changelog
* Thu Dec 24 2026 Tuarisss <77112839+Tuarisss@users.noreply.github.com> - %{version}-1
- Package upstream KConvert %{version}.
