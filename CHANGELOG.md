# Changelog

All notable changes to LibreConnect are documented in this file.

The format follows [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.10.0] - 2026-12-30

### Added

- **Full screen-reader & keyboard accessibility (#9):** Added `AccessibilityAnnouncer` (`QAccessibleAnnouncementEvent` on Qt 6.8+ with live-region fallback on Qt 6.4–6.7), `F6`/`Shift+F6` landmark cycling, `Alt+1`/`Alt+2` tab shortcuts, `Alt+S` status readout, keyboard-accessible sliders/toggles/dialogs, visible focus rings, and an automated QML accessibility audit (`cmake/check_qml_a11y.py`) in CI.
- **Automatic screenshare slide detection & post-processing (#4, #12):** Added `ScreenshareSlideDetector`, interactive ROI crop picker (`SlideCropDialog.qml`), and zero-dependency `SlidePostProcessor` (non-content/`Stop Sharing` filtering, `Original`/`CrispDocument`/`PrintBw` enhancement with colored-ink and dark-mode protection, bidirectional scroll stitching, revisit suppression, and whitespace-aware PDF re-pagination).
- **Slide-aligned Study Pack & companion PDF export (#5, #13):** Aligned transcript segments with slide transitions (including contiguous non-overlapping slide ranges and revisit spans), added companion PDF study pack export, and upgraded AI prompts to reference slide numbers.
- **Offline instructor webcam playback (#14, #17):** Extracted separate `webcamSegments()` from `cameraVoip_*.flv` streams in `TimelineEngine`, added video-only synchronized follower playback in `MpvItem`, and built lazy-loaded `WebcamStageOverlay.qml` with main-stage fallback and top-right PiP/expand/hide controls.
- **Cross-session transcript search & batch offline transcription (#6, #18):** Added library-wide transcript search (`LibraryTranscriptSearchModel`, `LibraryTranscriptSearchView.qml`) with Persian query normalization, background batch transcription queue (`BatchTranscriptQueue`, `LibraryBatchBar.qml`), resilient multi-track FLV transcription with per-segment checkpoints, and automatic transcript cache migration on rename/move.
- **Smart silence skipping, export range trim & audio review preset (#7, #19):** Added opt-in `SilenceSkipper` (`2.0x`–`4.0x` silence speed + hybrid Soft Jump for silences >5 s, reusing TinyASR word timestamps or on-demand FFmpeg `silencedetect`), start/end range trimming across all export modes with shifted Chat/Speech SRT subtitles, and the compact `audio_review` pre-exam podcast preset (`48k` mono M4A + `silenceremove`).
- **Custom AI prompt templates & organized exports (#20, #23):** Added persistent `AiPromptStore` and `PromptManagerDialog.qml` with 7 editable built-in presets (including **Quarto / XeLaTeX `.qmd`** and **Bilingual Study** with factory Reset), user template CRUD, JSON import/export, `{{...}}` smart placeholders, independent prompt language (`auto`/`fa`/`en`), script-aware token estimation with configurable auto-file fallback (`Exports/Study/*_study_pack.md`), centralized `ExportPathUtils` (`Exports/Media`, `Exports/Slides`, `Exports/Study`), and cross-platform `revealInFileManager()`.

### Fixed

- **Speech subtitle drift on Adobe Connect FLV streams (#15, #16):** Decoded `cameraVoip_*.flv` tracks with `-af aresample=16000:async=1:first_pts=0` in `TranscriptEngine::buildFfmpegDecodeArgs()` (bumping cache format to `v2`) to eliminate PTS-gap and late-start subtitle drift.
- **All-letter Adobe Connect recording slugs (#24):** Updated `FormatUtils::extractRecordingSlug()` and `LiveClassView.qml` to recognize 11–13 character all-letter `p`-slugs containing zero digits (e.g., `pdsqglsqcmqv`, `pjfhvhbmbtwi`, `pefsqjuyxqtg`) on non-portal hosts without false-positiving on common English UI paths.

## [0.9.3] - 2026-12-28

### Added

- **Offline Persian & English speech-to-text via TinyASR:** Integrated `dkaraush/tinyasr` (Rust C ABI static library) with on-demand model download (`TinyAsrManager`: bilingual `en-fa` and dedicated `fa` models plus Silero VAD and punctuation), native zlib streaming gzip decompression, and a dedicated `TranscriptEngine` + `TranscriptModel` worker pipeline.
- **Transcript sidebar, live subtitles & dual-track MP4 export:** Added `RightSidebarPanel` (Chat + Transcript tabs), `TranscriptPanel` with search, click-to-seek, and active-segment tracking, live subtitle overlay on the player canvas, standalone speech `.srt` export, and dual-track (`Chat` + `Speech`) MP4 subtitle muxing.
- **Copy for AI study prompts & Markdown Study Pack export:** Added `TranscriptStudyExport` and an interactive **Copy for AI** menu with 5 bilingual Persian/English study presets (Structured Lecture Notes, Concise Summary, Exam & Quiz Questions, Formulas & Key Concepts, Anki Flashcards), optional `[MM:SS]` timestamps and class chat inclusion, plus one-click `.md` Study Pack export ready for NotebookLM, Obsidian, or ChatGPT/Gemini.

### Changed

- **CI & Release packaging:** Enabled mandatory TinyASR (`-DLIBRECONNECT_REQUIRE_TINYASR=ON`) and Rust toolchain setup across Windows CI and all 5 release targets (Universal Linux AppImage/Portable, Ubuntu `.deb`, Fedora `.rpm`, Arch `.pkg.tar.zst`, and Windows x64 Portable/Installer), and added `testTinyAsrManagerAndCAbi` to the Windows clean-PATH bundle smoke verification.

## [0.9.2] - 2026-12-27

### Added

- **Native PowerPoint (`producer-hybrid` / `setPptLoaderSo`) slide deck support (#3):** Parse Adobe Connect PowerPoint content catalogs, synthesize `?download=zip` server URLs when `<downloadUrl>` is omitted, track `setPptLoaderSo` slide transitions and slide titles (ignoring `animationState` noise), and render Adobe Presenter HTML5 packages (`data/html/Project.js`) natively in C++ (`QJSEngine` + `QPainter`) with zero LibreOffice dependency. Also supports local `.pptx`/`.ppt` conversion via headless LibreOffice and exported `.pdf` files, with full Persian translations and unit tests.

### Fixed

- **Windows playback crash in `MSVCP140.dll` (`0xc0000005`) on older VC++ Redistributables (#2):** Bundle matching x64 MSVC CRT runtime DLLs (`msvcp140.dll`, `msvcp140_1.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`, `concrt140.dll`) alongside `libreconnect.exe` in both Portable ZIP and Inno Setup packages, verify their presence in CI, and define `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR` for MSVC as defense-in-depth.
- **Missing slide/PDF dialog manual picker:** Fixed a `Loader` teardown race in `MissingPdfDialog.qml` where clicking "Choose PowerPoint or PDF" closed the modal before `FileDialog.open()` could fire.
- **Player toolbar clipping on narrow windows:** Capped the active content badge width with elision and shortened the load button label so the Dark Board button never clips.

## [0.9.1] - 2026-12-23

### Fixed

- **MP4 export on Fedora `ffmpeg-free` (and other builds without `libx264`):** Auto-detect available H.264/MPEG-4 video encoders (`libx264` -> `libopenh264` -> `mpeg4`), emit encoder-appropriate CLI flags, and automatically step down on runtime encoder errors (including Fedora's `noopenh264` stub) in both `Screenshare` and `WhiteboardPipe` export pipelines (`FfmpegPlanBuilder`, `VideoExporter`).
- **FileDialog `.zip` visibility & `All files (*)` filter:** Stripped Unicode BiDi isolate characters from Persian `FileDialog` `nameFilters` that broke native Linux/portal glob matching, added case-insensitive uppercase globs (`*.zip *.ZIP`, `*.pdf *.PDF`), and added an `All files (*)` / `همهٔ فایل‌ها (*)` option to open and export file dialogs (`qml/Main.qml`, `qml/ExportDialog.qml`, `translations/libreconnect_fa.ts`).
- **A/V synchronization during playback and MP4 export:** Parsed millisecond-accurate `streamAdded` `<startTime>` offsets from Adobe Connect `mainstream.xml` in `TimelineEngine` (eliminating multi-second `<Date>` header skew while preserving wall-clock alignment for chat/whiteboard and fallback for archives without `mainstream.xml`), and replaced the wide `0.5 s`/`1.0 s` playback drift deadband in `MpvItem` with a closed-loop proportional speed-nudge + exact `hr-seek` drift controller (`evaluateAvSyncDrift()`).

## [0.9.0] - 2026-12-22

### Added

- Bilingual English and Persian UI (`TranslationManager`, Qt Linguist pipeline, first-run language picker, live language switcher, dynamic RTL/LTR layout, and complete Persian translation in `translations/libreconnect_fa.ts`).
- Bilingual documentation: [`README.fa.md`](README.fa.md), [`docs/TROUBLESHOOTING.fa.md`](docs/TROUBLESHOOTING.fa.md), English [`docs/TROUBLESHOOTING.md`](docs/TROUBLESHOOTING.md), architecture reference ([`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)) with Mermaid diagrams and post-Phase 2A/2B invariants, contributor guide ([`CONTRIBUTING.md`](CONTRIBUTING.md)), this changelog, and GitHub issue/PR templates (`.github/ISSUE_TEMPLATE/`, `.github/PULL_REQUEST_TEMPLATE.md`).
- SBU Moodle `mod/onlineclass` handling and session-preserved authentication for ZIP recording downloads (`10006bc`, refs `#1`).
- Modular CTest layout splitting tests into 6 parallel suites (`CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, `QmlSmokeTests`) with expanded coverage.
- CI hardening with an Ubuntu 24.04 ASan/UBSan sanitizer job (`-DLIBRECONNECT_ENABLE_SANITIZERS=ON`), `qmllint -I build qml/*.qml`, and Windows QTest failure log capture.
- Repository engineering workflow documentation (`AGENTS.md` and `docs/AGENT_SKILLS_WORKFLOW.md`).

### Changed

- Migrated all `qsTr()` / `tr()` / `QCoreApplication::translate()` source strings to English with proper Persian RTL typography and BiDi isolates in `translations/libreconnect_fa.ts`.
- Decomposed `LiveRoomClient` and `WebSessionManager` into cohesive C++20 modules (`LiveProtocolCodec`, `LiveRoomState`, `LiveMediaRelay`, `ServerProfileStore`, `HostCookieStore`, `DownloadPayloadUtils`).
- Modularized `NativeLivePanel`, `LiveClassView`, and `SettingsDialog` into reusable Qt 6.4-safe QML components (`NativeLiveHeaderBar`, `NativeLiveSidebar`, `NativeLiveDevicePopup`, `LiveClassToolbar`, `LiveHiddenBridge`, `LiveWebDialogs`, `SettingsSectionCard`, `SettingsToggleRow`, `SettingsPlaybackSection`, `SettingsServerSection`, `SettingsPrivacySection`).
- Replaced hardcoded Ubuntu-only `sudo apt install ffmpeg` warnings in `qml/ExportDialog.qml` and `src/export/VideoExporter.cpp` with OS-aware install hints for Windows (`winget install Gyan.FFmpeg` / `PATH`) and Linux package managers.
- Aligned version strings to `0.9.0` across `CMakeLists.txt`, `packaging/arch/PKGBUILD`, `src/main.cpp`, `src/core/DeepFilterManager.cpp`, `packaging/windows/installer.iss`, `.github/workflows/release.yml`, `.github/ISSUE_TEMPLATE/bug_report.yml`, and `packaging/linux/io.github.amirreza_a2a.LibreConnect.metainfo.xml` (also aligned `<project_license>` to `GPL-3.0-only` and backfilled `0.8.2`–`0.9.0` release entries).
- Updated `README.md` with the latest features, fixed screenshot gallery and repository links, and linked developer/user documentation.
- Updated `docs/TROUBLESHOOTING.md` and `docs/TROUBLESHOOTING.fa.md` to reflect OS-aware FFmpeg hints.
- Updated `AGENTS.md` and `docs/AGENT_SKILLS_WORKFLOW.md` test-routing guidance to reference all 6 CTest suites.

### Fixed

- Fixed `install.sh` fallback icon URL (`resources/icons/libreconnect.png`), preferred the installed `512x512` icon for portable installs, synced generated `.desktop` metadata (`Categories`, `MimeType`, `Version`, `StartupNotify`, `Comment`, `Keywords`) with `packaging/linux/libreconnect.desktop`, and registered `x-scheme-handler/adobeconnect` via `xdg-mime`.
- Loaded bundled Vazirmatn fonts in `QmlSmokeTests::initTestCase` and tightened `LibraryPanel` header spacing so the English title fits the 260 px sidebar.
- Grouped burst chat messages and prevented overlapping cue timestamps in `SrtSubtitleWriter` (`1.5 s` burst window, max `4` lines per cue, `100 ms` cue gap, minimum readable duration).
- Windows named pipe IPC in `SingleInstanceGuard`: switched client connect to `QIODevice::ReadWrite`, added graceful `waitForDisconnected()`, and drained initial buffered bytes immediately on connection.
- Multi-university slug matching, SSO error classification, download cookie handling, batch download fallback, and redacted diagnostics in web/live modules.
- Windows IPC client test threading in `CoreTests`.

## [0.8.3] - 2026-12-17

### Added

- Native Live Mode zero-reencode recording (`LiveSessionRecorder`): raw FLV capture, `creationTime` XML, sanitized `ftchat_live.xml`, crash-safe staging, and async streaming ZIP STORE writing.
- Offline library UI upgrade with course folder management, sorting, search, rename/move metadata migration, and automatic live recording folder routing.
- Cross-platform CTest execution, clean-PATH release bundle verification, and expanded core/export unit tests.
- Native C++ FLV duration probe fallback (`probeFlvNative()`) alongside bundled `ffprobe`.

### Fixed

- Hardened live recording XML sanitization, reconnect auto-record, and toolbar layout.
- Prevented `pipefail` `SIGPIPE` in `install.sh` when resolving the latest release.
- Bundled `ffprobe` on Windows releases so recording duration probing works without external tools.
- Replaced PowerShell `Expand-Archive` with .NET `ZipFile` (with zip-slip validation) for reliable Unicode/Persian `.zip` extraction on Windows.
- Marked `*.rnnn binary` in `.gitattributes` to prevent CRLF corruption of `bd.rnnn` on Windows checkouts.
- Fixed collapsed RTL QML menus, blank folder icon, and header overflow in the library panel.
- Fixed Windows offscreen `QSG` test crash, Qt 6.8 test compatibility (including releasing the PDF handle before cleanup), unbuffered QTest output (`-o -,txt`), and PowerShell path resolution in CI.
- Fixed release smoke checks by unlinking the `AppRun` symlink, temporarily staging `libqoffscreen.so` in the portable Linux check, and bundling `qoffscreen.dll` in the Windows clean-PATH smoke copy.

## [0.8.2] - 2026-12-15

### Added

- Three-mode voice enhancement (`Off` / `Clear` / `Studio`) with shared `AudioFilterChain`, bundled `bd.rnnn` (`arnndn`) model, 200% volume boost slider, and `-16 LUFS` `loudnorm` export mastering.
- `DeepFilterManager` with SHA-256-verified on-demand DeepFilterNet3 installation (CLI export pre-pass on Linux/Windows x86_64 and LADSPA real-time playback on Linux x86_64) plus Settings UI.
- Linux one-line auto-installer (`install.sh`).
- Native Live Mode outbound publish support: `FfmpegLocator`, `LiveFlvTagReader`, cross-platform `LiveMediaPublisher`, gated WebSocket wire debug logging, and student mic/cam UI.
- Webcam video (`cameraVoip`) reception alongside screenshare via the `FtStage` video pod.

### Changed

- Stored downloaded models/plugins under `QStandardPaths::AppLocalDataLocation` and tracked `app/settingsVersion` in `AppSettings`.
- Attached Studio filters (`DeepFilterLadspa` / `RNNoise`) only to active audio tracks via 2-pass `syncAllTracks()`, lowered `dynaudnorm` lookahead, added a drift-seek prime grace window, and tuned DeepFilterNet3 pause gain.
- Isolated `QSettings` and `QStandardPaths` in tests.
- Updated `README.md` with install and usage documentation and unescaped its HTML header formatting.
- Added initial `AGENTS.md` engineering guide.

### Fixed

- Added WebView-authenticated fresh bootstrap fallback and hardened cookie sync for live room authentication.
- Fixed `BatchDownloadDialog` Play flow and prevented generic university portals from overwriting `web/serverBaseUrl`.
- Parsed `onResponder` chat history, fixed QML `TypeError` / binding loop issues, guarded live `mpv` seeks, auto-accepted WebEngine `beforeunload` dialogs silently, and hardened trusted Adobe host media permissions and JS dialog coercion.
- Hardened publish rights parsing, self-echo suppression, async `QProcess` cleanup, and audio bar wrapping.

## [0.8.1] - 2026-12-14

### Added

- Modular architecture refactor, universal multi-server support, and `connectpro://` deep-link integration (labeled `v0.7.0` in commit `47ac344`; first released in `v0.8.1`).
- Lazy PDF rendering, HTML5 Flash redirect handling, and Native Live Mode WebSocket client (beta).
- Live protocol improvements: `swfParam` bootstrap parsing, observer script injection, `SOSync`/`FtChat`/`NetStream` handshake, `arg_0` attendee/chat unwrapping, `LiveFlvMuxer`, chunk reassembly, and session handoff.
- Universal Linux AppImage and portable bundle builds, native Fedora 41 RPM packaging, and Arch Linux `PKGBUILD` packaging.

### Fixed

- Auto-submitted `downloadForm` interstitials and delegated PDF downloads to the persistent `QtWebEngine` profile.
- Fixed `PKGBUILD` formatting, Windows FFmpeg download mirror, AppImage `qtserialport` dependency, `qmake` discovery in AppImage builds, and local source building in the Arch release job.

[Unreleased]: https://github.com/amirreza-a2a/libreconnect/compare/v0.10.0...HEAD
[0.10.0]: https://github.com/amirreza-a2a/libreconnect/compare/v0.9.3...v0.10.0
[0.9.3]: https://github.com/amirreza-a2a/libreconnect/compare/v0.9.2...v0.9.3
[0.9.2]: https://github.com/amirreza-a2a/libreconnect/compare/v0.9.1...v0.9.2
[0.9.1]: https://github.com/amirreza-a2a/libreconnect/compare/v0.9.0...v0.9.1
[0.9.0]: https://github.com/amirreza-a2a/libreconnect/compare/v0.8.3...v0.9.0
[0.8.3]: https://github.com/amirreza-a2a/libreconnect/compare/v0.8.2...v0.8.3
[0.8.2]: https://github.com/amirreza-a2a/libreconnect/compare/v0.8.1...v0.8.2
[0.8.1]: https://github.com/amirreza-a2a/libreconnect/compare/v0.5.1...v0.8.1
