# Architecture

LibreConnect is a C++20 and Qt 6 desktop application compiled into a single static library (`libreconnect_lib`), a thin executable (`libreconnect` from [`src/main.cpp`](../src/main.cpp)), and six standalone CTest binaries. All 33 QML files live in the `LibreConnect` QML module (URI `LibreConnect`, version `1.0`) and talk directly to `QML_ELEMENT` C++ types inside `libreconnect_lib`.

## High-level architecture

```mermaid
flowchart LR
    subgraph UI["QML UI layer (qml/, 33 files)"]
        SHELL["Bootstrap & chrome<br/>Main, AppHeader, AppShortcuts"]
        SHARED["Shared controls<br/>AppButton, SpinnerRing, Sliders"]
        PLAYER_UI["Offline player & library<br/>PlayerView, ChatPanel, LibraryPanel, MissingPdfDialog"]
        LIVE_UI["Live class & native mode<br/>LiveClassView, NativeLivePanel, WebProfileHost"]
        DLG_UI["Dialogs & settings<br/>BatchDownloadDialog, ExportDialog, SettingsDialog"]
    end

    subgraph LIB["Static library (libreconnect_lib)"]
        CORE["src/core/<br/>Settings, audio filters, DeepFilter, library, IPC"]
        PLAYER["src/player/<br/>TimelineEngine, MpvItem, Whiteboard, ChatModel"]
        LIVE["src/live/<br/>LiveRoomClient, LiveProtocolCodec, Relay, Recorder"]
        WEB["src/web/<br/>WebSessionManager, Profiles, Cookies, Queue"]
        EXPORT["src/export/<br/>VideoExporter, DeckPdfExporter, ScreenshareSlideDetector, SRT"]
    end

    subgraph EXT["External engines & OS services"]
        MPV["libmpv (OpenGL FBO + headless audio)"]
        WEBENG["QtWebEngine (persistent Chromium profile)"]
        PDF["Qt PDFium (Qt6::Pdf) or pdftoppm"]
        FFMPEG["FFmpeg / ffprobe (export, capture, probing)"]
        DFN["DeepFilterNet3 (CLI + Linux LADSPA)"]
    end

    SHELL --> CORE
    SHARED --> PLAYER_UI
    SHARED --> LIVE_UI
    PLAYER_UI --> PLAYER
    PLAYER_UI --> CORE
    LIVE_UI --> LIVE
    LIVE_UI --> WEB
    DLG_UI --> WEB
    DLG_UI --> EXPORT
    DLG_UI --> CORE

    PLAYER --> MPV
    PLAYER --> PDF
    PLAYER --> FFMPEG
    CORE --> DFN
    CORE --> FFMPEG
    WEB --> WEBENG
    LIVE --> MPV
    LIVE --> FFMPEG
    EXPORT --> FFMPEG
    EXPORT --> DFN
```

## Subsystem inventory

Inside `src/`, five subdirectories hold 36 header files and 36 implementation files, alongside `src/main.cpp` (an empty `src/platform/` directory also exists as a placeholder).

### Entrypoint

- [`src/main.cpp`](../src/main.cpp): Configures `QSGRendererInterface::OpenGL`, initializes `QtWebEngineQuick`, sets `"LibreConnect"` as both organization and application name, sets `LC_NUMERIC` to `"C"`, loads bundled Vazirmatn fonts, parses CLI targets (`.zip` path or `connectpro://` / `https://` / `http://` URL), enforces single-instance handoff via `SingleInstanceGuard`, and loads `LibreConnect/Main`.

### `src/core/` (10 headers, 10 `.cpp`)

Classes:

- `AppSettings` (`QML_ELEMENT`): `QSettings`-backed preferences with `app/settingsVersion` migration (`kCurrentSettingsVersion = 1`) and `ui/language` persistence (`"fa"` / `"en"`).
- `TranslationManager` (`QML_ELEMENT`): Live English/Persian switcher managing `QTranslator` (`:/i18n/libreconnect_fa.qm` compiled from `translations/libreconnect_fa.ts` via `qt_add_lrelease`), `QGuiApplication::setLayoutDirection()`, and `QQmlEngine::retranslate()`.
- `DeepFilterManager` (`QML_ELEMENT`): On-demand SHA-256-verified downloader and lifecycle manager for DeepFilterNet3 v0.5.6 (`deep-filter` CLI on Linux/Windows x86_64, plus `libdeep_filter_ladspa.so` on Linux x86_64) stored under `QStandardPaths::AppLocalDataLocation`.
- `DeepLinkParser`: Stateless parser and validator for `connectpro://`, `adobeconnect://`, and HTTP(S) room URLs (`ParsedDeepLink`).
- `FfmpegLocator` and `ScopedFfmpegProcess` (inside `namespace LibreConnect`): Cross-platform `ffmpeg` discovery, cached device/encoder probing (`pulse`, `alsa`, `v4l2`, `dshow`), and RAII subprocess termination.
- `LibraryModel` (`QML_ELEMENT`, global namespace; `LibraryEntry` is in `namespace LibreConnect`): Course folder and `.zip` recording catalog with search, sorting, rename/move metadata migration (`resumePositions`, `bookmarks`, `pdfMappings`), and `QFile::moveToTrash()` deletion.
- `ProtocolRegistrar` (`QML_ELEMENT`): OS-level `connectpro://` and `adobeconnect://` URL scheme registration.
- `SingleInstanceGuard` (`QML_ELEMENT`, `QML_UNCREATABLE`): Per-user `QLocalServer` / `QLocalSocket` IPC forwarder using a SHA-256-hashed socket name (`libreconnect-ipc-<12hex>`).

Free-function namespaces:

- `namespace LibreConnect` ([`AudioFilterChain.h`](../src/core/AudioFilterChain.h)): `VoiceEnhanceMode` (`Off`, `Clear`, `Studio`), `StudioBackend` (`None`, `SpectralAfftdn`, `NeuralArnndn`, `DeepFilterLadspa`), bundled `bd.rnnn` extraction/verification, FFmpeg filtergraph escaping, filter builder, runtime error detection, and `probeFfmpegFilter()`.
- `namespace LibreConnect::FormatUtils` ([`FormatUtils.h`](../src/core/FormatUtils.h)): Byte formatting, filename sanitization, Persian `ی`/`ک`/ZWNJ course matching normalization, library entry validation, `isLikelyLmsWrapperUrl()`, `isLikelyAdobeConnectUrl()`, `extractRecordingSlug()`, `buildZipDownloadUrl()`, `buildZipDownloadCandidates()`, `redactUrlForDebug()`, and `resumeKeyHash()`.

### `src/player/` (7 headers, 6 `.cpp`)

Classes:

- `ChatModel` (`QML_ELEMENT`, `QML_UNCREATABLE`): `QAbstractListModel` for sorted recording chat entries parsed from `ftchat*.xml`, tracking `activeIndex` via binary search during playback (`updatePlaybackRecordingTime()`), `isPast` state, and timestamp jumps.
- `MpvItem` (`QML_ELEMENT`, `QQuickFramebufferObject`): Owns the OpenGL video `libmpv` instance (`MpvRenderer`) and per-track headless audio `libmpv` instances, live URL playback, 200% volume cap, 3-mode voice enhancement, and async `MPV_EVENT_LOG_MESSAGE` fallback.
- `TimelineEngine` (`QML_ELEMENT`): Background `.zip` extraction, XML metadata parsing (`creationTime`, chat, whiteboard/PDF), duration probing, and timeline marker generation.
- `WhiteboardCanvas` (`QML_ELEMENT`, `QQuickPaintedItem`): QML surface that delegates painting to `WhiteboardRenderer`.
- `WhiteboardEngine` (`QML_ELEMENT`, `QML_UNCREATABLE`): Parses `ftcontent*.xml` (`setPdfContentSo`, `setWBSo`, `setPointerSo`), manages PDF view state and vector strokes, caches up to 12 rendered pages (bounded at 1920 px), renders via `Qt6::Pdf` PDFium (when `LIBRECONNECT_HAS_QTPDF` is defined) or async `pdftoppm`, and creates immutable snapshots (`WhiteboardExportSnapshot`) for offline export.
- `WhiteboardRenderer`: Stateless `QPainter` renderer shared between live playback (`WhiteboardCanvas`), video export (`VideoExporter`), and clean/annotated PDF slide export (`DeckPdfExporter` via `paintSlidePage()`).

Data-only namespace:

- `namespace LibreConnect` ([`TimelineModels.h`](../src/player/TimelineModels.h)): `MediaSegment` and `ChatEntry` structs only (no `.cpp` file).

### `src/web/` (5 headers, 5 `.cpp`)

Classes:

- `HostCookieStore` (inside `namespace LibreConnect`): Tracks cookies per host, mirrors them between `QQuickWebEngineProfile` and `QNetworkCookieJar`, answers `BREEZESESSION` lookups, and supports per-host or global clearing.
- `RecordingQueueModel` (`QML_ELEMENT`, `QML_UNCREATABLE`, `QAbstractListModel`, global namespace; `RecordingItem` is in `namespace LibreConnect`): Batch recording download queue, WebEngine download claiming, retry state, and completion routing into the course library.
- `ServerProfileStore` (inside `namespace LibreConnect`): Persists `web/serverBaseUrl`, `web/serverProfiles`, and `web/confirmedAdobeHosts`; classifies generic university portals (`isGenericPortalHost()`), login redirects (`isLoginLikeHtml()`), and 404 HTML bodies (`looksLike404Body()`).
- `WebSessionManager` (`QML_ELEMENT`): Facade coordinating `ServerProfileStore`, `HostCookieStore`, `RecordingQueueModel`, `ZipStreamWriter`, authenticated PDF retrieval (including the hidden WebEngine fallback), and recording ZIP downloads.

Free-function namespace (with nested stream writer class):

- `namespace LibreConnect::DownloadPayloadUtils` ([`DownloadPayloadUtils.h`](../src/web/DownloadPayloadUtils.h)): HTML entity unescaping, `downloadForm` parsing, ZIP-wrapped PDF extraction, HTTP/network failure classification for ZIP and PDF responses, safe output path construction, download progress formatting, and the `ZipStreamWriter` RAII class (magic-byte check + `QSaveFile` staging).

### `src/live/` (10 headers, 10 `.cpp`)

Classes:

- `LiveFlvMuxer` (inside `namespace LibreConnect`): Loopback TCP server serving live FLV byte streams (`flvHeader()`, `encodeFlvTag()`) to `libmpv`.
- `LiveFlvTagReader` (inside `namespace LibreConnect`): Stateful parser turning FFmpeg FLV stdout chunks into `(tagType, timestampMs, payload)` signals for outbound publishing.
- `LiveFrameDemuxer` (inside `namespace LibreConnect`): Static `demux()` / `mux()` codec for Adobe Connect HTML5 WebSocket binary frames (`[uint8 frameType][uint32 BE timestamp][uint32 BE nsIdLen][ASCII nsId][payload]`).
- `LiveMediaPublisher` (inside `namespace LibreConnect`): Cross-platform FFmpeg microphone/camera capture and FLV encoding pipeline with encoder selection and `LIBRECONNECT_DUMMY_PUBLISH` support.
- `LiveMediaRelay` (inside `namespace LibreConnect`): Owns per-stream `LiveFlvMuxer` instances, reassembles chunked video frames (capped at `kMaxReassembledVideoBytes = 4 MiB`), detects unsupported codecs (`F0V0V`, etc.), prunes stale webcams (`kWebcamInactivityMs = 11000`), and feeds active streams to `LiveSessionRecorder`.
- `LiveRoomBootstrap` (inside `namespace LibreConnect`): Pure parser extracting `wsUrl`, `rtmpUrl`, `ticket`, `swfUrl`, `accountId`, and `roomScoId` from HTML pages, `swfParam` strings, or captured JS maps, plus `observerScriptSource()`.
- `LiveRoomClient` (`QML_ELEMENT`): Session coordinator managing HTTP bootstrap, `QWebSocket` lifecycle (`LIBRECONNECT_HAS_WEBSOCKETS`), SharedObject/pod subscriptions, chat, raise-hand, outbound publishing, and live recording controls.
- `LiveRoomState` (inside `namespace LibreConnect`): In-memory attendee map, role normalization, publish rights, chat history (`kMaxLiveChatHistory = 300`) with local echo suppression, and subscribed SO/pod sets.
- `LiveSessionRecorder` (inside `namespace LibreConnect`): Zero-reencode recorder writing raw FLV streams, `creationTime` XML, and sanitized `ftchat_live.xml` to a staging directory, then archiving asynchronously via a streaming ZIP STORE writer.

Free-function namespace:

- `namespace LibreConnect::LiveProtocolCodec` ([`LiveProtocolCodec.h`](../src/live/LiveProtocolCodec.h)): SO/user/chat classifiers, `unwrapArg0()` JSON helpers, SOSync event extraction, chat cleaning and parsing, FLV payload guards, outbound video chunking, and JSON command builders (`handshake`, `connect`, `subscribeSo`, `getChatHistory`, `createNetStream`, `play`, `publish`, `sendChat`, `raiseHand`, `closeStream`, `deleteStream`).

### `src/export/` (8 headers, 7 `.cpp`)

Classes:

- `FfmpegProgressParser` (inside `namespace LibreConnect`): Incremental parser for FFmpeg `-progress pipe:1` output plus `computeProgress()` rate/ETA estimation.
- `VideoExporter` (`QML_ELEMENT`): Worker-thread export orchestrator handling temporary `chat.srt` generation, optional `DeepFilterNet3` CLI pre-pass, screenshare/audio-only FFmpeg runs, offscreen `QImage` whiteboard/PDF frame piping, and atomic `.libreconnect.part` replacement.
- `DeckPdfExporter` (`QML_ELEMENT`): Worker-thread multi-page PDF exporter and async screenshare slide scanner using `QPdfWriter` + `WhiteboardRenderer::paintSlidePage()` (clean or annotated Type B slides/whiteboards), `ScreenshareSlideDetector` with preview thumbnails and per-slide selection (Type A screenshare auto-detect), `SlidePostProcessor` (enhancement, bidirectional scroll stitching, shifted dedup, non-content filter), FFmpeg frame extraction (bookmarks), atomic `.libreconnect.part` replacement, and optional 1-to-1 slide-aligned companion `*_study.md` Study Pack generation (`TranscriptStudyExport`). Exposes `slidesForStudyAlignment()` so `TranscriptModel` aligns Copy-for-AI prompts and Markdown exports with the exact exported PDF pages or selected scanned slides.

Free-function namespaces:

- `namespace LibreConnect` ([`FfmpegPlanBuilder.h`](../src/export/FfmpegPlanBuilder.h)): `ExportPreset` (`Telegram`, `Hd`, `Audio`), `ExportPipelineKind`, `parseExportPreset()`, `presetSpec()`, `buildAudioFilterGraph()`, `buildFfmpegPlan()`, and `buildDeepFilterCliArgs()`.
- `namespace LibreConnect` ([`SrtSubtitleWriter.h`](../src/export/SrtSubtitleWriter.h)): `formatSrtTime()`, `formatChatSrt()`, and `writeChatSrtFile()`.
- `namespace LibreConnect` ([`DeckSlide.h`](../src/export/DeckSlide.h), [`DeckSlideExtractor.h`](../src/export/DeckSlideExtractor.h)): Shared `DeckSlide` model and pure C++20 extractors (`extractNativeSlides()`, `extractBookmarkSlides()`, `mergeDeckSlides()`, `collectDeckSlides()`, `resolveVideoSegmentAt()`).
- `namespace LibreConnect` ([`ScreenshareSlideDetector.h`](../src/export/ScreenshareSlideDetector.h)): Zero-extra-dependency 4-stage screenshare slide detector (`160x90` FFmpeg raw grayscale pipe, `8x6` block-SAD anchor comparison + P75 motion stability for webcam/cursor/handwriting immunity, vertical scroll-merge calibration, normalized crop-region support, and 64-bit dHash + edge-density revisit deduplication).
- `namespace LibreConnect` ([`SlidePostProcessor.h`](../src/export/SlidePostProcessor.h)): Zero-extra-dependency C++20 post-processing pipeline for exported screenshare decks:
  1. **Non-content screen filter (`isLikelyNonContentFrame`)**: detects blank canvases and Adobe Connect uniform mid-gray `"Your screen is being shared / Stop Sharing"` overlays (evaluating main left-pane edge density so active right-side Attendees/Chat panels do not cause false negatives); auto-unchecks matches in the scan preview strip and filters them in direct export.
  2. **Document readability enhancement (`enhanceSlideImage`)**: three modes (`Original`, `CrispDocument`, `PrintBw`). `CrispDocument` estimates slowly varying paper illumination via separable morphological closing + box smoothing, applies guarded `254 / bg` gain with chroma-spread protection (`chroma > 22`) to keep colored pens and yellow highlighters vivid, skips paper whitening on dark-mode slides (`P75 luma < 165`), and finishes with a luminance-only thresholded 3×3 unsharp mask. `PrintBw` produces high-contrast anti-aliased monochrome with min-channel ink preservation for colored pens while keeping bright highlighters white so overlaid text stays legible, and inverts dark-mode slides for ink-saving printing.
  3. **Bidirectional scroll stitching, shifted duplicate suppression & whitespace-aware re-pagination (`findVerticalOverlapPx`, `postProcessSlideDeck`)**: opt-in coarse-to-fine interior Sobel-edge ZNCC matcher (`ZNCC >= 0.78`, `SAD <= 20`) suppresses non-adjacent vertically shifted revisits (`overlap >= 72%`, compositing newly drawn ink onto the original strip), stitches consecutive scrolling PDF/OneNote captures bidirectionally (downward, upward prepend, and contained backtracks, `overlap >= 10%`) with ink-preserving seam blending, and re-paginates tall strips on minimum-ink / PDF-page-gap rows so formulas are never split across page breaks.

### QML layer (`qml/`, 33 files)

Following the Phase 2B modularization, `NativeLivePanel`, `LiveClassView`, and `SettingsDialog` are decomposed into focused components compatible with Qt 6.4+:

- Bootstrap and shell (3): `Main.qml`, `AppHeader.qml`, `AppShortcuts.qml`.
- Shared primitives (4): `AppButton.qml`, `SpinnerRing.qml`, `TimelineSlider.qml`, `VolumeSlider.qml`.
- Offline player and whiteboard (5): `PlayerView.qml`, `PlayerOsd.qml`, `PlayerOverlays.qml`, `ChatPanel.qml`, `MissingPdfDialog.qml`.
- Course library (2): `LibraryPanel.qml`, `LibraryDialogs.qml`.
- Web session and batch download (3): `WebProfileHost.qml`, `BatchDownloadDialog.qml`, `DownloadBanner.qml`.
- Live class, WebView bridge, and Native Live (8): `LiveClassView.qml`, `LiveClassToolbar.qml`, `LiveHiddenBridge.qml`, `LiveWebDialogs.qml`, `NativeLivePanel.qml`, `NativeLiveHeaderBar.qml`, `NativeLiveSidebar.qml`, `NativeLiveDevicePopup.qml`.
- Settings & i18n (7): `SettingsDialog.qml`, `SettingsSectionCard.qml`, `SettingsToggleRow.qml`, `SettingsPlaybackSection.qml`, `SettingsServerSection.qml`, `SettingsPrivacySection.qml`, `LanguagePickerDialog.qml`.
- Export (2): `ExportDialog.qml`, `SlideCropDialog.qml`.

### Test suites (`tests/`, 6 CTest targets + `TestHelpers.h`)

All suites run with `QStandardPaths::setTestModeEnabled(true)` and isolated temporary `QSettings` via [`tests/TestHelpers.h`](../tests/TestHelpers.h):

- `CoreTests`: `AudioFilterChain`, bundled `bd.rnnn`, `AppSettings` migrations, `DeepFilterManager`, `LibraryModel`, `DeepLinkParser`, `FormatUtils`, `SingleInstanceGuard`, `FfmpegLocator`.
- `PlayerTests`: `MpvItem` filter error detection, native FLV probe, nested ZIP handling, `WhiteboardEngine`, `ChatModel`, `TranscriptModel`, `TranscriptStudyExport` (slide-aligned Study Pack & AI prompts), and Unicode/Persian ZIP extraction.
- `LiveTests`: `LiveProtocolCodec`, `LiveRoomState`, `LiveMediaRelay`, `LiveRoomBootstrap`, `LiveRoomClient`, `LiveFlvMuxer`, `LiveFlvTagReader`, `LiveMediaPublisher`, `LiveSessionRecorder`, PDF download interstitials.
- `ExportTests`: `FfmpegPlanBuilder`, DeepFilter export pre-pass planning, `SrtSubtitleWriter`, `FfmpegProgressParser`, `DeckSlideExtractor`, `ScreenshareSlideDetector`, `SlidePostProcessor`, and `DeckPdfExporter`.
- `WebTests`: `RecordingQueueModel`, `ServerProfileStore`, `HostCookieStore`, `DownloadPayloadUtils`, `WebSessionManager` portal/cookie/fallback rules.
- `QmlSmokeTests`: Offscreen loading and interactive contract checks for `LibraryPanel` and all QML components.

## End-to-end dataflows

### 1. Instant offline `.zip` playback

No H.264 re-encoding occurs during playback. Type A archives contain `screenshare*.flv` alongside `cameraVoip*.flv` and XML metadata; Type B archives omit `screenshare*.flv` and pair `cameraVoip*.flv` audio with `ftchat*.xml` and `ftcontent*.xml` slides/whiteboard.

```mermaid
flowchart LR
    ZIP["Offline .zip archive<br/>(Type A or Type B)"] --> TE["TimelineEngine<br/>extractZip() + XML parse"]
    TE --> PROBE["probeDuration()<br/>ffprobe -> ffmpeg -i -> probeFlvNative()"]
    PROBE --> MPV["MpvItem<br/>OpenGL video + headless audio tracks"]
    TE --> WB["WhiteboardEngine<br/>ftcontent*.xml + PDFium / pdftoppm"]
    WB --> WBC["WhiteboardCanvas<br/>WhiteboardRenderer"]
    TE --> CM["ChatModel<br/>ftchat*.xml"]
    MPV -->|"positionChanged"| WB
    MPV -->|"positionChanged"| CM
```

### 2. Native Live Mode and lossless live recording

`LiveRoomBootstrap` selects `wss://<host>:1443` for HTTPS rooms or `ws://<host>:1935` for HTTP rooms, embedding `rtmp://<host>:1935/?rtmp://localhost:8506/meetingas3app/...` in the JSON `connect` command.

```mermaid
flowchart LR
    BOOT["LiveRoomBootstrap<br/>HTML / swfParam / JS map"] --> CLIENT["LiveRoomClient<br/>QWebSocket (wss:1443 / ws:1935)"]
    CLIENT --> CODEC["LiveProtocolCodec<br/>SOSync, chat, FLV guards"]
    CODEC --> STATE["LiveRoomState<br/>attendees, rights, chat (max 300)"]
    CLIENT --> RELAY["LiveMediaRelay<br/>reassembly (4 MiB cap) + stale prune"]
    RELAY --> MUX["LiveFlvMuxer<br/>loopback TCP FLV"]
    MUX --> MPVL["MpvItem (liveMode)"]
    RELAY --> REC["LiveSessionRecorder<br/>raw FLV + creationTime XML + ftchat_live.xml"]
    STATE --> REC
    REC --> ZOUT["Async streaming ZIP STORE writer<br/>(4 GiB standard ZIP limit)"]
```

`LiveSessionRecorder::writeStoredZipFromDirectory()` writes uncompressed standard 32-bit ZIP archives (no ZIP64). If any single file or total archive offset exceeds `quint32` max (4 GiB), it cancels the `QSaveFile` and returns an error.

### 3. Multi-university web portal, cookie mirroring, and batch download

```mermaid
flowchart LR
    UIW["LiveClassView / BatchDownloadDialog"] --> WPH["WebProfileHost<br/>LibreConnectProfile (Chrome 131 UA)"]
    WPH --> WSM["WebSessionManager"]
    WSM --> SPS["ServerProfileStore<br/>vc2.shirazu.ac.ir & sess.shirazu.ac.ir presets"]
    WSM --> HCS["HostCookieStore<br/>profile <-> QNetworkCookieJar sync"]
    WSM --> RQM["RecordingQueueModel<br/>batch queue + WebDownload claim"]
    WSM --> DPU["DownloadPayloadUtils<br/>downloadForm, ZIP magic, ZipStreamWriter"]
    SPS -->|"guards"| GUARD["isGenericPortalHost()<br/>isLikelyLmsWrapperUrl()"]
    HCS --> DPU
    DPU --> RQM
```

`ServerProfileStore` ships default editable presets for `https://vc2.shirazu.ac.ir` and `https://sess.shirazu.ac.ir`, but `isGenericPortalHost()` (matching `sess`, `lms`, `golestan`, `elearn`, `moodle`, `sso`, `cas`, `auth` prefixes with optional digits) and `FormatUtils::isLikelyLmsWrapperUrl()` stop portal URLs from overwriting `web/serverBaseUrl`. `WebProfileHost` persists SSO cookies in `storageName: "LibreConnectProfile"` with `ForcePersistentCookies` and a Chrome 131 desktop Linux user agent string; hidden `cookieBootstrapView` and `pdfDownloadView` share that same profile to work around Qt 6.4 cookie-store quirks.

### 4. Studio MP4/M4A export and AI audio pipeline

```mermaid
flowchart LR
    EXP["ExportDialog -> VideoExporter<br/>(worker thread)"] --> SRT["SrtSubtitleWriter<br/>temp chat.srt (UTF-8)"]
    EXP --> DF{"Studio mode &<br/>DeepFilter CLI enabled?"}
    DF -->|"Yes"| DFCLI["deep-filter CLI pre-pass<br/>48 kHz mono WAV"]
    DF -->|"No / failed"| RNN{"arnndn available &<br/>valid bd.rnnn?"}
    RNN -->|"Yes"| ARNN["aresample=48000,arnndn"]
    RNN -->|"No"| AFF["afftdn fallback"]
    DFCLI --> PLAN["FfmpegPlanBuilder<br/>loudnorm (-16 LUFS) + -ar 44100"]
    ARNN --> PLAN
    AFF --> PLAN
    SRT -->|"MP4 only: -c:s mov_text"| PLAN
    PLAN --> FF["FFmpeg subprocess<br/>(+ WhiteboardRenderer pipe for Type B)"]
    FF --> PARSE["FfmpegProgressParser<br/>atomic .libreconnect.part rename"]
```

`VideoExporter` writes `chat.srt` into a temporary `QTemporaryDir` and muxes it into MP4 exports with `-c:s mov_text`, `-metadata:s:s:0 language=fas`, and `-metadata:s:s:0 title=Chat` (audio-only M4A exports omit subtitles). No sidecar `.srt` export toggle exists in `ExportDialog.qml`. Both MP4 and M4A plans append `loudnorm=I=-16:TP=-1.5:LRA=11` (when voice enhancement is enabled) and an explicit `-ar 44100` output flag.

## Key engineering invariants and design decisions

### Qt 6.4 floor vs Qt 6.8.3 Windows and universal Linux

Ubuntu 24.04 CI builds against system Qt 6.4, while Windows CI and the universal Linux AppImage/portable release job build against Qt 6.8.3. `CMakeLists.txt` calls `qt_standard_project_setup(REQUIRES 6.5)` only when `Qt6_VERSION >= 6.5.0`, and `src/main.cpp` uses `engine.loadFromModule()` on Qt 6.5+ and `qrc:/qt/qml/LibreConnect/qml/Main.qml` on Qt 6.4. All QML imports stay unversioned.

### OpenGL RHI and `LC_NUMERIC`

`src/main.cpp` calls `QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL)` and `QtWebEngineQuick::initialize()` before creating `QGuiApplication`, then calls `std::setlocale(LC_NUMERIC, "C")`. Both `libmpv` OpenGL FBO rendering and `QtWebEngineQuick` require OpenGL, and `libmpv` requires a `"C"` numeric locale so decimal parsing never breaks under localized environments.

### `MpvItem` member ordering and active-track(s)-only Studio LADSPA

In [`src/player/MpvItem.h`](../src/player/MpvItem.h), destruction runs in reverse declaration order:

- `m_tempDir` (line 169) is declared **before** `m_videoMpv` (line 171) and `m_audioTracks` (line 177), guaranteeing that every `mpv_handle` finishes and releases open file descriptors before `QTemporaryDir` deletes extracted `.flv` files.
- Running `libdeep_filter_ladspa.so` simultaneously across inactive tracks drives real-time factor above 1.0 and causes audio underruns. `MpvItem::syncAllTracks()` runs in two passes: pass 1a pauses inactive tracks and clears their `"af"` filter before pass 1b activates in-range tracks and attaches filters only to active tracks.
- When `StudioBackend::DeepFilterLadspa` is active, `AudioFilterChain` uses `dynaudnorm=f=100:g=5:m=2.5:r=0.5:p=0.92` (otherwise `f=150:g=13:m=4:r=0.5:p=0.92`), and `MpvItem::syncSingleHandle()` raises the drift-seek tolerance from `0.5s` to `1.0s` while honoring `kFilterPrimeGraceMs = 2500` ms (`kSeekCooldownMs = 650` ms) so heavy neural filters finish priming without seek loops.
- `MpvItem` listens to `MPV_EVENT_LOG_MESSAGE` and falls back automatically across `DeepFilterLadspa -> NeuralArnndn -> SpectralAfftdn` on filter errors (`kFallbackCooldownMs = 300` ms).

### Pointer and teardown ownership rules

- Async callbacks crossing network replies, WebEngine downloads, or queued worker invocations capture `QPointer` guards (see `LiveRoomClient.cpp`, `WebSessionManager.cpp`, `LiveSessionRecorder.cpp`, `VideoExporter.cpp`).
- Cross-thread shutdown uses `std::shared_ptr<std::atomic<bool>> m_alive` flags in `MpvItem`, `TimelineEngine`, `WhiteboardEngine`, `VideoExporter`, `DeckPdfExporter`, and `LiveSessionRecorder`.
- `LiveMediaRelay` stores `std::unique_ptr<LiveFlvMuxer>` (`muxer` and `videoMuxer` inside `StreamEntry`) and always tears them down through `LiveMediaRelay::stopMuxer()`, which calls `stop()`, `disconnect()`, and `reset()`.
- `LiveRoomClient::disconnectInternal()` unpublishes while the socket is open, disconnects signals from `m_bootstrapReply` and `m_socket`, calls `close()` / `deleteLater()`, and clears the pointers.

### Windows named pipe IPC (`SingleInstanceGuard`)

In [`src/core/SingleInstanceGuard.cpp`](../src/core/SingleInstanceGuard.cpp), Windows named pipes behave differently from Unix domain sockets during short request/response handoffs:

- The client connects with `QIODevice::ReadWrite` (line 68) rather than write-only mode.
- After flushing the newline-delimited JSON frame and draining `bytesToWrite()`, the client calls `probe.waitForDisconnected(kWriteTimeoutMs)` (500 ms, line 92) so the server reads the payload before the pipe closes.
- In `handleNewConnection()`, after attaching `readyRead` and `disconnected`, the server immediately checks `client->bytesAvailable() > 0` to drain any buffered bytes that arrived before signals were connected, and finalizes synchronously if the socket is already `UnconnectedState`.

### Unicode ZIP safety and binary model weights

- On Windows, `TimelineEngine::extractZip()` tries native `tar -xf` (`bsdtar`) first when both archive and destination paths are ASCII-only, then uses .NET `[System.IO.Compression.ZipFile]::OpenRead()` (instead of PowerShell `Expand-Archive`) for non-ASCII/Persian paths or if `tar` fails. The .NET extractor checks `Path::GetFullPath(Path::Combine($destFull, $rel))` against the destination directory to block zip-slip traversal.
- [`.gitattributes`](../.gitattributes) marks `*.rnnn binary` (along with `*.ttf`, `*.png`, `*.ico`, and `*.sh text eol=lf`) so Windows git checkouts never CRLF-corrupt the bundled `resources/models/bd.rnnn` (299,693 bytes, SHA-256 verified in `AudioFilterChain.cpp`).

### Diagnostics and dev-only environment flags

- `LIBRECONNECT_LIVE_DEBUG=1`: Enables diagnostic logging in `LiveRoomBootstrap.cpp`, `LiveRoomClient.cpp`, `MpvItem.cpp`, `RecordingQueueModel.cpp`, and `WebSessionManager.cpp`. URLs pass through `FormatUtils::redactUrlForDebug()`, which strips userinfo and replaces sensitive query values (`ticket`, `session`, `BREEZESESSION`, `token`, `access_token`, `id_token`, `refresh_token`, `auth`, `authToken`, `sessionToken`, `sessionId`, `breezeSession`, `password`, `passwd`, `pwd`, `secret`, `code`, `jsessionid`, `SAMLResponse`, `SAMLRequest`, including URL-encoded variants) with `<REDACTED>`.
- `LIBRECONNECT_DUMMY_PUBLISH=1`: Dev-only flag checked in `LiveMediaPublisher.cpp` that substitutes synthetic `lavfi` test audio/video streams for real microphone/camera capture during protocol testing.

### Optional build features and storage identity

- `Qt6::Pdf` defines `LIBRECONNECT_HAS_QTPDF=1` (native PDFium, serialized with `pdfiumMutex()` in `WhiteboardEngine.cpp` because Qt 6.4.2 PDFium is not safe for concurrent multi-threaded calls); omitting it falls back to async `pdftoppm` from `poppler-utils`.
- `Qt6::WebSockets` defines `LIBRECONNECT_HAS_WEBSOCKETS=1` for Native Live Mode; omitting it keeps the WebView-only fallback.
- `OrganizationName` and `ApplicationName` remain `"LibreConnect"` so existing `QSettings`, bookmarks, and `QtWebEngine` SSO profiles survive upgrades. Downloaded models and DeepFilterNet3 binaries live under `QStandardPaths::AppLocalDataLocation` (never Roaming `AppDataLocation`).

See [CONTRIBUTING.md](../CONTRIBUTING.md) for build/test workflows and [docs/TROUBLESHOOTING.md](TROUBLESHOOTING.md) ([فارسی](TROUBLESHOOTING.fa.md)) for the bilingual end-user troubleshooting guide.
