<p align="center"><img src="data/org.kconvert.KConvert.svg" alt="KConvert icon" width="72" height="72"></p>

# KConvert

**Right-click. Convert. Compress. Keep your originals.**

KConvert is a native Qt 6 converter for Dolphin and the KDE Plasma 6 desktop. Right-click files to convert or compress them immediately, or open **Convert with options...** for batch jobs, encoder settings, presets, progress and cancellation. Everything runs locally. No account, upload, background service or subscription is required; originals and existing outputs are preserved.

**Development version:** 0.3.0 · **License:** GPL-3.0-or-later · **Desktop:** KDE Plasma 6 / KDE Frameworks 6

[Current public releases](https://github.com/Tuarisss/KConvert/releases) · [KDE Store](https://store.kde.org/p/2385159/) · [Issues](https://github.com/Tuarisss/KConvert/issues)

## What you can convert

| Input | Output and actions |
| --- | --- |
| Images and supported camera RAW | JPEG, PNG, WebP, AVIF, HEIC, TIFF, BMP, GIF, JPEG XL, ICO and PDF; convert each image to PDF or merge selected images into one PDF |
| PDF | First/all pages as PNG or JPEG, extracted TXT, editable text-only DOCX; merge, split, rotate, compress |
| Word / ODT / RTF / plain TXT¹ | PDF, DOCX, ODT, plain TXT |
| Excel / ODS / CSV | PDF, XLSX, ODS, first-sheet CSV |
| PowerPoint / ODP | PDF, PPTX, ODP |
| Video | MP4, MKV, MOV, WebM, animated GIF; trim, extract/remove audio, remux without re-encoding |
| Audio | MP3, WAV, FLAC, Ogg, AAC and M4A; trim, compatible remux in options |
| 3D meshes | STL, OBJ, PLY, optional 3MF; geometry only |
| Raster images containing codes | Copy QR / barcode content; one unique text value copies immediately, several values open a chooser |
| Folder / app | Generate a local QR PNG from explicit clipboard content |

¹ Plain TXT input is available in **Convert with options...** only; quick Office actions do not use the broad `text/plain` MIME class.

**Compression:** JPEG quick limits of 50 KB, 100 KB, 1 MB, 5 MB and 10 MB; MP4/MP3 and PDF limits of 1, 5 and 10 MB; custom limits where supported. PDF compression may reduce image quality. Limits are decimal maximums, not exact padded sizes. Small photo presets permit resizing; other quick presets keep dimensions. If the limit cannot be met, no oversized output is published.

**PDF and Office:** All-page exports create a new adjacent folder with numbered images. Image merging creates one new PDF in the selected order. PDF-to-DOCX extracts editable text, not the original page layout; no OCR or scanned-image text recognition. PDF text extraction rejects textless, encrypted, malformed or oversized PDFs. Office conversions require LibreOffice; PDF extraction requires Poppler. CSV input is UTF-8 comma-separated, and export uses first-sheet values only, not formulas, formatting or additional sheets. Import formula-like text as text when reopening a CSV in a spreadsheet application. Office document handling disables macros, link updates and active content, but is not a full sandbox or output sanitizer.

**PDF tools:** Merge 2–100 PDFs in selection order, split one PDF into a new folder of single-page PDFs, or rotate all pages by 90°, 180° or 270° (choose a page range in options). Merge/split/rotate retain page contents without rasterizing them; metadata, forms, bookmarks, attachments, links and digital signatures may not survive. Rotation needs qpdf. PDF compression copies an already-small document or attempts lossless optimization when possible before bounded Ghostscript compression; it may reduce image resolution/quality or rewrite interactive structure. Limits include 500 pages, 512 MiB per PDF and 1 GiB aggregate data. Encrypted or malformed files are rejected, and an oversized output is not published.

**Media tools:** Trim a single audio/video file using start/end times; precise cuts may re-encode, and a compatible stream-copy cut may start at a keyframe. Remove audio from a video or remux to a compatible container without re-encoding. An incompatible stream/container fails instead of silently re-encoding or dropping streams.

**QR and barcodes:** Choose **Copy QR / barcode content** for up to 32 selected raster images. Detection is local; the content is copied as plain text, never opened as a URL or executed. This is barcode decoding, not OCR. The static context action cannot know whether an image contains a code until selected. SVG is excluded. QR/barcode reading requires a build with ZXing-C++ support. To generate a QR PNG, use **Generate QR code from clipboard...** on a local folder or the app button. KConvert reads clipboard content only after this explicit action. The app asks for a destination and confirmation; the folder action saves directly there. It never echoes, opens or executes the clipboard text. QR generation requires qrencode.

**Pinned presets:** Save and pin a compatible conversion preset to place it in the local **KConvert Presets** submenu. Exact saved settings are reused, including size caps and metadata options. Unpin removes the generated menu; settings survive uninstall.

Available codecs, camera RAW variants and geometry formats depend on installed conversion engines. Mesh conversion does not preserve slicer settings, materials or project metadata. Older KDE Frameworks may sort the same menu entries differently.

## Installation

Use KDE Plasma 6 (Plasma 5 is not supported).

**Native package, no compilation:** Download a verified release asset matching your distribution, architecture and runtime ABI. Verify the SHA-256 checksum first. Install with `pacman -U` (Arch), `apt install ./package.deb` (Debian/Ubuntu), `dnf install ./package.rpm` (Fedora) or `zypper install ./package.rpm` (openSUSE), using administrator privileges as appropriate. These commands do not make a package available before it is released; the 0.3.0 development candidate is not yet a public release. Arch users should keep the entire system synchronized; do not force partial upgrades or bypass dependencies.

**Build and install from source:** From an extracted archive or checkout, run:

```bash
./scripts/install.sh
```

The installer builds locally and installs into your XDG user data directories. It does not automatically request root access, and the menu persists after reboot. Use `./scripts/install.sh --dependencies` to print distribution-specific dependency suggestions. Compilers, CMake, Qt 6 and KF6 KIO development files are required for source builds. Optional features use ImageMagick, FFmpeg, LibreOffice (Writer/Calc/Impress as needed), Poppler, qpdf, Ghostscript, qrencode, Blender, lib3mf/libzip and ZXing-C++ development packages. Install the optional libraries before building if you want their compiled features.

**QR build packages:** `zxing-cpp` (Arch), `libzxing-dev` (Debian/Ubuntu), `zxing-cpp-devel` (Fedora/openSUSE). See the dependency suggestions for other format engines.

To update a per-user installation, run the same installer again. Use `./scripts/uninstall.sh` to remove it without deleting preferences or your files. For switching between per-user, KDE Store and system-package installation methods, uninstall the previous copy first to avoid duplicated or shadowed menu entries.

This compact source candidate contains the complete production application, service-menu assets, and build/install recipes. Its `src/` and `data/` trees match the independently tested private source `4f73e9fdca067793115070ac2a0499c4a2ecb0d5` byte for byte. Internal regression fixtures and verification logs are maintained separately. Build manually with `cmake -S . -B build -DBUILD_TESTING=OFF` and `cmake --build build`, or use the installer above.

KConvert is an independent project, not an official KDE application.
