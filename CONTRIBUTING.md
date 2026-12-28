# Contributing to LibreConnect

This guide covers setting up a local build on Linux and Windows, running the same checks enforced in CI, and following the repository's coding and testing conventions. For a map of modules and internal invariants, read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Build prerequisites

Every platform requires CMake 3.22+, Ninja, a C++20 compiler, Qt 6.4+ (`Core`, `Gui`, `LinguistTools`, `Network`, `OpenGL`, `Qml`, `Quick`, `QuickControls2`, `WebEngineCore`, `WebEngineQuick`, plus optional `Pdf`, `WebSockets`, and `Test`), and `libmpv`.

### Ubuntu 24.04 / Debian

Matches `.github/workflows/ci.yml` (adds `poppler-utils` for optional `pdftoppm` fallback when testing without PDFium):

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential cmake ninja-build pkg-config shellcheck \
  qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools qt6-tools-dev \
  qt6-webengine-dev qt6-pdf-dev qt6-websockets-dev \
  qml6-module-qtqml qml6-module-qtquick qml6-module-qtquick-controls \
  qml6-module-qtquick-layouts qml6-module-qtquick-templates \
  qml6-module-qtquick-window qml6-module-qtquick-dialogs \
  qml6-module-qtqml-workerscript qml6-module-qtwebengine \
  ffmpeg poppler-utils unzip libmpv-dev libgl1-mesa-dev

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

`shellcheck` is optional locally and enforced in CI when editing `install.sh`.

### Arch Linux / Manjaro / EndeavourOS

Matches [`packaging/arch/PKGBUILD`](packaging/arch/PKGBUILD) (with `poppler` as optional `pdftoppm` fallback):

```bash
sudo pacman -Syu --needed \
  base-devel cmake ninja pkgconf \
  qt6-base qt6-declarative qt6-tools qt6-webengine qt6-websockets \
  mpv ffmpeg hicolor-icon-theme poppler

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### Fedora 41+

Enable RPM Fusion Free first so `mpv-libs-devel` and `ffmpeg` are available, matching `.github/workflows/release.yml`. Because Fedora 41 does not ship `qt6-qtpdf-devel`, LibreConnect automatically uses async `pdftoppm` (`poppler-utils`) for PDF slides:

```bash
sudo dnf -y install \
  https://mirrors.rpmfusion.org/free/fedora/rpmfusion-free-release-41.noarch.rpm
sudo dnf -y install \
  gcc-c++ cmake ninja-build pkgconf-pkg-config rpm-build \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qttools-devel qt6-linguist qt6-qtwebengine-devel \
  qt6-qtwebsockets-devel mpv-libs-devel mesa-libGL-devel \
  ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### Windows x64 (MSVC 2022 + Qt 6.8.3)

Matches `.github/workflows/ci.yml`. Open a **Developer PowerShell for VS 2022** (or initialize MSVC x64 with `vcvars64.bat`), install Qt `6.8.3` (`win64_msvc2022_64`) with modules `qtwebengine`, `qtpdf`, `qtwebsockets`, `qtpositioning`, and `qtwebchannel` on `PATH` (or set `Qt6_DIR`), and install `7z`, `cmake`, and `ninja`.

Download `libmpv` from `shinchiro/mpv-winbuild-cmake` and generate `mpv.lib` with `lib.exe`:

```powershell
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path "deps/mpv" | Out-Null
$rel = Invoke-RestMethod -Uri "https://api.github.com/repos/shinchiro/mpv-winbuild-cmake/releases/latest" -Headers @{ "User-Agent" = "LibreConnect-Dev" }
$asset = $rel.assets | Where-Object { $_.name -match "^mpv-dev-x86_64-\d+.*\.7z$" -and $_.name -notmatch "v3" } | Select-Object -First 1
Invoke-WebRequest -Uri $asset.browser_download_url -OutFile "deps/mpv-dev.7z"
7z x "deps/mpv-dev.7z" -o"deps/mpv" -y | Out-Null

New-Item -ItemType Directory -Force -Path "deps/mpv/lib" | Out-Null
$defFile = Get-ChildItem -Path "deps/mpv" -Recurse -Filter "*.def" | Select-Object -First 1
$dllA    = Get-ChildItem -Path "deps/mpv" -Recurse -Filter "libmpv.dll.a" | Select-Object -First 1
if ($defFile) {
  lib.exe /def:"$($defFile.FullName)" /out:"deps/mpv/lib/mpv.lib" /machine:x64
} elseif ($dllA) {
  Copy-Item $dllA.FullName "deps/mpv/lib/mpv.lib" -Force
} else {
  throw "Neither .def nor libmpv.dll.a found inside mpv-dev archive"
}

$mpvRoot = (Resolve-Path "deps/mpv").Path -replace '\\', '/'
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DMPV_ROOT=$mpvRoot"
cmake --build build --parallel

$mpvDll = Get-ChildItem -Path "deps/mpv" -Recurse -Filter "libmpv-2.dll" | Select-Object -First 1
Copy-Item $mpvDll.FullName "build/libmpv-2.dll" -Force
```

Add Qt's `bin` directory (where `Qt6Core.dll` lives) to `PATH` before running `ctest` or `build/libreconnect.exe`. For local export tests on Windows, also place `ffmpeg.exe` and `ffprobe.exe` on `PATH` or alongside `libreconnect.exe`.

## Local verification gates

Run the relevant checks below before opening a pull request.

### 1. Release build and 6 parallel CTest suites

Linux:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure --parallel -V
```

Windows PowerShell:

```powershell
$env:QT_QPA_PLATFORM = "offscreen"
ctest --test-dir build --output-on-failure --parallel -V
```

The six CTest targets are `CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, and `QmlSmokeTests`. To run one suite while iterating, pass `-R LiveTests` (or any target name) to `ctest`.

### 2. ASan + UBSan build (GCC/Clang on Linux)

Matches the `build-linux-sanitizers` job in `.github/workflows/ci.yml`:

```bash
cmake -B build-asan -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLIBRECONNECT_ENABLE_SANITIZERS=ON
cmake --build build-asan -j"$(nproc)" \
  --target CoreTests PlayerTests LiveTests ExportTests WebTests QmlSmokeTests
QT_QPA_PLATFORM=offscreen \
  ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir build-asan --output-on-failure --parallel -V
```

### 3. QML lint (`qmllint`)

```bash
QMLLINT_BIN="$(command -v qmllint64 || command -v /usr/lib/qt6/bin/qmllint || command -v qmllint)"
"$QMLLINT_BIN" -I build qml/*.qml
```

### 4. QML accessibility audit (`check_qml_a11y.py`)

```bash
python3 cmake/check_qml_a11y.py --self-test
python3 cmake/check_qml_a11y.py qml
```

Enforced in CI (`Ubuntu 24.04 (Qt 6 + Ninja)`) to prevent unlabeled icon buttons, unfocusable text inputs, unlabeled `ComboBox`es, or dialogs that fail to move focus on open.

### 5. Installer script check (when touching `install.sh`)

```bash
bash -n install.sh && shellcheck -S warning install.sh
```

`shellcheck` is optional locally; CI runs `shellcheck -S warning install.sh` and `./install.sh --help` on every PR.

### 6. Offscreen 3-second smoke launch

Quick check:

```bash
QT_QPA_PLATFORM=offscreen timeout 3s ./build/libreconnect
```

An exit code of `124` (from `timeout`) or `0` means the application stayed healthy for 3 seconds. To mirror CI strictly with isolated XDG directories and check for QML errors:

```bash
TMP_XDG="$(mktemp -d)"
mkdir -p "$TMP_XDG/cfg" "$TMP_XDG/data" "$TMP_XDG/cache" "$TMP_XDG/runtime"
chmod 700 "$TMP_XDG/runtime"
XDG_CONFIG_HOME="$TMP_XDG/cfg" XDG_DATA_HOME="$TMP_XDG/data" \
XDG_CACHE_HOME="$TMP_XDG/cache" XDG_RUNTIME_DIR="$TMP_XDG/runtime" \
QT_QPA_PLATFORM=offscreen QTWEBENGINE_DISABLE_SANDBOX=1 \
timeout 3s ./build/libreconnect > "$TMP_XDG/smoke.log" 2>&1; rc=$?
cat "$TMP_XDG/smoke.log"
rm -rf "$TMP_XDG"
echo "exit=$rc"
```

Verify that no `TypeError`, `ReferenceError`, or `Binding loop` lines appear.

## Coding standards

- Use C++20 (`CMAKE_CXX_STANDARD 20`, no compiler extensions) and keep builds warning-free under `-Wall -Wextra` (GCC/Clang) and `/W4 /utf-8 /permissive-` (MSVC).
- Keep Qt 6.4 compatibility for Ubuntu 24.04; guard Qt 6.5+-only APIs with `#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)`.
- Use Qt 6 CMake APIs (`qt_add_qml_module`, `qt_add_resources`, `qt_add_executable`). Keep all QML imports unversioned (`import QtQuick`, never `import QtQuick 2.15`).
- Wrap every user-visible QML/C++ string in `qsTr()` / `tr()` / `QCoreApplication::translate()` with English source strings, and keep `translations/libreconnect_fa.ts` updated via `lupdate` with 100% finished natural Persian (proper ZWNJ `U+200C`, Persian `ی`/`ک`, `هٔ`, exact `%N` parity, and BiDi isolates only in `.ts` where needed). Keep RTL/BiDi safety in mind (explicit menu widths with `popupMenuSafely()`, `isRtl`-aware alignment/digits, and `LayoutMirroring.enabled: false` on URL/code inputs and progress bars).
- Keep every new QML control accessible to screen readers (NVDA/JAWS on Windows, Orca on Linux) and keyboard-only users: provide translated `Accessible.name` on icon buttons, inputs, and `ComboBox`es, ensure `activeFocusOnTab: true` + visible `#93c5fd` focus rings, move focus into newly opened dialogs via `focusPrimaryControl()`, and announce key state changes through `AccessibilityAnnouncer`. To test manually with Orca on Linux, run `QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1 ./build/libreconnect`.
- Avoid Linux-only hardcoded paths (`/tmp`, `$HOME`). Use `QStandardPaths`, `QDir`, and `QTemporaryDir`.
- Never log raw cookies, `BREEZESESSION`, tokens, or passwords under `LIBRECONNECT_LIVE_DEBUG=1`; pass URLs through `LibreConnect::FormatUtils::redactUrlForDebug()`.
- Never rename `OrganizationName` or `ApplicationName` (`"LibreConnect"`), and keep `*.rnnn binary` in `.gitattributes`.
- Keep every unit test isolated with `QStandardPaths::setTestModeEnabled(true)` and temporary `QSettings` so tests never touch real user configs.

## Routing regression tests

Put every bug-fix or feature test in the matching suite rather than appending everything to `LiveTests.cpp`:

| Suite | Subsystem & topics |
| :--- | :--- |
| `CoreTests` | `AudioFilterChain`, `bd.rnnn`, `AppSettings`, `TranslationManager`, `DeepFilterManager`, `LibraryModel`, `DeepLinkParser`, `FormatUtils`, `SingleInstanceGuard`, `FfmpegLocator`, `TinyAsrManager`, `AccessibilityAnnouncer` |
| `PlayerTests` | `MpvItem` error handling, `TimelineEngine` probing & nested ZIPs, `WhiteboardEngine`, `ChatModel`, Unicode/Persian ZIP extraction |
| `LiveTests` | `LiveProtocolCodec`, `LiveRoomState`, `LiveMediaRelay`, `LiveRoomBootstrap`, `LiveRoomClient`, `LiveFlvMuxer`, `LiveFlvTagReader`, `LiveMediaPublisher`, `LiveSessionRecorder`, PDF download interstitials |
| `ExportTests` | `FfmpegPlanBuilder`, DeepFilter export pre-pass planning, `SrtSubtitleWriter`, `FfmpegProgressParser` |
| `WebTests` | `RecordingQueueModel`, `ServerProfileStore`, `HostCookieStore`, `DownloadPayloadUtils`, `WebSessionManager` |
| `QmlSmokeTests` | Offscreen loading, RTL menus, layout contracts, keyboard/accessibility navigation, and interactive QML component checks |

## Pull request checklist

- Change is focused and matches existing module boundaries (no unrelated formatting churn).
- Compiles cleanly on Qt 6.4+ (Linux) and Qt 6.8+ (Windows MSVC `/W4 /utf-8 /permissive-`).
- QML files use unversioned imports, `qsTr()`, RTL-safe layout/menu sizing, keyboard/screen-reader accessibility, and pass both `qmllint -I build qml/*.qml` and `python3 cmake/check_qml_a11y.py qml`.
- Regression tests added to the matching suite among the 6 CTest targets, using isolated `QStandardPaths`/`QSettings`.
- `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure --parallel -V` passes (and ASan/UBSan passes for C++ memory/concurrency changes).
- `bash -n install.sh && shellcheck -S warning install.sh` passes if `install.sh` was modified.
- `AGENTS.md`, `docs/ARCHITECTURE.md`, `docs/TROUBLESHOOTING.md`, or `docs/TROUBLESHOOTING.fa.md` updated if invariants, modules, or user-facing behavior changed.
