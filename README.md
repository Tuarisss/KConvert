<p align="center">
  <img src="data/org.kconvert.KConvert.svg" alt="KConvert application icon" width="72" height="72">
</p>

# KConvert

**Right-click. Convert. Compress. Keep your originals.**

KConvert is a native Qt 6 file converter for KDE Plasma and Dolphin. Convert or compress a file directly from its context menu, without opening another application first. When you need more control, a native settings dialog gives you batch processing, encoder options, presets and a custom output location.

Everything runs locally with your installed conversion engines. No account, upload, background service or subscription is required.

**Release:** 0.1.2 · **License:** GPL-3.0-or-later · **Desktop:** KDE Plasma 6

[Install](#installation) · [How to use](#how-to-use) · [Formats](#formats-and-conversion-engines)

[Source repository](https://github.com/Tuarisss/KConvert) · [GitHub releases](https://github.com/Tuarisss/KConvert/releases) · [KDE Store](https://store.kde.org/p/2385159/) · [Report an issue](https://github.com/Tuarisss/KConvert/issues)

![Actual Dolphin context menu showing KConvert's JPEG compression shortcuts for 50 KB, 100 KB, 1 MB, 5 MB, 10 MB and custom size](screenshots/context-compress.png)

*Real Dolphin context menu, captured on an isolated virtual display with synthetic files and installed KConvert actions. Only the surrounding framebuffer was cropped; the menu itself is unmodified. Plasma Folder View uses the same KIO service-menu provider.*

## Features

- **One-click conversion** in Dolphin and on a Plasma Folder View desktop. Choose a format and the job starts immediately.
- **Strict file-size limits.** Use quick compression presets or enter your own KB, MB or byte limit. An oversized result is never published.
- **Batch jobs** with progress, cancellation, per-file results and native desktop notifications.
- **PDF all-page export.** Render every page as a PNG or JPEG in its own new folder.
- **Advanced settings** for quality, dimensions, metadata, codecs, bitrate and supported hardware acceleration.
- **Reusable presets** and explicit per-format quick defaults. Fast, Balanced and Quality encoding options where supported.
- **Originals stay intact.** Results have collision-safe names; existing files and folders are not replaced.

## Installation

KConvert targets **Linux with KDE Plasma 6 / KDE Frameworks 6**. Both Dolphin and the desktop use KDE's KIO service-menu mechanism, so no additional plugin for the desktop is required. Plasma 5 is not supported.

### Native packages — no compilation

Download the matching package from [KConvert 0.1.2](https://github.com/Tuarisss/KConvert/releases/tag/v0.1.2) and verify its checksum against the release's SHA-256 checksum list before installing.

| Distribution | Package | Status |
| --- | --- | --- |
| Arch Linux (x86_64, current runtime) | `kconvert-0.1.2-1-x86_64.pkg.tar.zst` | Verified |
| Debian 13.8 (amd64) | `kconvert_0.1.2-1.debian13_amd64.deb` | Verified |
| Ubuntu 26.04.1 LTS (amd64) | `kconvert_0.1.2-1.ubuntu26.04_amd64.deb` | Verified |
| Fedora 44 (x86_64) | `kconvert-0.1.2-1.fc44.x86_64.rpm` | Verified; same RPM also runtime-tested on Fedora 45 |
| openSUSE Tumbleweed, snapshot 20261222 (x86_64) | `kconvert-0.1.2-1.tw20261222.x86_64.rpm` | Verified |

Run the command for your distribution in the directory containing the downloaded package:

```bash
# Arch
sudo pacman -U ./kconvert-0.1.2-1-x86_64.pkg.tar.zst

# Debian 13
sudo apt install ./kconvert_0.1.2-1.debian13_amd64.deb

# Ubuntu 26.04 LTS
sudo apt install ./kconvert_0.1.2-1.ubuntu26.04_amd64.deb

# Fedora 44 (also runtime-tested on Fedora 45)
sudo dnf install ./kconvert-0.1.2-1.fc44.x86_64.rpm

# openSUSE Tumbleweed
sudo zypper install ./kconvert-0.1.2-1.tw20261222.x86_64.rpm
```

These binary packages require their matching distribution runtime libraries. Do not mix packages from different distributions. Optional conversion engines and platform-specific codec limitations are listed below. The AUR package is not published yet; Arch users can install the native package directly.

> **Upgrading from a different installation method?** Uninstall the old per-user, KDE Store or distribution-package copy first. Keeping two copies installed can show duplicate menu actions.

### Install from source — one command

For any supported Plasma 6 distribution with the required development packages:

```bash
tar -xzf KConvert-0.1.2-source.tar.gz
cd KConvert-0.1.2
./scripts/install.sh
```

If you already have the source checkout, simply run `./scripts/install.sh` from its root.

The script builds KConvert and installs its executable, helpers, application launcher and KIO menus for your current user. It does not require administrator privileges for the build or installation, and persistent menu discovery does not require a daemon or autostart entry. You can move or delete the original source folder afterward.

To install missing build dependencies first, the script can suggest the distribution's package-manager command and ask your permission:

```bash
./scripts/install.sh --install-deps
```

Only the package-manager phase can request `sudo`. To print the required and optional package suggestions without installing anything, use `./scripts/install.sh --dependencies`.

<details>
<summary>Build dependencies by distribution</summary>

KConvert needs a C++20 compiler, CMake 3.20+, Qt 6.4+ and KDE Frameworks 6 (or the higher Qt version required by your installed Frameworks).

| Distribution | Build packages |
| --- | --- |
| Arch Linux | `base-devel cmake ninja qt6-base kio extra-cmake-modules` |
| Debian 13 / compatible Ubuntu releases | `build-essential cmake ninja-build qt6-base-dev libkf6kio-dev extra-cmake-modules` |
| Fedora KDE | `gcc-c++ cmake ninja-build qt6-qtbase-devel kf6-kio-devel extra-cmake-modules` |
| openSUSE Tumbleweed | `gcc-c++ cmake ninja qt6-base-devel kf6-kio-devel extra-cmake-modules` |

For optional 3MF mesh support, the build also needs lib3mf 2.x and libzip development packages and pkg-config. The helper is omitted when those packages are unavailable or too old: for example, Debian 13's official lib3mf development package is 1.x. Other KConvert features still work. Package names and versions vary by distribution release.

</details>

### KDE Store

KConvert is available on the [KDE Store](https://store.kde.org/p/2385159/). Its source-install archive, `KConvert-0.1.2-kde-store.tar.gz`, is also available on the GitHub release.

Install it in Dolphin through **Settings → Configure Dolphin → Context Menu → Download New Services**. The archive can also be installed locally:

```bash
servicemenuinstaller install ./KConvert-0.1.2-kde-store.tar.gz
```

This route builds locally and needs the development packages above; it never silently downloads binaries or elevates privileges.

## How to use

1. Select one or more compatible files in **Dolphin** or directly on your **Plasma desktop** (Folder View layout).
2. Right-click → **Convert with KConvert** → choose a format. The conversion starts immediately and saves the result beside the original.
3. For more control, choose **Convert with options...**. Select a format, tune the available settings and optionally choose another output directory.
4. Follow the progress and open the output folder when the job finishes. You can cancel a running batch.

The application can also be opened from the application menu. Select compatible files together; unrelated formats may need separate batches. KDE controls service-menu order and grouping; older Frameworks versions may place the same actions in a different order.

![Actual Dolphin context menu with Convert with KConvert, AVIF, JPEG, PNG, WebP and conversion options](screenshots/context-convert.png)

In the options dialog, save named presets for later or choose **Quick actions → Set as defaults** to apply current ordinary format settings to subsequent one-click conversions. **Reset** restores the standard defaults. Quick actions always save beside the source.

### Compress to a maximum file size

Right-click → **Compress with KConvert**.

| Input | Instant presets |
| --- | --- |
| Images | JPEG ≤ 50 KB or 100 KB (**may resize**); JPEG ≤ 1, 5 or 10 MB |
| Video | MP4 ≤ 1, 5 or 10 MB |
| Audio | MP3 ≤ 1, 5 or 10 MB |
| All compatible types | **Custom size...** — arbitrary positive limit in KB, MB or bytes |

The two smallest JPEG shortcuts explicitly allow reducing dimensions. Other shortcuts keep dimensions unless you supplied explicit resize settings. Custom compression defaults to 100 KB for images and 1 MB for audio/video, remembers the last custom size and unit, and only reduces dimensions automatically if you enable **Allow reducing dimensions if needed**.

![KConvert custom compression dialog with an editable 100 KB limit, output format, optional resizing and encoding speed](screenshots/custom-size.png)

The cap is **per output file**. Units are decimal: 1 KB = 1,000 bytes; 1 MB = 1,000,000 bytes. It is a maximum, not a promise to pad a result to an exact number of bytes.

KConvert can vary quality or bitrate, and retry within a bounded budget. If the chosen settings cannot meet the limit, the job reports failure without saving an oversized result. Results may be smaller than requested. The original is never removed.

Supported lossy JPEG, WebP, AVIF, HEIC and audio/video encoders can provide strict size targets. PDF first-page-to-JPEG also supports a single-image limit. Entire PDF documents, all-page output folders, geometry files, lossless encoders and animated GIF do not support this feature.

### Export every PDF page

Choose **All pages to PNG** or **All pages to JPEG** in the PDF context menu. A PDF named `Report.pdf` produces a new adjacent `Report-pages/` folder containing numbered images such as `page-001.png`, `page-002.png` and so on. If that folder already exists, KConvert creates a distinct one (for example, `Report-pages-2`).

![Actual Dolphin PDF context menu: all pages or first page to PNG/JPEG and advanced options](screenshots/context-pdf.png)

**First page to PNG** and **First page to JPEG** remain available when you only need one image. In **Convert with options...**, choose the all-page or first-page format explicitly and set the destination if needed.

![KConvert PDF all-page PNG conversion with separate output folder hint and strict size limit disabled](screenshots/pdf-all-pages.png)

The all-page folder is published only on complete success. Encrypted, malformed or excessive PDFs are rejected rather than silently truncated. The worker limits a document to 500 pages and bounded raster dimensions (8,192 pixels per edge, 32 megapixels per page); split or resize larger documents as appropriate. All-page rendering requires Poppler's `pdfinfo` and `pdftoppm`.

## Formats and conversion engines

KConvert uses installed open-source tools instead of bundling every possible codec. It detects actual format and encoder capabilities; unavailable formats explain which dependency is missing.

| Input family | Example outputs | Optional engine |
| --- | --- | --- |
| Raster images and supported camera RAW | JPEG, PNG, WebP, AVIF, HEIC, TIFF, BMP, GIF, JPEG XL | ImageMagick 7 (`magick`) or 6 (`convert`), relevant delegates |
| Video | MP4, MKV, MOV, WebM, animated GIF or extracted audio | FFmpeg and FFprobe |
| Audio | MP3, FLAC, WAV, Ogg, AAC, M4A | FFmpeg and FFprobe |
| Office documents | PDF | LibreOffice |
| PDF | First or all pages as PNG/JPEG | Poppler utilities |
| 3D meshes | STL, OBJ, PLY, 3MF | Blender / optional lib3mf helper |

Install only the engines you need. See `./scripts/install.sh --dependencies` for package-manager examples appropriate for your distribution.

<details>
<summary>Native package codec and 3MF notes</summary>

- The optional native **3MF helper** is included in the Arch and Fedora packages. It is not bundled for Debian, Ubuntu or Tumbleweed because their official SDK is too old or unavailable; other supported mesh conversions still work with Blender.
- **Fedora:** `sudo dnf install ImageMagick-heic` adds the verified AVIF encoder. HEIC writing was unavailable in the tested codec configuration. Fedora's lib3mf 2.2 direct STL reader does not accept ASCII STL; use a binary STL for that workflow.
- **openSUSE Tumbleweed:** optional H.264 encoding requires the real, signed codec package from the official OpenH264 codec repository. The distribution's placeholder libopenh264 cannot encode. Other locally supported codecs can be used without H.264.

</details>

Important limitations:

- RAW decoding depends on the camera and compression format; this is conversion/development, not a RAW editor. Some animated or multipage image conversions produce a single image. The video pipeline supports animated GIF.
- Mesh conversion is **geometry only**. Materials, color, UVs, textures, animation, supports, slicer profiles and other project-specific data may be lost.
- FFmpeg and ImageMagick distributions differ in their codec/delegate builds. Hardware encoding is offered only where a probe confirms support; software encoding remains available where appropriate.
- Metadata preservation is best-effort. Optional metadata stripping is not a security-grade anonymizer.
- Files must be local and readable. Remote KIO URLs are not converted directly.

## Command line

Native packages expose `kconvert` on your PATH. For a per-user source installation, the executable is `${XDG_DATA_HOME:-$HOME/.local/share}/kconvert/bin/kconvert`.

```bash
# Replace kconvert with the installed executable path if needed.
kconvert --list-formats -- "photo.nef"
kconvert --quick --format image:webp -- "photo.jpg"
kconvert --quick --format image:jpeg --target-bytes 100000 --allow-downscale -- "photo.jpg"
kconvert --compress-options -- "photo.jpg"
kconvert --quick --format docmesh:pdf-all-png -- "Report.pdf"
kconvert --headless --format image:jpeg --quality 90 --output-directory "$HOME/Pictures" -- "photo.webp"
```

Use `--help` for current options. For headless operation without a desktop session, set `QT_QPA_PLATFORM=offscreen`. The `--` separator protects filenames starting with a hyphen from being interpreted as options.

## Uninstall

- **Arch:** `sudo pacman -R kconvert`.
- **Debian / Ubuntu:** `sudo apt remove kconvert`.
- **Fedora:** `sudo dnf remove kconvert`.
- **openSUSE Tumbleweed:** `sudo zypper remove kconvert`.
- **Source installation:** run `./scripts/uninstall.sh` from the source checkout or extracted archive.
- **KDE Store:** remove KConvert through Dolphin's **Download New Services** interface, or use `servicemenuinstaller uninstall` with the same archive.

Uninstalling removes KConvert's application and context-menu files only. Your original files, converted outputs, settings and named presets remain.

## Build from a Git checkout

The public 0.1.2 source contains the complete production application, service-menu assets, and build/install recipes. Its `src/` and `data/` trees match the independently tested internal source revision `7ac7b69240d7d0d5de24e89de8caaddb273805ad` byte for byte. Internal regression fixtures and verification logs are not included in this compact public tree.

The recommended source installation is `./scripts/install.sh` (see [Installation](#installation)). To build manually:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build --parallel 2
./scripts/install.sh --binary build/kconvert
```

### Release verification

All five native 0.1.2 builds passed the eight internal CTest suites, package-manager installation and runtime smoke checks on their matching distributions. The Fedora 44 RPM also passed a fresh runtime check on Fedora 45.

- **Arch:** verified on the development Plasma 6 system, including real KIO launches for file and desktop URLs, per-user upgrade and actual photo, MP3 and multi-page PDF conversions.
- **Fedora / Tumbleweed:** actual KIO QAction launches for both URL schemes and native conversion checks in isolated sessions.
- **Debian / Ubuntu:** KIO menu provider labels and launch arguments, headless conversions, installation and runtime checks in clean distribution environments. A full desktop compositor session was not exercised.

The screenshots above are real Dolphin context menus and Qt dialogs captured against synthetic fixtures in isolated test displays. Exact size caps, source preservation, multi-page PDF folders and installer/update/removal behavior are verified by the internal test suites; graphical desktop behavior was not claimed for every distribution.

## License and privacy

KConvert is distributed under the **GNU General Public License, version 3 or later** ([LICENSE](LICENSE)). External conversion tools retain their own licenses.

Conversion runs on your computer. KConvert itself does not send files to a cloud conversion service or require an account or network connection for conversion. External engines run locally and retain their own security and privacy behavior. KConvert is an independent project and is not affiliated with or endorsed by KDE e.V.
