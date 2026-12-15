# LibreConnect — Agent Engineering Guide (AGENTS.md)

Single Source of Truth for coding agents working on **LibreConnect** (cross-platform Linux + Windows native desktop client and offline ZIP player for Adobe Connect).

## 1. Skills & MCP Routing (When to Use What)

- **`qt-qml`**: Load before creating or editing any `qml/*.qml` file (enforce unversioned QML imports, `qsTr()`, RTL/BiDi safety, and `Loader` lifecycle safety — never destroy a `Loader` before emitting its action signal).
- **`qt-cmake-project`**: Load before modifying `CMakeLists.txt`, `qt_add_qml_module`, `qt_add_resources`, or CPack (`DEB`/`RPM`/Windows) rules.
- **`cpp-pro`**: Load for C++20/23 implementation or refactoring (RAII, thread safety, zero warnings under GCC/Clang `-Wall -Wextra` and MSVC `/W4 /utf-8 /permissive-`).
- **`context7` MCP**: Use for authoritative versioned docs on Qt 6.4–6.8, QML, CMake, `libmpv`, and `FFmpeg` (`libavfilter`) rather than guessing APIs or filter flags.
- **`codebase-memory-mcp`**: Use graph-first queries (`search_graph`, `trace_path`, `get_code_snippet`) to locate symbols and call paths before reading large files.

## 2. Tech Stack & Cross-Platform Rules

- **Language & Build:** C++20 (`CMAKE_CXX_STANDARD 20`), Qt 6 (minimum Qt 6.4 for Ubuntu 24.04; also supports Qt 6.5–6.8+ on Windows), QML, CMake + Ninja.
  - Always use Qt 6 CMake APIs (`qt_standard_project_setup()`, `qt_add_executable`, `qt_add_qml_module`). Never use `qt5_*` macros, qmake `.pro` files, or hand-written `.qrc` files for QML.
  - Never add version numbers to QML imports (`import QtQuick`, never `import QtQuick 2.15`).
  - Keep `qml/Main.qml` as a shallow bootstrap file; split screens/panels into PascalCase `qml/*.qml` files and wrap all user-visible QML strings in `qsTr()`.
- **Cross-Platform Discipline (Linux + Windows):**
  - Never hardcode `/tmp`, `$HOME`, or Linux-only paths in C++; use `QStandardPaths`, `QDir`, and `QTemporaryDir`.
  - Keep `QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL)` and `std::setlocale(LC_NUMERIC, "C")` in `main.cpp` so `libmpv` renders identically on Linux (Wayland/X11) and Windows.
  - Isolate OS-specific integrations (`connectpro://` protocol handler, file associations) inside `src/platform/`.

## 3. Storage, Upgrade Safety & Test Isolation Invariants

- **Stable App Identity:** Never rename `OrganizationName` or `ApplicationName` (`"LibreConnect"`) — existing users' settings, bookmarks, and `QtWebEngine` SSO sessions depend on them.
- **Model/Plugin Storage & Migrations:** Store downloaded models/plugins (`bd.rnnn`, `DeepFilterNet3`) under `QStandardPaths::AppLocalDataLocation` (Windows `%LOCALAPPDATA%`, Linux `~/.local/share/LibreConnect/LibreConnect/`), never `AppDataLocation` (Windows Roaming). Increment `app/settingsVersion` in `AppSettings` for any future schema migration.
- **Strict Test Isolation:** Every test in `tests/LiveTests.cpp` MUST run with `QStandardPaths::setTestModeEnabled(true)` and isolated `QSettings` inside `QTemporaryDir`; tests must NEVER modify `~/.config/LibreConnect/LibreConnect.conf` or real user data.

## 4. Architectural Invariants

- **Offline ZIP Player (Zero Re-encoding):**
  - Type A (Screenshare): `screenshare*.flv` + `cameraVoip*.flv` + `.xml` metadata.
  - Type B (Audio + Slides/Whiteboard + Chat): `cameraVoip*.flv` (often `nellymoser` 22050 Hz) + `ftchat*.xml` (`setHistory6` / `sendMessage6`) + `ftcontent*.xml` (`setPdfContentSo`, `setWBSo`, `setPointerSo`) with no `screenshare*.flv`.
  - Never force H.264 re-encoding just to play a recording; generate `# mpv EDL v0` timelines and play `.flv` natively via `libmpv`.
- **Audio Enhancement (`AudioFilterChain`, `MpvItem`, `FfmpegPlanBuilder`, `DeepFilterManager`):**
  - Maintain a single source of truth for `VoiceEnhanceMode` (`Off`/`Clear`/`Studio`).
  - Always place `aresample=48000` before `arnndn` and `aresample=48000,aformat=channel_layouts=mono` before `deep_filter_mono`.
  - Preserve async `MPV_EVENT_LOG_MESSAGE` fallback (`DeepFilterLadspa` → `NeuralArnndn` → `SpectralAfftdn`) and explicit `-ar 44100` after `loudnorm` in both MP4 and M4A exports.
- **Adobe Connect Sessions (`WebSessionManager`):**
  - Never overwrite `web/serverBaseUrl` with generic university portals (`sess.*`, `lms.*`, `golestan.*`).
  - Keep the persistent `QtWebEngine` profile PDF download fallback for Qt 6.4 cookie-store quirks.

## 5. Development Workflow & Standard Verification Gate

- Work in small, verifiable tickets (`docs/tickets/Txx.md`).
- Run the full verification gate before reporting completion:
  ```bash
  cmake -B build -G Ninja && cmake --build build -j"$(nproc)" && QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -V
  ```
