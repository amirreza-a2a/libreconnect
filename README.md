&lt;p align=&quot;center&quot;&gt;
  &lt;img src=&quot;resources/icons/libreconnect-128.png&quot; width=&quot;112&quot; height=&quot;112&quot; alt=&quot;LibreConnect Logo&quot; /&gt;
&lt;/p&gt;

&lt;h1 align=&quot;center&quot;&gt;LibreConnect&lt;/h1&gt;

&lt;p align=&quot;center&quot;&gt;
  &lt;strong&gt;Cross-platform native desktop client, instant offline ZIP recording player, batch downloader, and shareable video exporter for Adobe Connect.&lt;/strong&gt;
  &lt;br /&gt;
  کلاینت دسکتاپ بومی، پخش‌کنندهٔ فوری جلسات ضبط‌شده، دانلودر دسته‌جمعی و خروجی‌گیر ویدیو برای کلاس‌های ادوبی کانکت
&lt;/p&gt;

&lt;p align=&quot;center&quot;&gt;
  &lt;a href=&quot;https://github.com/amirreza-a2a/libreconnect/releases&quot;&gt;&lt;img src=&quot;https://img.shields.io/github/v/release/amirreza-a2a/libreconnect?style=flat-square&amp;color=2563eb&quot; alt=&quot;Latest Release&quot; /&gt;&lt;/a&gt;
  &lt;a href=&quot;LICENSE&quot;&gt;&lt;img src=&quot;https://img.shields.io/badge/license-GPL--3.0-22c55e?style=flat-square&quot; alt=&quot;License: GPL-3.0&quot; /&gt;&lt;/a&gt;
  &lt;img src=&quot;https://img.shields.io/badge/Qt-6.4%2B-41cd52?style=flat-square&quot; alt=&quot;Qt 6&quot; /&gt;
  &lt;img src=&quot;https://img.shields.io/badge/Platform-Windows%20%7C%20Linux-38bdf8?style=flat-square&quot; alt=&quot;Platform: Windows | Linux&quot; /&gt;
&lt;/p&gt;

## Key Features

- **Instant Offline `.zip` Player (< 2s load):** Plays downloaded Adobe Connect recordings natively with **libmpv** — zero pre-conversion, supporting both Screenshare + Audio and Audio + Vector Whiteboard + PDF Slides.
- **Synchronized Whiteboard, Lazy PDFium & Automatic PDF Download:** Renders vector strokes, shapes, laser pointer, and multi-PDF zoom/scroll sync via native **Qt PDFium** (with async `pdftoppm` fallback). When an instructor's PDF is missing from the `.zip` archive, LibreConnect automatically downloads it from your university's Adobe Connect server using your persistent session.
- **Live Classes, Multi-Server & `connectpro://` Deep-Links:** Attend live classes across any Adobe Connect server via built-in **QtWebEngine** (plus experimental **Native Live Mode Beta** over WebSocket/FLV), log in once via university SSO, open `connectpro://` links directly from your browser, and archive full courses with the **Smart Single & Batch Recording Downloader**.
- **Pro Lecture Player & Persian RTL Chat:** Resizable 3-pane layout with responsive drawers, Cinema Fullscreen HUD, clickable `ftchat*.xml` Persian RTL chat, hover timeline preview, bookmarks, auto-resume, playback speed (`0.5x`–`3x`), and **Voice Boost** (`highpass` + `dynaudnorm`).
- **Shareable Video & Audio Exporter:** Export any recording to **Telegram-ready MP4 (720p)**, **Full HD MP4 (1080p)**, or **Audio-only M4A**, with optional Voice Boost and soft UTF-8 Persian chat subtitles (`mov_text`).

## Download & Install

### Linux — One-Line Auto-Installer (Recommended)

Automatically detects your distribution (**Ubuntu 24.04 `.deb`**, **Arch/Manjaro/EndeavourOS `.pkg.tar.zst`**, **Fedora 41+ `.rpm`**, or self-contained **AppImage / Portable** for any other distro), verifies `SHA256SUMS.txt`, and sets up desktop menu & `connectpro://` deep-link integration:

```bash
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash
```

Optional flags:

```bash
# Force self-contained AppImage (no root/sudo needed)
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method appimage

# Force FUSE-free portable bundle (no root/sudo or FUSE needed)
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method portable

# Uninstall user-local AppImage/portable installation
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --uninstall
```

### Manual Downloads

Grab the latest prebuilt package for your platform from the **[Releases](https://www.google.com/search?q=https%3A%2F%2Fgithub.com%2Famirreza-a2a%2Flibreconnect%2Freleases)** page:

| Platform | Package | Install / Run |
| :--- | :--- | :--- |
| **Windows 10 / 11 (x64)** | `*-win64-setup.exe` | Run installer (self-contained: Qt 6, `libmpv`, `FFmpeg`; no Admin required) |
| **Windows 10 / 11 (Portable)** | `*-win64-portable.zip` | Extract and run `libreconnect.exe` |
| **Linux — Universal (AppImage)** | `*-linux-x86_64.AppImage` | `chmod +x LibreConnect-*.AppImage && ./LibreConnect-*.AppImage` |
| **Linux — Portable (No FUSE)** | `*-linux-x86_64-portable.tar.gz` | Extract and run `./run-libreconnect.sh` |
| **Ubuntu 24.04 (x64)** | `*-ubuntu24.04-amd64.deb` | `sudo apt install ./LibreConnect-*-ubuntu24.04-amd64.deb` |
| **Fedora 41 (x64)** | `*-fedora41-x86_64.rpm` | `sudo dnf install ./LibreConnect-*-fedora41-x86_64.rpm` *(requires RPM Fusion Free for `mpv-libs`/`ffmpeg`)* |
| **Arch / Manjaro / EndeavourOS** | `*-arch-x86_64.pkg.tar.zst` | `sudo pacman -U ./LibreConnect-*-arch-x86_64.pkg.tar.zst` |

## Build from Source

### Ubuntu 24.04

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev qt6-webengine-dev qt6-pdf-dev qt6-websockets-dev \
  libmpv-dev ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/libreconnect
```

You can also open a `.zip` recording or a `connectpro://` link directly from the terminal:

```bash
./build/libreconnect ~/Downloads/lecture.zip
```

### Fedora 41

```bash
sudo dnf install cmake ninja-build pkgconf-pkg-config gcc-c++ \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtwebengine-devel \
  qt6-qtwebsockets-devel mpv-libs-devel mesa-libGL-devel ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### Arch Linux

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf \
  qt6-base qt6-declarative qt6-webengine qt6-websockets mpv ffmpeg

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### Local Packaging & Tests

```bash
# Run unit tests
ctest --test-dir build --output-on-failure

# Build a .deb (Ubuntu) or .rpm (Fedora) package locally
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j"$(nproc)"
(cd build && cpack -G DEB) # or: cpack -G RPM
```

## License

Licensed under the [GNU General Public License v3.0](https://www.google.com/search?q=LICENSE).
