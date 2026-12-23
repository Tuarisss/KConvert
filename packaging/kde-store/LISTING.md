# KDE Store listing draft

- **Name:** KConvert — Local File Converter and Compressor
- **Category:** Dolphin Service Menus
- **Development version:** 0.3.0 (not submitted)
- **License:** GPL-3.0-or-later
- **Compatibility:** KDE Plasma 6 / KDE Frameworks 6 on Linux
- **Language:** English
- **Source / homepage:** https://github.com/Tuarisss/KConvert

## Description

Right-click files in Dolphin or the Plasma Folder View desktop to convert or compress locally. Quick actions start immediately; **Convert with options...** opens batch conversion, settings, presets, progress and cancellation. No account, uploads or background process. Originals and existing outputs are preserved.

- Images and supported RAW: JPEG, PNG, WebP, AVIF, HEIC, TIFF, BMP, GIF, JPEG XL, ICO, individual or merged PDF.
- PDFs: first/all pages to PNG/JPEG, TXT and editable text-only DOCX (no OCR or layout recreation); merge 2–100 in order, split into single-page PDFs, rotate pages and strict-cap PDF compression. Structural tools do not rasterize pages, but metadata/forms/signatures may not survive. Compression may reduce image quality; qpdf/Ghostscript are optional engines.
- Word/ODT/RTF (plain TXT input in options), Excel/ODS/CSV and PowerPoint/ODP: PDF and same-family conversions. CSV exports first-sheet values, not formulas/formatting.
- Audio and video: common FFmpeg formats, including GIF; trim one file, remove video audio, compatible remux without re-encoding, strict per-file compression where supported.
- Geometry-only STL, OBJ, PLY and optional 3MF.
- **Copy QR / barcode content:** local decoding of up to 32 raster images. Copy plain text or choose among multiple distinct codes; never open a URL or execute content automatically. Requires a build with ZXing-C++. **Generate QR code from clipboard...** reads the clipboard only after explicit invocation and saves a local PNG using qrencode. The app asks for a destination and confirmation; the folder action saves directly in that folder. No automatic clipboard reading, URL opening or commands.
- Pin saved compatible conversion presets in **KConvert Presets** for direct menu access; unpin removes the action and settings survive uninstall.

JPEG compression presets: 50 KB, 100 KB, 1 MB, 5 MB, 10 MB, plus a custom size. The two small presets may resize; other quick presets do not resize. MP4/MP3/PDF presets: 1, 5, 10 MB; PDF may reduce image quality. Limits are enforced; an oversized result is never published. Supported formats depend on installed engines and codecs; RAW support varies by camera and decoder.

## Installation

The Store archive builds KConvert from included local source with C++20, Qt 6 and KF6 KIO development packages, then installs user-local service menus and the application launcher. It requests no administrative privileges, downloads no remote binary and needs no autostart entry. Use the README's distribution-specific dependency suggestions to enable optional engines including qpdf, Ghostscript, qrencode and ZXing-C++ before building. Native binary packages, when verified and released for a matching distribution, avoid compilation.

This draft is not a submitted or published Store listing. Only real screenshots from a tested Plasma session may accompany the listing.
