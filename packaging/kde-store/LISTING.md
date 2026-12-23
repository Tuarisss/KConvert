# KDE Store listing draft

- **Name:** KConvert — Local File Converter and Compressor
- **Category:** Dolphin Service Menus
- **Version:** 0.1.2
- **License:** GPL-3.0-or-later
- **Compatibility:** KDE Plasma 6 / KDE Frameworks 6 on Linux
- **Language:** English
- **File:** `KConvert-0.1.2-kde-store.tar.gz` (created from committed source by `scripts/package.sh`)
- **Source link:** Add the public repository URL after the owner creates it.
- **Homepage:** Add the public repository or project homepage after approval.

## Description

Convert files locally without leaving KDE. Select one or more files in Dolphin or a Plasma Folder View desktop, right-click, and choose **Convert with KConvert**.

KConvert provides quick format shortcuts that convert immediately without another window or click, with progress notifications and optional reusable quick defaults. **Convert with options...** opens a native Qt 6 dialog for batch conversion, applicable quality/resize/codec settings, reusable presets, operation progress and cancellation. Supported image, audio, video, document and geometry formats depend on your installed conversion engines. It never replaces your originals or silently overwrites another output.

**Compress with KConvert** offers immediate JPEG compression under 50 KB, 100 KB, 1 MB, 5 MB or 10 MB per output and MP4/MP3 under 1, 5 or 10 MB. Custom size... opens a flexible compression dialog. The maximum is enforced; if a file cannot meet the cap, no oversized output is published. The small photo presets (50 KB and 100 KB) explicitly permit downscaling if needed; other quick presets do not automatically downscale. MB is decimal.

KConvert works with ImageMagick, FFmpeg, LibreOffice, Poppler, Blender and the optional lib3mf helper. RAW support depends on the exact camera and decoder. PDFs can be rendered as first-page images or all-page PNG/JPEG exports into a complete, collision-safe adjacent folder. Mesh conversion is geometry-only and does not preserve slicer projects.

## Installation

This archive builds the application from its included source, using your installed C++20, Qt 6 and KDE Frameworks 6 development packages. It installs per-user and persists after logging out or rebooting; no daemon or autostart entry is needed. It does not run sudo or retrieve a remote binary. See the included README for distro-specific package commands. Optional conversion tools enable individual formats.

## Release notes

0.1.2 — improve cross-distribution MP3 encoder compatibility. Older KDE Frameworks may determine a different context-menu sort order.

0.1.1 — all PDF pages to PNG/JPEG in an adjacent folder, compact photo compression presets (50/100 KB may resize, 1/5/10 MB), 1/5/10 MB media presets, explicit Custom size..., and settings actions last in their actual KDE submenus.

0.1.0 — first public Plasma 6 release, including strict per-file size compression with direct presets, custom limits, optional downscaling, faster targeted encoder discovery and optional encoder speed presets. The persistent per-user service menus continue to work after login/reboot without a background daemon.


## Media

Use screenshots captured from the actual application running under Plasma 6 (show context-menu entries in both Dolphin and Folder View, dialog with settings, completed batch and optionally dark mode). Do not use fabricated screenshots or claim unsupported environments have been tested.

This is a preparation document, not a live Store publication.
