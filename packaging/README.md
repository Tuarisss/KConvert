# Native release packages

This directory contains downstream packaging recipes. Application source is selected by an explicit full commit SHA. The packaging
recipes and GitHub workflow can develop on the main branch without moving
existing release tags.

## Build release candidates on GitHub

Open **Actions → Build release candidates (no publication) → Run workflow**.
Use the full commit SHA and matching project version. The version defaults to KConvert 0.3.0, but the full source commit SHA must
be entered explicitly. The RPM wrappers pass the validated source version into their specifications;
review packaging metadata deliberately for each new release.
A public package maintainer contact is optional at this stage; set one before
publishing rather than leaving the documented placeholder.

The workflow creates the exact source and KDE Store archives, then uses
separate native x86-64 official distribution containers for Arch, Debian 13,
Ubuntu 26.04, Fedora 44 and openSUSE Tumbleweed. It verifies the source archive
SHA-256 before building. All images are pinned to explicit amd64 manifest
hashes. The native package repositories are live, not historical snapshots;
package versions and the image identity are recorded with every output and
identical binary hashes across rebuilds are not guaranteed. If a pinned image
or its repository snapshot is no longer available, update it as a reviewed
change instead of silently falling back to another distribution or release.

Each package job builds production source and verifies installation of the package in
its disposable target image, checks ELF dependencies, the desktop launcher,
icon and persistent KIO service-menu files, and performs strict-size JPEG compression
as a fresh unprivileged user. Detailed internal regression tests are maintained separately; this is not a full graphical desktop or hardware test.

The final downloadable artifact contains verified native package candidates,
source archives, SHA-256 checksums, build environment records, and explicit
status for missing/failed package builds. The Arch-only precompiled `/usr`
archive can also be reused by a future AUR binary recipe; it is **not** a
portable Linux binary or an AppImage. The workflow never publishes a GitHub
Release, writes tags, pushes to AUR or submits to KDE Store. Review candidates,
verify checksums and add only verified package files to a manually approved
release.

## Distribution caveats

Install a native package only on its named target distribution and supported
architecture. In particular, Arch is rolling and the native package declares
conservative floors for the Qt/KF6 and other ABI dependencies from the actual
build environment. A synchronized full system update may be needed. Do not
perform partial upgrades, force dependency checks, or install the Arch binary
on Debian, Ubuntu, Fedora or openSUSE. The per-user installer uses the same
service-menu IDs as the native system package, so review/uninstall the old
per-user deployment before migrating if it would otherwise shadow a new
system installation. User settings and originals are not a package payload.

PDF tools use Poppler, qpdf for rotation and lossless optimization, Ghostscript for size-target compression, and qrencode for local QR generation. These feature engines remain optional runtime dependencies; native build/test images install them. The conversion engines remain optional/recommended dependencies as appropriate
for each native package manager. In particular, LibreOffice and Blender are
large optional additions; some formats are unavailable without an appropriate
engine/codec. QR and barcode support requires ZXing-C++ at build time. Native release recipes include and verify its linked library; source-only installations may opt out. The native 3MF helper is included only when the target provides
compatible lib3mf (>=2, with the required C++ SDK) and libzip development files.

`build-container.sh` is intended only for the disposable GitHub Docker job and
refuses direct host execution. It installs build dependencies and the resulting
package in that image. Never bypass its container guard on a normal machine.
The distro-specific builders create packages in isolated staging directories;
inspect each recipe and supply its exact target's dependencies if building
manually. Keep local package repos unmodified and do not use sudo inside a
package build.
