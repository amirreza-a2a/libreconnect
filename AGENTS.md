# LibreConnect — Agent Engineering Guide (AGENTS.md)

This file is the Single Source of Truth for all coding agents working on **LibreConnect** (a cross-platform Linux + Windows native desktop client and instant offline ZIP player for Adobe Connect).

## Tech Stack & Hard Rules

1. **Language & Build:**
   - C++20 (`CMAKE_CXX_STANDARD 20`), Qt 6 (minimum Qt 6.4 for Ubuntu 24.04 compatibility; also supports Qt 6.5–6.8+ on Windows), QML, CMake + Ninja.
   - Always use Qt 6 CMake APIs (`qt_standard_project_setup()`, `qt_add_executable`, `qt_add_qml_module`). Never use `qt5_*` macros, qmake `.pro` files, or hand-written `.qrc` files for QML.
   - Never add version numbers to QML imports (`import QtQuick`, never `import QtQuick 2.15`).
   - Keep `qml/Main.qml` as a shallow bootstrap file only; split screens/panels into separate PascalCase QML files.
   - Wrap all user-visible QML strings in `qsTr()`.

2. **Cross-Platform Discipline (Linux + Windows):**
   - Never hardcode `/tmp`, `$HOME`, or Linux-only paths in C++; always use `QStandardPaths`, `QDir`, and `QTemporaryDir`.
   - Keep `QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL)` and `std::setlocale(LC_NUMERIC, "C")` in `main.cpp` so `libmpv` renders identically on Linux (Wayland/X11) and Windows.
   - Isolate OS-specific integrations (`connectpro://` protocol handler, file associations) inside `src/platform/`.

3. **Offline ZIP Player Architecture (Zero Re-encoding):**
   - Adobe Connect ZIPs come in two real-world formats:
     - **Type A (Screenshare):** Contains `screenshare*.flv` + `cameraVoip*.flv` + `.xml` metadata.
     - **Type B (Audio + Slides/Whiteboard + Chat):** Contains `cameraVoip*.flv` (often `nellymoser` 22050 Hz) + `ftchat*.xml` (`setHistory6` / `sendMessage6`) + `ftcontent*.xml` (`setPdfContentSo`, `setWBSo`, `setPointerSo`) with NO `screenshare*.flv`.
   - Never force H.264 re-encoding just to play a recording. Generate `# mpv EDL v0` timelines and play `.flv` natively via `libmpv`.

4. **Development Workflow:**
   - Work in small, verifiable tickets (`docs/tickets/Txx.md`).
   - Always build with `cmake -B build -G Ninja && cmake --build build` before reporting completion.
