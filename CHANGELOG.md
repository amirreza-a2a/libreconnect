# Changelog

All notable changes to LibreConnect are documented in this file.

The format follows [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Architecture reference ([`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)) with Mermaid diagrams and post-Phase 2A/2B invariants, contributor guide ([`CONTRIBUTING.md`](CONTRIBUTING.md)), Persian end-user troubleshooting guide ([`docs/TROUBLESHOOTING.md`](docs/TROUBLESHOOTING.md)), this changelog, and GitHub issue/PR templates (`.github/ISSUE_TEMPLATE/`, `.github/PULL_REQUEST_TEMPLATE.md`).
- Modular CTest layout splitting tests into 6 parallel suites (`CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, `QmlSmokeTests`) with expanded coverage.
- CI hardening with an Ubuntu 24.04 ASan/UBSan sanitizer job (`-DLIBRECONNECT_ENABLE_SANITIZERS=ON`), `qmllint -I build qml/*.qml`, and Windows QTest failure log capture.
- Repository engineering workflow documentation (`AGENTS.md` and `docs/AGENT_SKILLS_WORKFLOW.md`).

### Changed

- Decomposed `LiveRoomClient` and `WebSessionManager` into cohesive C++20 modules (`LiveProtocolCodec`, `LiveRoomState`, `LiveMediaRelay`, `ServerProfileStore`, `HostCookieStore`, `DownloadPayloadUtils`).
- Modularized `NativeLivePanel`, `LiveClassView`, and `SettingsDialog` into reusable Qt 6.4-safe QML components (`NativeLiveHeaderBar`, `NativeLiveSidebar`, `NativeLiveDevicePopup`, `LiveClassToolbar`, `LiveHiddenBridge`, `LiveWebDialogs`, `SettingsSectionCard`, `SettingsToggleRow`, `SettingsPlaybackSection`, `SettingsServerSection`, `SettingsPrivacySection`).
- Updated `README.md` with the latest features, fixed screenshot gallery and repository links, and linked developer/user documentation.
- Updated `AGENTS.md` and `docs/AGENT_SKILLS_WORKFLOW.md` test-routing guidance to reference all 6 CTest suites.

### Fixed

- Grouped burst chat messages and prevented overlapping cue timestamps in `SrtSubtitleWriter` (`1.5 s` burst window, max `4` lines per cue, `100 ms` cue gap, minimum readable duration).
- Windows named pipe IPC in `SingleInstanceGuard`: switched client connect to `QIODevice::ReadWrite`, added graceful `waitForDisconnected()`, and drained initial buffered bytes immediately on connection.
- Multi-university slug matching, SSO error classification, download cookie handling, batch download fallback, and redacted diagnostics in web/live modules.
- Windows IPC client test threading in `CoreTests`.

## [0.8.3] - 2026-12-17

### Added

- Offline library UI upgrade with course folder management, sorting, search, rename/move metadata migration, and automatic live recording folder routing.
- Cross-platform CTest execution, clean-PATH release bundle verification, and expanded core/export unit tests.
- Native C++ FLV duration probe fallback (`probeFlvNative()`) alongside bundled `ffprobe`.

### Fixed

- Bundled `ffprobe` on Windows releases so recording duration probing works without external tools.
- Replaced PowerShell `Expand-Archive` with .NET `ZipFile` (with zip-slip validation) for reliable Unicode/Persian `.zip` extraction on Windows.
- Marked `*.rnnn binary` in `.gitattributes` to prevent CRLF corruption of `bd.rnnn` on Windows checkouts.
- Fixed collapsed RTL QML menus, blank folder icon, and header overflow in the library panel.
- Fixed Windows offscreen `QSG` test crash, Qt 6.8 test compatibility (including releasing the PDF handle before cleanup), unbuffered QTest output (`-o -,txt`), and PowerShell path resolution in CI.
- Fixed release smoke checks by unlinking the `AppRun` symlink, temporarily staging `libqoffscreen.so` in the portable Linux check, and bundling `qoffscreen.dll` in the Windows clean-PATH smoke copy.

## [0.8.2] - 2026-12-15

### Added

- Native Live Mode zero-reencode recording (`LiveSessionRecorder`): raw FLV capture, `creationTime` XML, sanitized `ftchat_live.xml`, crash-safe staging, and async streaming ZIP STORE writing.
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
- Hardened live recording XML sanitization, reconnect auto-record, and toolbar layout.
- Fixed `BatchDownloadDialog` Play flow and prevented generic university portals from overwriting `web/serverBaseUrl`.
- Parsed `onResponder` chat history, fixed QML `TypeError` / binding loop issues, guarded live `mpv` seeks, auto-accepted WebEngine `beforeunload` dialogs silently, and hardened trusted Adobe host media permissions and JS dialog coercion.
- Hardened publish rights parsing, self-echo suppression, async `QProcess` cleanup, and audio bar wrapping.
- Prevented `pipefail` `SIGPIPE` in `install.sh` when resolving the latest release.

## [0.8.1] - 2026-12-14

### Added

- Modular architecture refactor, universal multi-server support, and `connectpro://` deep-link integration (labeled `v0.7.0` in commit `47ac344`; first released in `v0.8.1`).
- Lazy PDF rendering, HTML5 Flash redirect handling, and Native Live Mode WebSocket client (beta).
- Live protocol improvements: `swfParam` bootstrap parsing, observer script injection, `SOSync`/`FtChat`/`NetStream` handshake, `arg_0` attendee/chat unwrapping, `LiveFlvMuxer`, chunk reassembly, and session handoff.
- Universal Linux AppImage and portable bundle builds, native Fedora 41 RPM packaging, and Arch Linux `PKGBUILD` packaging.

### Fixed

- Auto-submitted `downloadForm` interstitials and delegated PDF downloads to the persistent `QtWebEngine` profile.
- Fixed `PKGBUILD` formatting, Windows FFmpeg download mirror, AppImage `qtserialport` dependency, `qmake` discovery in AppImage builds, and local source building in the Arch release job.

[Unreleased]: https://github.com/amirreza-a2a/libreconnect/compare/v0.8.3...HEAD
[0.8.3]: https://github.com/amirreza-a2a/libreconnect/compare/v0.8.2...v0.8.3
[0.8.2]: https://github.com/amirreza-a2a/libreconnect/compare/v0.8.1...v0.8.2
[0.8.1]: https://github.com/amirreza-a2a/libreconnect/compare/v0.5.1...v0.8.1
