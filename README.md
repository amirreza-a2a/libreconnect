# LibreConnect (Milestone 1 — Offline ZIP Player)

Cross-platform native desktop client & instant offline ZIP recording player for Adobe Connect, built with **C++20 + Qt 6 / QML + libmpv**.

## Milestone 1 Features
- Opens downloaded Adobe Connect `.zip` recordings in **under 2 seconds** with **zero H.264 / audio re-encoding**.
- Handles both recording types:
  - **Screenshare + Audio** (`screenshare*.flv` + `cameraVoip*.flv`)
  - **Audio + Slides/Whiteboard + Chat** (`cameraVoip*.flv` + `ftchat*.xml` + `ftcontent*.xml`, e.g. `elec1C1.zip`)
- Native `libmpv` playback inside QML (`nellymoser`, H.264, Flash ScreenVideo) with instant seek and speed control (`1x`, `1.25x`, `1.5x`, `2x`).
- Time-synced Persian RTL chat panel parsed from `ftchat*.xml` with click-to-seek.

## Build on Ubuntu 24.04

```bash
cmake -B build -G Ninja
cmake --build build
./build/libreconnect
```

You can also pass a `.zip` file directly from the terminal:

```bash
./build/libreconnect ~/Downloads/elec1C1.zip
```
