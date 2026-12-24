# KDE Store listing

- **Name:** KConvert — Local File Converter and Compressor
- **Category:** Dolphin Service Menus
- **Version:** 0.3.0
- **License:** GPL-3.0-or-later
- **Compatibility:** KDE Plasma 6 / KDE Frameworks 6 on Linux
- **Language:** English
- **Source / homepage:** https://github.com/Tuarisss/KConvert

## Description

KConvert is a local file converter for KDE Plasma and Dolphin. Right-click to convert and compress images, documents, audio, video and 3D meshes, merge/split/rotate PDFs, trim or remux media, pin custom presets, and copy or generate QR codes. Originals stay untouched; optional local engines determine format support.

- Images and RAW: JPEG, PNG, WebP, PDF, ICO and other supported image formats; merge images into PDF.
- Documents: PDF pages, TXT, editable text-only DOCX; Word/ODT/RTF, Excel/ODS/CSV, PowerPoint/ODP and PDF tools.
- Media: MP4, MKV, WebM, GIF, MP3, Ogg, WAV, FLAC, M4A and more; trim, remove video audio or compatible remux.
- Strict size caps for JPEG, MP4, MP3 and PDF; custom limits and pinned presets.
- Local QR/barcode copying and explicit clipboard-to-QR generation. Clipboard content is never opened or executed.

PDF-to-DOCX extracts text, not layout or OCR. CSV export includes first-sheet values only. PDF compression may reduce image quality; stream-copy trims are keyframe-limited.

## Installation

Use the KDE Store source installer for a per-user installation (C++20, CMake, Qt 6 and KF6 KIO development packages required), or download a matching native package from https://github.com/Tuarisss/KConvert/releases/tag/v0.3.0. Optional engines include ImageMagick, FFmpeg, LibreOffice, Poppler, qpdf, Ghostscript and qrencode. QR reading requires a build with ZXing-C++ support. No automatic root request or background service.
