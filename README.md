<p align="center">
<img src="resources/icons/libreconnect-128.png" width="112" height="112" alt="LibreConnect Logo" />
</p>

<h1 align="center">LibreConnect</h1>

<p align="center">
<strong>Cross-platform native desktop client, instant offline ZIP recording player, AI noise-cancelling studio exporter, live session recorder, and batch downloader for Adobe Connect.</strong>
</p>

<p align="center">
<strong>English</strong> | <a href="README.fa.md">فارسی</a>
</p>

<p align="center">
<a href="https://github.com/amirreza-a2a/libreconnect/releases"><img src="https://img.shields.io/github/v/release/amirreza-a2a/libreconnect?style=flat-square&color=2563eb" alt="Latest Release" /></a>
<a href="https://github.com/amirreza-a2a/libreconnect/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/amirreza-a2a/libreconnect/ci.yml?branch=main&style=flat-square&label=CI" alt="CI Status" /></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-22c55e?style=flat-square" alt="License: GPL-3.0" /></a>
<img src="https://img.shields.io/badge/Qt-6.4%2B-41cd52?style=flat-square" alt="Qt 6" />
<img src="https://img.shields.io/badge/Platform-Windows%20%7C%20Linux-38bdf8?style=flat-square" alt="Platform: Windows | Linux" />
</p>

<p align="center">
<img src="docs/screenshots/player-library.png" alt="LibreConnect Offline Player, Course Library, and Persian RTL Chat" width="100%" />
</p>

## Key Features

* **Instant Offline `.zip` Player (< 2s load):** Plays downloaded Adobe Connect recordings natively with **libmpv** — zero pre-conversion, supporting both Screenshare + Multi-Track Audio and Audio + Vector Whiteboard + PDF Slides, with bundled `FFmpeg`/`ffprobe` and pure-C++ FLV fallback.

* **AI Studio Audio & Real-Time Noise Cancellation:** Built-in **Studio** (**DeepFilterNet3** LADSPA + EQ + `-16 LUFS` loudness leveling) and **Clear** (**RNNoise** + dynamic normalization) modes for crystal-clear voice playback in real time and in exported videos.

* **Course Library & Filesystem Manager:** Organize recordings by course folders with instant search, sorting (`Newest`, `Name`, `Unwatched`), Jalali/Gregorian dates, watched badges, rename/move/trash actions, bookmarks, auto-resume, playback speed (`0.5x`–`3x`), and clickable Persian RTL chat (`ftchat*.xml`).

* **Synchronized Whiteboard, Native PDFium & Auto-PDF Recovery:** Renders vector strokes, shapes, laser pointer, and multi-PDF zoom/scroll sync via native **Qt PDFium** (with async `pdftoppm` fallback). Missing instructor PDFs are automatically fetched from your university's Adobe Connect server using your persistent session.

* **Live Classes, Zero-Reencode Live Recording & Batch Downloader:** Join live sessions via built-in **QtWebEngine** or **Native Live Mode (Beta)** over WebSocket/FLV, sign in once via university SSO, open `connectpro://` deep-links directly from your browser, **record live classes losslessly** straight into offline-ready `.zip` archives (with auto-record & automatic course folder routing), and archive full courses with the **Smart Single & Batch Downloader**.

* **Shareable Video & Audio Exporter:** Export any recording to **Telegram-ready MP4 (720p)**, **Full HD MP4 (1080p)**, or **Audio-only M4A**, with optional **DeepFilterNet3 Studio** audio processing and toggleable UTF-8 Persian chat subtitles (`mov_text`).

* **Bilingual Interface (English & Persian):** First-run language picker and instant live switching between **English (LTR)** and **Persian (RTL)** with automatic layout mirroring and Jalali/Gregorian library dates.

* **Screen-Reader & Keyboard Accessibility:** Designed for blind and keyboard-only users with **NVDA / JAWS** (Windows) and **Orca** (Linux) support, spoken live status announcements (`Alt+S`), landmark cycling (`F6` / `Shift+F6`), direct tab switching (`Alt+1` / `Alt+2`), high-visibility focus rings, and full keyboard control across sliders, toggles, lists, and dialogs.

## Screenshots

| Shareable Export & DeepFilterNet3 Studio Audio | University Portal & Batch Downloader | 
| ----- | ----- | 
| <img src="docs/screenshots/export-studio.png" alt="Export Dialog with DeepFilterNet3 Studio Audio" /> | <img src="docs/screenshots/batch-downloader.png" alt="Batch Recording Downloader" /> |

## Download & Install

### Linux — One-Line Auto-Installer (Recommended)

Automatically detects your distribution (**Ubuntu 24.04 `.deb`**, **Arch/Manjaro/EndeavourOS `.pkg.tar.zst`**, **Fedora 41+ `.rpm`**, or self-contained **AppImage / Portable** for any other distro), verifies `SHA256SUMS.txt`, and sets up desktop menu & `connectpro://` deep-link integration:

```
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash

```

Optional flags:

```
# Force self-contained AppImage (no root/sudo needed)
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method appimage

# Force FUSE-free portable bundle (no root/sudo or FUSE needed)
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method portable

# Uninstall user-local AppImage/portable installation
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --uninstall

```

### Manual Downloads

Grab the latest prebuilt package for your platform from the [**Releases**](https://github.com/amirreza-a2a/libreconnect/releases) page:

| Platform | Package | Install / Run | 
| ----- | ----- | ----- | 
| **Windows 10 / 11 (x64)** | `*-win64-setup.exe` | Run installer (self-contained: Qt 6, `libmpv`, `FFmpeg`/`ffprobe`; no Admin required) | 
| **Windows 10 / 11 (Portable)** | `*-win64-portable.zip` | Extract and run `libreconnect.exe` | 
| **Linux — Universal (AppImage)** | `*-x86_64.AppImage` | `chmod +x LibreConnect-*.AppImage && ./LibreConnect-*.AppImage` | 
| **Linux — Portable (No FUSE)** | `*-linux-x86_64-portable.tar.gz` | Extract and run `./run-libreconnect.sh` | 
| **Ubuntu 24.04 (x64)** | `*-ubuntu24.04-amd64.deb` | `sudo apt install ./LibreConnect-*-ubuntu24.04-amd64.deb` | 
| **Fedora 41 (x64)** | `*-fedora41-x86_64.rpm` | `sudo dnf install ./LibreConnect-*-fedora41-x86_64.rpm` *(requires RPM Fusion Free for `mpv-libs`/`ffmpeg`)* | 
| **Arch / Manjaro / EndeavourOS** | `*-arch-x86_64.pkg.tar.zst` | `sudo pacman -U ./LibreConnect-*-arch-x86_64.pkg.tar.zst` | 

## Build from Source

### Ubuntu 24.04

```
sudo apt install build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev qt6-tools-dev qt6-webengine-dev qt6-pdf-dev qt6-websockets-dev \
  libmpv-dev ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/libreconnect

```

You can also open a `.zip` recording or a `connectpro://` link directly from the terminal:

```
./build/libreconnect ~/Downloads/lecture.zip

```

### Fedora 41

```
sudo dnf install cmake ninja-build pkgconf-pkg-config gcc-c++ \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qttools-devel qt6-linguist qt6-qtwebengine-devel \
  qt6-qtwebsockets-devel mpv-libs-devel mesa-libGL-devel ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

```

### Arch Linux

```
sudo pacman -S --needed base-devel cmake ninja pkgconf \
  qt6-base qt6-declarative qt6-tools qt6-webengine qt6-websockets mpv ffmpeg

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

```

### Local Packaging & Tests

```
# Run unit tests
ctest --test-dir build --output-on-failure

# Build a .deb (Ubuntu) or .rpm (Fedora) package locally
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j"$(nproc)"
(cd build && cpack -G DEB) # or: cpack -G RPM

```

## Documentation

* [**Architecture**](docs/ARCHITECTURE.md): module map, Mermaid dataflows, and core engineering invariants.
* [**Troubleshooting**](docs/TROUBLESHOOTING.md) ([فارسی](docs/TROUBLESHOOTING.fa.md)): fixes for subtitles, university login/VPN, missing PDFs, Linux Wayland/Qt, FFmpeg, and redacted debug logs.
* [**Contributing**](CONTRIBUTING.md): build prerequisites (Ubuntu, Arch, Fedora, Windows), verification gates, and PR checklist.
* [**Changelog**](CHANGELOG.md): release history and unreleased changes.

## License

Licensed under the [GNU General Public License v3.0](LICENSE).