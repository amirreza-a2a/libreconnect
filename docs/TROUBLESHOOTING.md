# LibreConnect Troubleshooting Guide

**English** | [فارسی](TROUBLESHOOTING.fa.md)

This guide covers the most common issues with offline playback, university portal login, video export, and running LibreConnect on Linux or Windows. If your issue is not solved here, open a report on the [GitHub Issues](https://github.com/amirreza-a2a/libreconnect/issues/new/choose) page and attach a redacted debug log.

## 1. Chat subtitles do not appear in exported MP4 videos

**Symptom:** You enabled "Include class chat as soft subtitles" in the export dialog, but when playing the MP4 in the default Windows media player (or another lightweight player), chat messages do not appear.

**Cause:** LibreConnect writes class chat to a temporary `chat.srt` file and muxes it into the MP4 as a soft subtitle track (`mov_text` with `language=fas` and `title=Chat`) so file sizes stay small and text is not burned into the video. `ExportDialog.qml` does not currently offer a separate sidecar `.srt` export toggle. Some default players (including Windows Media Player) keep `mov_text` subtitles off by default or ignore them altogether.

**Fix:**

1. Open the MP4 in a player with full `mov_text` support:
   - **VLC:** Choose `Subtitle → Sub Track → Chat - [Persian]` from the menu bar.
   - **mpv:** Press `j` to cycle subtitle tracks or `v` to toggle visibility.
   - **PotPlayer (Windows):** Right-click the video and enable the `Chat` track under `Subtitles → Select Subtitles`.
2. In Telegram, tap the subtitle (`CC`) button during playback to toggle class chat on or off.
3. If you need a standalone `.srt` file, extract it from the MP4 with FFmpeg:

```bash
ffmpeg -i lecture.mp4 -map 0:s:0 chat.srt
```

## 2. Sign-in errors, `Not Authorized`, `Not Found`, or VPN conflicts

**Symptom:** Automatic PDF downloads, batch recording downloads, or live class connections fail with `Not Authorized`, `Not Found`, redirect loops back to a login page, or sudden disconnects.

**Cause:** There are three common causes:
- An active VPN or proxy on university domains (`*.ac.ir`) causes the server to reject or drop your session.
- Stored session cookies (especially `BREEZESESSION`) are expired or corrupted.
- The saved server URL points to a generic portal (`sess.*`, `lms.*`) rather than the actual Adobe Connect host (for example, `vc2.shirazu.ac.ir`).

**Fix:**

1. Turn off your VPN or add a bypass rule for `*.ac.ir` domains and retry.
2. Open **LibreConnect Settings** and go to **Privacy & App Storage**:
   - Click **Clear This Server** if only one university is affected.
   - Click **Clear All** if the problem affects multiple servers or happens after switching accounts.
3. Sign back in via your university SSO portal in the **Live Class & Portal** tab so fresh session cookies are saved.
4. Under **University Server & Downloads**, verify that **Default university Adobe Connect server URL:** points to the Adobe Connect host itself, not a generic login portal or LMS wrapper. Update it and click **Save** (or **Add** for a new university).
5. If a recording download still returns `Not Found`, test the URL pattern in your browser and submit a **University Support** issue with redacted URLs.

## 3. Instructor PDF slides are missing from an offline `.zip` archive

**Symptom:** The recorded session opens with audio and whiteboard strokes, but the instructor's slides are missing beneath the annotations and the dialog **"Instructor PDF is missing from this ZIP"** appears.

**Cause:** Adobe Connect does not bundle uploaded instructor PDFs inside recorded `.zip` archives; it only stores the download path in metadata (`ftcontent*.xml`). For privacy, LibreConnect never scans system folders without your permission.

**Fix:** Choose one of the options in the **"Instructor PDF is missing from this ZIP"** dialog:

- Click **Download Automatically from Server** if you can reach your university server and have signed in on the **Live Class & Portal** tab. If fresh authentication is required, click **Open Live Class tab to sign in**, sign in, and retry.
- Click **Search system folders (class folder, Downloads, Documents)** if you already downloaded the PDF locally. LibreConnect checks only those three locations.
- Click **Choose PDF Manually** if the file is stored elsewhere. The chosen path is remembered for future sessions.
- Click **Continue Without PDF** to watch without slides (or **Cancel Download** to abort an active download).

## 4. Graphics issues, Wayland, QtWebEngine, or Qt ABI mismatches on Arch Linux

**Symptom:** The window renders black, crashes during playback or when opening the Live Class tab, or reports missing Qt libraries / ABI mismatches after a rolling system update on Arch Linux, Manjaro, or EndeavourOS.

**Cause:** OpenGL RHI rendering (required by `libmpv` and `QtWebEngineQuick`) or Chromium's sandbox can fail on certain Wayland drivers. On rolling-release distros, upgrading system `qt6-base` or `mpv` can temporarily break a `.pkg.tar.zst` built against older libraries.

**Fix:**

1. On Wayland black screens or crashes, launch temporarily via XWayland:

```bash
QT_QPA_PLATFORM=xcb libreconnect
```

2. If the Live Class tab (`QtWebEngine`) crashes or reports a sandbox error, set `QTWEBENGINE_DISABLE_SANDBOX=1` (already applied automatically inside the Linux AppImage and portable bundle):

```bash
QTWEBENGINE_DISABLE_SANDBOX=1 libreconnect
```

3. On Arch Linux / Manjaro, if a system upgrade causes ABI or shared-library errors before the native package is rebuilt, switch to the self-contained AppImage (or FUSE-free portable bundle), which ships Qt 6, `libmpv`, and `FFmpeg` together:

```bash
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method appimage
```

## 5. `FFmpeg`, `libmpv`, audio, and DeepFilterNet3 errors

**Symptom:** The export dialog warns that `FFmpeg` is missing, startup or playback reports missing/unloadable `libmpv`, **Studio** mode sounds muffled or stutters, or microphone/webcam capture fails in Native Live Mode.

**Cause:** `FFmpeg` or `libmpv` is missing or not next to the executable, live DeepFilterNet3 processing is struggling on weaker hardware or hit a filter error, or OS microphone/camera permissions are blocked.

**Fix:**

### Missing `FFmpeg` during export

The in-app warning inside `ExportDialog.qml` (and `VideoExporter.cpp`) shows an OS-aware install hint (`winget install Gyan.FFmpeg` or placing `ffmpeg.exe` on `PATH` / next to `libreconnect.exe` on Windows, and package-manager examples on Linux). Here are the exact commands by platform:

- **Ubuntu / Debian:**

```bash
sudo apt install ffmpeg
```

- **Arch Linux / Manjaro:**

```bash
sudo pacman -S ffmpeg
```

- **Fedora 41+ (after enabling RPM Fusion Free):**

```bash
sudo dnf install ffmpeg
```

- **Windows:** Official `*-win64-setup.exe` and `*-win64-portable.zip` releases bundle `ffmpeg.exe`, `ffprobe.exe`, and `libmpv-2.dll`. When building from source, place `ffmpeg.exe` and `ffprobe.exe` next to `libreconnect.exe` or on `PATH`.

### Missing or unloadable `libmpv`

- **Windows:** Verify `libmpv-2.dll` is present next to `libreconnect.exe` and not quarantined by antivirus software. For source builds, copy `libmpv-2.dll` from `deps/mpv` into `build/`.
- **Linux:** For native package installs, install or update `mpv` (`libmpv2` on Ubuntu/Debian, `mpv-libs` on Fedora). If a system update broke `libmpv.so`, run the self-contained AppImage or portable bundle.

### DeepFilterNet3 differences (Linux vs Windows) and automatic fallback

Under **LibreConnect Settings → Playback & Display → Advanced Studio Engine (DeepFilterNet3)**, Studio mode behaves differently per platform:

- **Linux `x86_64`:** Clicking **Download & Install** fetches ~89 MB (SHA-256 verified) containing both the export CLI and the live `libdeep_filter_ladspa.so` playback plugin.
- **Windows `x86_64`:** The ~27 MB download installs the export CLI only for MP4/M4A studio denoising; live playback continues using the built-in ~300 KB neural model (`bd.rnnn`).

If live DeepFilterNet3 fails on Linux or you disable **Use DeepFilterNet3 in Studio mode**, LibreConnect falls back automatically across `DeepFilterNet3 → bd.rnnn → afftdn` so audio stays uninterrupted. On lower-end hardware, set **Default instructor voice enhancement** to **Clear** or **Off**.

### Microphone and webcam permissions in Native Live Mode

- **Windows 10/11:** Open `Settings → Privacy & security → Microphone / Camera` and allow desktop app access.
- **Linux:** Make sure PipeWire/PulseAudio is running (audio) and your user can access `/dev/video*` (webcam), then refresh the device list inside the app.

## 6. Collecting redacted debug logs (`LIBRECONNECT_LIVE_DEBUG=1`)

**Symptom:** You need detailed logs for live connection, audio, or batch download failures without leaking credentials or session cookies.

**Cause:** Default logging omits protocol and download diagnostics. Setting `LIBRECONNECT_LIVE_DEBUG=1` enables verbose logs while running URLs through `FormatUtils::redactUrlForDebug()`.

**Fix:**

On Linux (Bash):

```bash
LIBRECONNECT_LIVE_DEBUG=1 libreconnect 2>&1 | tee libreconnect-debug.log
```

On Windows (PowerShell; because `libreconnect.exe` is a GUI binary with no attached console, set `QT_ASSUME_STDERR_HAS_CONSOLE` and redirect stderr explicitly):

```powershell
$env:LIBRECONNECT_LIVE_DEBUG = "1"
$env:QT_ASSUME_STDERR_HAS_CONSOLE = "1"
Start-Process -FilePath "C:\Path\To\libreconnect.exe" -NoNewWindow -Wait `
  -RedirectStandardError "$HOME\Desktop\libreconnect-debug.log"
```

`FormatUtils::redactUrlForDebug()` strips URL userinfo and replaces the values of these sensitive query parameters (including URL-encoded forms) with `<REDACTED>`:

`ticket`, `session`, `BREEZESESSION`, `token`, `access_token`, `id_token`, `refresh_token`, `auth`, `authToken`, `sessionToken`, `sessionId`, `breezeSession`, `password`, `passwd`, `pwd`, `secret`, `code`, `jsessionid`, `SAMLResponse`, and `SAMLRequest`.

Always review `libreconnect-debug.log` visually before attaching it to a GitHub issue to ensure no username, student ID, or private path remains in page text or folder names.
