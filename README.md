<p align="center"><img src="data/org.kconvert.KConvert.svg" alt="KConvert icon" width="72" height="72"></p>

# KConvert

**Right-click. Convert. Compress. Keep your originals.**

KConvert is a native, local file converter for Dolphin and the KDE Plasma 6 desktop. Quick actions start immediately; **Convert with options...** opens batch conversion, settings, presets, progress and cancellation. No account, upload, background service or subscription. Original files and existing outputs are preserved.

**Version:** 0.3.0 · **License:** GPL-3.0-or-later

[Download v0.3.0](https://github.com/Tuarisss/KConvert/releases/tag/v0.3.0) · [KDE Store](https://store.kde.org/p/2385159/) · [Issues](https://github.com/Tuarisss/KConvert/issues)

![Quick JPEG compression in Dolphin](screenshots/context-compress.png)

*Earlier Dolphin screenshot; the same quick JPEG size limits remain available in 0.3.0.*

## Formats and tools

| Input | Output and actions |
| --- | --- |
| Images / supported RAW | JPEG, PNG, WebP, AVIF, HEIC, TIFF, BMP, GIF, JPEG XL, ICO, PDF; merge images into one PDF |
| PDF | First/all pages as PNG/JPEG, TXT, editable text-only DOCX; merge, split, rotate, compress |
| Word / ODT / RTF / TXT¹ | PDF, DOCX, ODT, TXT |
| Excel / ODS / CSV | PDF, XLSX, ODS, first-sheet CSV |
| PowerPoint / ODP | PDF, PPTX, ODP |
| Video | MP4, MKV, MOV, WebM, animated GIF, MP3 extraction; trim, remove audio, compatible remux |
| Audio | MP3, WAV, FLAC, Ogg, AAC, M4A; trim, compatible remux |
| 3D meshes | STL, OBJ, PLY, optional 3MF (geometry only) |

- **Compress with KConvert:** JPEG 50/100 KB and 1/5/10 MB; MP4/MP3/PDF 1/5/10 MB; custom limits where supported. Small JPEG presets may resize. Limits are decimal maximums; oversized results are never published.
- **PDF tools with KConvert:** merge PDFs in selected order, split all pages into individual PDFs or rotate pages. qpdf is required for rotation; Ghostscript compresses to a size limit and may reduce image quality. Structural operations can lose metadata, forms or signatures. Encrypted or malformed PDFs are rejected.
- **Media tools with KConvert:** trim one file, remove video audio or remux without re-encoding. Stream-copy cuts are keyframe-limited; incompatible streams fail rather than being silently dropped.
- **QR / barcode:** **Copy QR / barcode content** reads up to 32 raster images locally with ZXing-C++; multiple values open a chooser. **QR tools with KConvert → Generate QR code from clipboard...** saves a local PNG using qrencode. Clipboard content is read only after explicit invocation, never opened or executed.
- **KConvert Presets:** save and pin compatible settings for direct context-menu access. Unpin removes the action; uninstall preserves preferences.

¹ TXT input is available through options. PDF-to-DOCX extracts editable text, not the original layout; no OCR. All-page PDF export creates a new adjacent numbered folder. CSV input is UTF-8 comma-separated; export contains first-sheet values, not formulas or formatting. Treat formula-like CSV text as text when reopening. Office conversions need LibreOffice; active content and external link updates are disabled, but this is not a full sandbox. RAW/codecs and 3MF depend on installed engines; 3D conversion does not preserve slicer settings or materials. Older KF6 versions may sort menus differently.

## Install

KDE Plasma 6 / KDE Frameworks 6 on Linux (not Plasma 5). Download the matching x86-64 native package from the release page, verify against `SHA256SUMS`, and install without compiling:

| Distribution | Package | Install |
| --- | --- | --- |
| Arch Linux (rolling) | `kconvert-0.3.0-1-x86_64.pkg.tar.zst` | `sudo pacman -U ./kconvert-0.3.0-1-x86_64.pkg.tar.zst` |
| Debian 13 | `kconvert_0.3.0-1.debian13_amd64.deb` | `sudo apt install ./kconvert_0.3.0-1.debian13_amd64.deb` |
| Ubuntu 26.04 LTS | `kconvert_0.3.0-1.ubuntu26.04_amd64.deb` | `sudo apt install ./kconvert_0.3.0-1.ubuntu26.04_amd64.deb` |
| Fedora 44 / 45² | `kconvert-0.3.0-1.fc44.x86_64.rpm` | `sudo dnf install ./kconvert-0.3.0-1.fc44.x86_64.rpm` |
| openSUSE Tumbleweed | `kconvert-0.3.0-1.tw20261222.x86_64.rpm` | `sudo zypper install ./kconvert-0.3.0-1.tw20261222.x86_64.rpm` |

Verified native builds on Arch, Debian 13.8, Ubuntu 26.04.1, Fedora 44 and Tumbleweed snapshot 20261222. All 12 native automated suites passed on each; installed-package smoke tests exercised real KIO menus and conversions in isolated environments. This does not certify every optional external engine or a physical Plasma session. ² Fedora 45 was checked with the same Fedora 44 RPM using normal DNF installation and runtime smoke tests. Native 3MF helper included on Arch and Fedora; omitted on Debian, Ubuntu and Tumbleweed because their tested SDKs were unavailable or incompatible.

Install packages only on their tested distributions and architecture. Arch users must keep the system synchronized; never bypass ABI dependencies or perform partial upgrades.

### From source / KDE Store

Extract `KConvert-0.3.0-source.tar.gz` and run `./scripts/install.sh`, or install `KConvert-0.3.0-kde-store.tar.gz` through Dolphin. The local installer requires C++20, CMake, Qt 6 and KF6 KIO development packages; it does not automatically request root. Use `./scripts/install.sh --dependencies` for distro-specific suggestions. Optional engines: ImageMagick, FFmpeg, LibreOffice, Poppler, qpdf, Ghostscript, qrencode, Blender, lib3mf/libzip and ZXing-C++ (`zxing-cpp` on Arch, `libzxing-dev` on Debian/Ubuntu, `zxing-cpp-devel` on Fedora/openSUSE). Install optional development libraries before building. Native packages include the compiled QR reader; 3MF depends on target SDK availability.

Update by running the same installer again; use `./scripts/uninstall.sh` to remove per-user files without deleting preferences. Uninstall the previous copy before switching between per-user, Store and system-package installs to avoid duplicate menus.

KConvert is an independent project, not an official KDE application.
