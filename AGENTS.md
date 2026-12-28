# LibreConnect — Agent Engineering Guide (AGENTS.md)

Single Source of Truth for coding agents (`agy` and collaborators) working on **LibreConnect** (cross-platform Linux + Windows native desktop client, instant offline `.zip` player, lossless live recorder, and batch downloader for Adobe Connect).

> **Skill Routing & Workflows:** For the full skill catalog, task-to-skill routing matrix, and step-by-step playbooks tailored to this machine's installed skills, read [`docs/AGENT_SKILLS_WORKFLOW.md`](docs/AGENT_SKILLS_WORKFLOW.md) before starting non-trivial work.

## 1. Core Skills & MCP Quick Routing

- **`qt-qml`**: Load before creating or editing any `qml/*.qml` file (unversioned QML imports, `qsTr()`, RTL/BiDi safety, explicit menu widths + overlay clamping, and `Loader` lifecycle safety — never destroy a `Loader` before emitting its action signal).
- **`qt-cmake-project`**: Load before modifying `CMakeLists.txt`, `qt_add_qml_module`, `qt_add_resources`, or CPack (`DEB`/`RPM`/Windows) rules.
- **`cpp-pro`**: Load for C++20/23 implementation or refactoring (RAII, thread safety, zero warnings under GCC/Clang `-Wall -Wextra` and MSVC `/W4 /utf-8 /permissive-`).
- **`persian-writing` & `humanizer`**: Load when writing or editing Persian translations (`translations/libreconnect_fa.ts`), Persian docs (`README.fa.md`, `docs/TROUBLESHOOTING.fa.md`), or release notes (proper ZWNJ, Persian `ی`/`ک`, `هٔ`, natural phrasing). Keep `qsTr()` / `tr()` / `QCoreApplication::translate()` source strings in English.
- **`investigate-first` / `diagnosing-bugs` / `surgical-patch` / `tdd` / `verify-and-stop`**: Follow the playbooks in `docs/AGENT_SKILLS_WORKFLOW.md` for bug fixes, features, and refactors.
- **`context7` MCP**: Use for authoritative versioned docs on Qt 6.4–6.8, QML, CMake, `libmpv`, and `FFmpeg` (`libavfilter`) rather than guessing APIs or filter flags.
- **`codebase-memory-mcp` (`codebase-memory`)**: Use graph-first queries (`search_graph`, `trace_path`, `get_code_snippet`) to locate symbols and call paths before reading large files.

## 2. Tech Stack & Cross-Platform Rules

- **Language & Build:** C++20 (`CMAKE_CXX_STANDARD 20`), Qt 6 (minimum Qt 6.4 for Ubuntu 24.04; Qt 6.8+ on Windows CI), QML, CMake + Ninja.
  - Always use Qt 6 CMake APIs (`qt_standard_project_setup()`, `qt_add_executable`, `qt_add_qml_module`). Never use `qt5_*` macros, qmake `.pro` files, or hand-written `.qrc` files for QML.
  - Never add version numbers to QML imports (`import QtQuick`, never `import QtQuick 2.15`).
  - Keep `qml/Main.qml` as a shallow bootstrap file; split screens/panels into PascalCase `qml/*.qml` files and wrap all user-visible QML strings in `qsTr()`.
- **Cross-Platform Discipline (Linux + Windows):**
  - Never hardcode `/tmp`, `$HOME`, or Linux-only paths in C++; use `QStandardPaths`, `QDir`, and `QTemporaryDir`.
  - Keep `QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL)` and `std::setlocale(LC_NUMERIC, "C")` in `main.cpp` so `libmpv` renders identically on Linux (Wayland/X11) and Windows.
  - Keep OS-specific protocol/single-instance integrations (`connectpro://`, file associations) cleanly encapsulated in `src/core/ProtocolRegistrar.*` and `src/core/SingleInstanceGuard.*`.
  - **Windows Binary & Unicode ZIP Safety:**
    - Keep `*.rnnn binary` in `.gitattributes` so Windows checkouts never CRLF-corrupt `bd.rnnn`.
    - Release bundles (`.github/workflows/release.yml`) MUST ship both `ffmpeg[.exe]` AND `ffprobe[.exe]` alongside `libmpv`; keep `ffmpeg -i` and pure-C++ `probeFlvNative()` fallbacks in `TimelineEngine::probeDuration()`.
    - Preserve `.NET ZipFile` extraction with zip-slip validation on Windows so non-ASCII/Persian archive paths extract reliably.

## 3. Storage, Upgrade Safety & Test Isolation Invariants

- **Stable App Identity:** Never rename `OrganizationName` or `ApplicationName` (`"LibreConnect"`) — existing users' settings, bookmarks, and `QtWebEngine` SSO sessions depend on them.
- **Model/Plugin Storage & Migrations:** Store downloaded models/plugins (`bd.rnnn`, `DeepFilterNet3`) under `QStandardPaths::AppLocalDataLocation` (Windows `%LOCALAPPDATA%`, Linux `~/.local/share/LibreConnect/LibreConnect/`), never `AppDataLocation` (Windows Roaming). Increment `app/settingsVersion` in `AppSettings` for any future schema migration.
- **Library Metadata Integrity (`LibraryModel`):** Rename/move operations MUST migrate `resumePositions`, `bookmarks`, `pdfMappings`, and update `TimelineEngine::updateArchivePathIfMatching()`. Deletions use `QFile::moveToTrash()` (never silent permanent delete).
- **Strict Test Isolation:** Every test across the 6 CTest suites (`CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, `QmlSmokeTests`) MUST run with `QStandardPaths::setTestModeEnabled(true)` and isolated `QSettings` inside `QTemporaryDir`; tests must NEVER modify `~/.config/LibreConnect/LibreConnect.conf` or real user data.

## 4. Architectural Invariants

- **Offline ZIP Player (Zero Re-encoding):**
  - Type A (Screenshare): `screenshare*.flv` + `cameraVoip*.flv` + `.xml` metadata (also supports single-subfolder `.zip` archives).
  - Type B (Audio + Slides/Whiteboard + Chat): `cameraVoip*.flv` (often `nellymoser` 22050 Hz) + `ftchat*.xml` (`setHistory6` / `sendMessage6`) + `ftcontent*.xml` (`setPdfContentSo`, `setWBSo`, `setPointerSo`) with no `screenshare*.flv`.
  - Never force H.264 re-encoding just to play a recording; generate `# mpv EDL v0` timelines and play `.flv` natively via `libmpv`.
- **Audio Enhancement (`AudioFilterChain`, `MpvItem`, `FfmpegPlanBuilder`, `DeepFilterManager`):**
  - Maintain a single source of truth for `VoiceEnhanceMode` (`Off`/`Clear`/`Studio`).
  - Always place `aresample=48000` before `arnndn` and `aresample=48000,aformat=channel_layouts=mono` before `deep_filter_mono`.
  - **Active-Track-Only Studio LADSPA (`MpvItem`):** Never instantiate `libdeep_filter_ladspa.so` across multiple concurrent audio tracks (causes RTF > 1.0 underruns). Use 2-pass `syncAllTracks()` to attach Studio LADSPA only to the active track, keep `dynaudnorm=f=100:g=5:m=2.5:r=0.5:p=0.92`, and preserve the `1.0s` drift-seek tolerance + `2500ms` `filterPrimeUntilMs` grace window while `DeepFilterLadspa` is active.
  - Preserve async `MPV_EVENT_LOG_MESSAGE` fallback (`DeepFilterLadspa` -> `NeuralArnndn` -> `SpectralAfftdn`) and explicit `-ar 44100` after `loudnorm` in both MP4 and M4A exports.
- **Native Live Mode, Live Recording & Multi-University Sessions (`WebSessionManager`, `FormatUtils`, `LiveRoomBootstrap`, `LiveSessionRecorder`):**
  - Never overwrite `web/serverBaseUrl` with generic university portals (`sess.*`, `lms.*`, `golestan.*`); rely on `FormatUtils::isLikelyLmsWrapperUrl()` / `isLikelyAdobeConnectUrl()` and `buildZipDownloadCandidates()`.
  - Sync cookies before host requests (`syncCookiesForHost()`) and keep both `freshBootstrapFromWebViewRequested` / `connectWithBootstrapHtml()` (for SESS/SSO live auth) and the persistent `QtWebEngine` profile PDF download fallback (for Qt 6.4 cookie-store quirks).
  - `LiveSessionRecorder` MUST stay zero-reencode (raw FLV + `creationTime` XML + sanitized `ftchat_live.xml` + crash-safe staging + async streaming ZIP STORE writer) with Persian `ی`/`ک`/ZWNJ normalization in `resolveCourseTargetDir()`.
  - Keep `LIBRECONNECT_LIVE_DEBUG=1` diagnostic logs redacted (never log raw cookies, `BREEZESESSION`, or passwords).
- **Bilingual i18n (`TranslationManager`, `translations/libreconnect_fa.ts`):**
  - Keep all `qsTr()` / `tr()` / `QCoreApplication::translate()` source strings in English (zero Persian characters in source strings), regenerate `translations/libreconnect_fa.ts` with `lupdate src qml -no-obsolete -ts translations/libreconnect_fa.ts`, keep 0 `type="unfinished"` entries and exact `%N` parity, and place BiDi isolate marks (`\u2066...\u2069`) only in `.ts` where needed.
- **RTL QML Menus & Popups (`LibraryPanel.qml`, `LibraryDialogs.qml`):**
  - Always set explicit widths on RTL `Menu` / popup components and clamp placement via `popupMenuSafely()` so menus never collapse to slivers or overflow off-screen in RTL layouts.
- **Accessibility & Keyboard Navigation (`AccessibilityAnnouncer`, `qml/*.qml`):**
  - Every interactive control must be keyboard-reachable (`activeFocusOnTab: true`, visible `#93c5fd` 2px focus ring, `focusPolicy: Qt.StrongFocus` on buttons) and expose semantic `Accessible.role` + translated `Accessible.name` (mandatory on icon/symbol-only `AppButton`s, `TextInput`/`TextField`s, and `ComboBox`es).
  - Use `AccessibilityAnnouncer` (`QAccessibleAnnouncementEvent` on Qt 6.8+, live-region fallback on Qt 6.4–6.7) for status/toast/slide/transcription announcements, and keep single-key player shortcuts guarded via `itemConsumesTextInput()` / `itemConsumesSpaceKey()` / `itemConsumesArrowKeys()`.
  - Every modal/overlay dialog (`Accessible.Dialog`) MUST implement `focusPrimaryControl()` invoked via `Qt.callLater(root.focusPrimaryControl)` on open (`Component.onCompleted` and `onVisibleChanged`).
  - Preserve global accessibility navigation shortcuts (`F6`/`Shift+F6` landmark cycling, `Alt+1`/`Alt+2` tab switch, `Alt+S` spoken status summary) and pass `python3 cmake/check_qml_a11y.py qml` on every QML change.

## 5. Development Workflow & Standard Verification Gate

- Work in small, verifiable tickets or plans (`docs/tickets/Txx.md` or `docs/superpowers/plans/`).
- Add regression tests to the matching suite among the 6 modular CTest targets (`CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, `QmlSmokeTests`) for every bug fix or new core/player/live/web/export/QML behavior.
- Run the full verification gate before reporting completion (both locally and matching `.github/workflows/ci.yml` on Ubuntu 24.04 + Windows x64):
  ```bash
  cmake -B build -G Ninja && cmake --build build -j"$(nproc)" && QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure --parallel -V
  python3 cmake/check_qml_a11y.py --self-test && python3 cmake/check_qml_a11y.py qml
  ```
- For packaging or `install.sh` changes, also run `bash -n install.sh` and verify clean-environment smoke checks match `.github/workflows/release.yml`.
