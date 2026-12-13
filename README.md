<p align="center">
  <img src="resources/icons/libreconnect-128.png" width="112" height="112" alt="LibreConnect Logo" />
</p>

<h1 align="center">LibreConnect</h1>

<p align="center">
  <strong>Cross-platform native desktop client, instant offline ZIP recording player, batch downloader, and shareable video exporter for Adobe Connect.</strong>
  <br />
  کلاینت دسکتاپ بومی، پخش‌کنندهٔ فوری جلسات ضبط‌شده، دانلودر گروهی و خروجی‌گیر ویدیو برای کلاس‌های ادوبی کانکت
</p>

<p align="center">
  <a href="https://github.com/amirreza-a2a/libreconnect/releases"><img src="https://img.shields.io/github/v/release/amirreza-a2a/libreconnect?style=flat-square&color=2563eb" alt="Latest Release" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-22c55e?style=flat-square" alt="License: GPL-3.0" /></a>
  <img src="https://img.shields.io/badge/Qt-6.4%2B-41cd52?style=flat-square" alt="Qt 6" />
  <img src="https://img.shields.io/badge/Platform-Windows%20%7C%20Linux-38bdf8?style=flat-square" alt="Platform: Windows | Linux" />
</p>

## Key Features

- **Instant Offline `.zip` Player (< 2s load):** Plays downloaded Adobe Connect recordings natively with **libmpv** — zero pre-conversion, supporting both Screenshare + Audio and Audio + Vector Whiteboard + PDF Slides.
- **Synchronized Whiteboard, PDF & Persian RTL Chat:** Vector strokes, shapes, red laser pointer, multi-PDF zoom/scroll sync (native Qt PDFium with async `pdftoppm` fallback), and clickable `ftchat*.xml` Persian chat.
- **Built-in Live Class & University Portal (`QtWebEngine`):** Attend live sessions, log in once via SESS SSO, and use the **Smart Single & Batch Recording Downloader** to archive entire courses automatically.
- **Pro Lecture Player:** Resizable 3-pane layout with responsive split-screen overlay drawers, Cinema Fullscreen HUD, hover timeline preview, bookmarks, auto-resume, playback speed (`0.5x`–`3x`), and **Voice Boost** (`highpass` + `dynaudnorm`).
- **Shareable Video & Audio Exporter:** Export any recording to **Telegram-ready MP4 (720p)**, **Full HD MP4 (1080p)**, or **Audio-only M4A**, with optional Voice Boost and soft UTF-8 Persian chat subtitles (`mov_text`).

## Download & Install

Download the latest prebuilt release from the **[Releases](https://github.com/amirreza-a2a/libreconnect/releases)** page:

- **Windows 10 / 11 (x64) — Recommended:** Run `LibreConnect-vX.Y.Z-win64-setup.exe` (self-contained: includes Qt 6, `libmpv`, and `FFmpeg` — no extra installation or Admin privileges required).
- **Windows 10 / 11 (Portable):** Extract `LibreConnect-vX.Y.Z-win64-portable.zip` and run `libreconnect.exe`.
- **Ubuntu 24.04 (x64):**
  ```bash
  sudo apt install ./LibreConnect-vX.Y.Z-ubuntu24.04-amd64.deb
  ```

## Build from Source

### Ubuntu 24.04

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev qt6-webengine-dev qt6-pdf-dev \
  libmpv-dev ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/libreconnect
```

You can also pass a `.zip` recording directly from the terminal:

```bash
./build/libreconnect ~/Downloads/lecture.zip
```

### Build `.deb` Package Locally (Ubuntu 24.04)

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j"$(nproc)"
(cd build && cpack -G DEB)
```

## License

Licensed under the [GNU General Public License v3.0](LICENSE).
