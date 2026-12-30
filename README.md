<p align="center">
<img src="resources/icons/libreconnect-128.png" width="112" height="112" alt="LibreConnect Logo" />
</p>

<h1 align="center">LibreConnect</h1>

<p align="center">
<strong>Cross-platform native desktop client, instant offline ZIP player, offline Persian/English AI transcriber &amp; study-pack builder, automatic screenshare-to-PDF slide extractor, studio noise-cancelling exporter, live recorder, and batch downloader for Adobe Connect.</strong>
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

* **Instant Offline `.zip` Player (< 2s load) & Instructor Webcam:** Plays downloaded Adobe Connect recordings natively with **libmpv** — zero pre-conversion, supporting Screenshare + Multi-Track Audio, Audio + Vector Whiteboard + PDF/PowerPoint Slides, synchronized offline instructor webcam (PiP or main-stage), and **Smart Silence Skipping** (`2.0x`–`4.0x` speed-up or Soft Jump over long silences).

* **Offline Persian & English AI Transcription (TinyASR):** Built-in local speech-to-text with Silero VAD, punctuation, live player subtitles, click-to-seek **Transcript** sidebar, **cross-session transcript search** across your entire library, and a background **batch transcription queue**.

* **AI Study Pack & Custom Prompt Templates:** Turn any lecture into slide-aligned Markdown Study Packs, companion PDFs, or ready-to-paste AI prompts with **7 editable built-in presets** (Lecture Notes, Summary, Exam Bank, Formulas, Anki Flashcards, **Quarto / XeLaTeX `.qmd`**, and **Bilingual Study**), custom template CRUD, smart `{{...}}` placeholders, JSON import/export, and automatic file fallback for long lectures.

* **Automatic Screenshare-to-PDF Slide Extraction & Native PowerPoint:** Detects unique lecture slides directly from screenshare video with an interactive ROI crop picker, scroll-stitching, non-content filtering, **CrispDocument / PrintBw** ink-safe enhancement, and whitespace-aware PDF re-pagination — alongside native Adobe Presenter PowerPoint rendering and automatic missing-PDF recovery via **Qt PDFium**.

* **AI Studio Audio & Real-Time Noise Cancellation:** Built-in **Studio** (**DeepFilterNet3** LADSPA + EQ + `-16 LUFS` loudness leveling) and **Clear** (**RNNoise** + dynamic normalization) modes for crystal-clear voice playback in real time and in exported files.

* **Flexible Video, Podcast & Slide Exporter:** Export full lectures or custom start/end ranges to **Telegram-ready MP4 (720p)**, **Full HD MP4 (1080p)**, **Audio-only M4A**, compact **Pre-Exam Audio Review (`48k` mono M4A with silence removal)**, or **Slides & Whiteboard PDF**, with dual-track Chat + Speech subtitles, organized `Exports/{Media,Slides,Study}` folders, and one-click **Reveal in File Manager**.

* **Course Library, Live Classes & Smart Batch Downloader:** Organize courses with Jalali/Gregorian dates, bookmarks, auto-resume, and clickable Persian RTL chat; join live sessions via **QtWebEngine** or **Native Live Mode (Beta)**, **record live classes losslessly** into offline `.zip` archives, and batch-download full university courses (Shiraz SESS, SBU Moodle, and generic Adobe Connect portals).

* **Bilingual UI & Full Accessibility:** Instant live switching between **English (LTR)** and **Persian (RTL)**, plus full **NVDA / JAWS / Orca** screen-reader support, spoken live status (`Alt+S`), landmark cycling (`F6` / `Shift+F6`), tab shortcuts (`Alt+1` / `Alt+2`), focus rings, and complete keyboard navigation.

## Screenshots

| AI Study Prompt Manager & Templates | Export Dialog (MP4, Audio Review, PDF & Dual Subtitles) |
| ----- | ----- |
| <img src="docs/screenshots/ai-prompts.png" alt="AI Study Prompt Manager with 7 Editable Presets, Smart Placeholders, and Auto-File Threshold" /> | <img src="docs/screenshots/export-studio.png" alt="Export Dialog with MP4, Audio Review, PDF Slides, DeepFilterNet3 Studio, and Chat + Speech Subtitles" /> |
| **Screenshare Playback, Smart Silence Skip & Studio Audio** | **University Portal & Batch Downloader** |
| <img src="docs/screenshots/player-screenshare.png" alt="Offline Screenshare Playback with Smart Silence Skip and Studio Audio" /> | <img src="docs/screenshots/batch-downloader.png" alt="Batch Recording Downloader" /> |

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