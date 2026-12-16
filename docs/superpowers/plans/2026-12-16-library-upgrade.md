# Offline Library (`کتابخانهٔ دروس`) & Course Organization Upgrade Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Upgrade LibreConnect's Offline Library (`کتابخانهٔ دروس`) with filesystem-backed course/session management, sorting, live-recording course auto-routing, and a wrapping RTL Flow chip + card menu QML UI.

**Architecture:** `FormatUtils` provides shared name validation and Persian/ZWNJ normalization; `AppSettings` owns `QSettings` metadata migration (`resumePositions`, `bookmarks`, `pdfMappings`); `LibraryModel` scans direct non-hidden subdirectories (including empty folders), exposes `courseChips`, `sortMode`, `ModifiedDateTextRole`, `IsWatchedRole`, and safe filesystem operations; `LiveSessionRecorder` routes finalized ZIPs into the longest matching course folder; `LibraryPanel.qml` and `LibraryDialogs.qml` present the redesigned RTL UI using `Overlay.overlay` `Popup` dialogs.

**Tech Stack:** C++20, Qt 6.4+ (`QtQuick`, `QtQuick.Controls.Basic`, `QtQuick.Layouts`, `QAbstractListModel`, `QCalendar`, `QSettings`), CMake + Ninja, `QtTest`.

## Global Constraints

- C++20 (`CMAKE_CXX_STANDARD 20`), zero warnings under `-Wall -Wextra` and MSVC `/W4 /utf-8 /permissive-`.
- Qt 6 minimum `6.4`: unversioned QML imports (`import QtQuick`), `qt_add_qml_module` in `CMakeLists.txt`, all user-visible QML strings wrapped in `qsTr()`.
- Cross-platform Linux + Windows paths (`QDir`, `QFileInfo`, `QFile::moveToTrash`, `revealInFileManager`), no hardcoded `/tmp` or `$HOME`.
- Strict test isolation: every test in `tests/LiveTests.cpp` runs with `QStandardPaths::setTestModeEnabled(true)` and isolated `QSettings` inside `QTemporaryDir`.
- Never overwrite `OrganizationName`/`ApplicationName` (`"LibreConnect"`).

---

### Task 1: Name Validation, Persian Normalization & Metadata Migration (`FormatUtils`, `AppSettings`, `TimelineEngine`)

**Files:**
- Modify: `src/core/FormatUtils.h`
- Modify: `src/core/FormatUtils.cpp`
- Modify: `src/core/AppSettings.h`
- Modify: `src/core/AppSettings.cpp`
- Modify: `src/player/TimelineEngine.h`
- Modify: `src/player/TimelineEngine.cpp`

**Interfaces:**
- `FormatUtils::normalizeForCourseMatch(const QString &raw) -> QString`
- `FormatUtils::validateLibraryEntryName(const QString &raw, bool stripZipExt, QString *cleanOut, QString *errorOut) -> bool`
- `AppSettings::migrateSessionMetadata(const QString &oldZipPath, const QString &newZipPath)` (static)
- `AppSettings::migrateCourseFolderMetadata(const QString &oldFolderPath, const QString &newFolderPath)` (static)
- `TimelineEngine::updateArchivePathIfMatching(const QString &oldPath, const QString &newPath)` (`Q_INVOKABLE`)

- [ ] **Step 1: Add normalization and validation helpers to `FormatUtils.{h,cpp}`**

In `src/core/FormatUtils.h`, declare:
```cpp
QString normalizeForCourseMatch(const QString &raw);
bool validateLibraryEntryName(const QString &raw,
                              bool stripZipExt,
                              QString *cleanOut,
                              QString *errorOut = nullptr);
```

In `src/core/FormatUtils.cpp`, implement `normalizeForCourseMatch`:
- Replace Arabic yeh (`0x064A`, `0x0649`) with Persian yeh (`0x06CC`), Arabic kaf (`0x0643`) with Persian kaf (`0x06A9`).
- Remove ZWNJ (`0x200C`) and ZWSP (`0x200B`).
- Collapse whitespace (`\s+`) to single `' '`, trim, and lowercase.

Implement `validateLibraryEntryName`:
- Trim whitespace; if `stripZipExt` and `name.endsWith(".zip", Qt::CaseInsensitive)`, chop 4 chars and trim again.
- Reject empty, `.` or `..`, any `/`, `\`, ASCII control chars (`0x00..0x1F`, `0x7F`), Windows-illegal chars (`< > : " | ? *`), trailing `.`, or Windows reserved device names (`CON`, `PRN`, `AUX`, `NUL`, `COM1..9`, `LPT1..9`) with a clear Persian error message.

- [ ] **Step 2: Add metadata migration helpers to `AppSettings.{h,cpp}`**

In `src/core/AppSettings.{h,cpp}`, add static helpers:
- `migrateSessionMetadata(const QString &oldZipPath, const QString &newZipPath)`:
  - Compute `oldKey = FormatUtils::resumeKeyHash(oldZipPath)` and `newKey = FormatUtils::resumeKeyHash(newZipPath)`.
  - Move `resumePositions/<oldKey>_pos` & `_prog` -> `<newKey>_pos` & `_prog` if present, removing old keys.
  - Move `bookmarks/<oldKey>` -> `<newKey>` if present, removing old key.
  - Under `pdfMappings`, migrate any key matching `oldKey` or `cleanOldPath`, and update any stored path value matching `cleanOldPath`.
- `migrateCourseFolderMetadata(const QString &oldFolderPath, const QString &newFolderPath)`:
  - For each known file path (or scanning `newFolderPath` for `*.zip`), call `migrateSessionMetadata` for `oldFolder/fileName` -> `newFolder/fileName`.
  - Under `pdfMappings`, update any stored PDF path starting with `cleanOldFolder + "/"` to `cleanNewFolder + "/" + relPath`.

- [ ] **Step 3: Add `TimelineEngine::updateArchivePathIfMatching`**

If the user renames or moves the currently open ZIP session, `TimelineEngine::updateArchivePathIfMatching(oldPath, newPath)` updates `m_archivePath`, `m_archiveName`, and emits `loadedChanged()` so `PlayerView.saveCurrentProgress()` writes resume position under the new path.

---

### Task 2: Filesystem-Backed Course & Session Management (`LibraryModel`)

**Files:**
- Modify: `src/core/LibraryModel.h`
- Modify: `src/core/LibraryModel.cpp`

**Interfaces:**
- Enum `SortMode { SortNewest = 0, SortName = 1, SortUnwatchedFirst = 2 }` (`Q_ENUM(SortMode)`)
- Properties: `courseChips` (`QVariantList`), `sortMode` (`int`), `lastError` (`QString`)
- Roles: `ModifiedDateTextRole` (`modifiedDateText`), `IsWatchedRole` (`isWatched`)
- `Q_INVOKABLE` methods returning `QVariantMap { ok, error [, filePath] }`:
  - `createCourseFolder(const QString &courseName)`
  - `renameCourseFolder(const QString &oldName, const QString &newName)`
  - `deleteCourseFolder(const QString &courseName)`
  - `renameSession(const QString &filePath, const QString &newBaseName)`
  - `moveSessionToCourse(const QString &filePath, const QString &targetCourse)`
  - `trashSession(const QString &filePath)`
- `Q_INVOKABLE void revealInFileManager(const QString &filePath) const`
- Signal: `sessionPathMigrated(const QString &oldPath, const QString &newPath)`

- [ ] **Step 1: Extend `LibraryEntry`, properties, roles, and sorting**

- Load `library/sortMode` in `LibraryModel` constructor; persist in `setSortMode(int mode)`.
- In `refresh()`:
  - Scan root `*.zip` files (`> kMinValidZipBytes`).
  - Scan direct subdirectories via `QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable`, skipping any entry where `sub.isHidden()` or `sub.fileName().startsWith('.')` (ignores `.lc_rec_*`).
  - Include every non-hidden subfolder in `m_courseNames` and `m_courseChips` even when it contains 0 valid ZIPs.
  - Populate `m_courseChips` with `{ name, count, isAll, isGeneral }` maps.
  - Format `modifiedDateText` concisely using `QCalendar(QCalendar::System::Jalali)` + `QLocale(QLocale::Persian, QLocale::Iran)` wrapped in `\u2066...\u2069`, and store `modifiedMs = fi.lastModified().toMSecsSinceEpoch()`.
- In `rebuildFiltered()`:
  - Filter by `selectedCourse` and `searchQuery`, then sort according to `m_sortMode` (`SortNewest`, `SortName`, `SortUnwatchedFirst`).

- [ ] **Step 2: Implement safe folder & session operations**

- Guard every operation with `isInsideDownloadsDir()` path-containment check (`cleanDownloadsDir + "/"`).
- Reject reserved course labels (`همه`, `همهٔ دروس`, `عمومی`) for folder creation/renaming/deletion.
- `deleteCourseFolder`: check `QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System` is empty before `rmdir()`; refuse non-empty folders with clear Persian guidance.
- `renameSession` / `moveSessionToCourse`: refuse overwrite, call `QFile::rename`, handle locked-file error message, call `AppSettings::migrateSessionMetadata`, update `m_currentFilePath` and emit `sessionPathMigrated`, then `refresh()`.
- `trashSession`: call `QFile::moveToTrash(cleanPath)`; return Persian error if trash fails; refresh on success.
- `revealInFileManager`: on Windows `explorer.exe /select,<nativePath>` (with parent folder fallback); on Linux `QDesktopServices::openUrl(QUrl::fromLocalFile(parentDir))`.

---

### Task 3: Auto-Route Live Recordings into Matching Course Folders (`LiveSessionRecorder`)

**Files:**
- Modify: `src/live/LiveSessionRecorder.h`
- Modify: `src/live/LiveSessionRecorder.cpp`

**Interfaces:**
- `static QString resolveCourseTargetDir(const QString &downloadsDir, const QString &roomName)`
- `static QString buildUniqueZipPath(const QString &downloadsDir, const QString &roomName, const QDateTime &startDt)`

- [ ] **Step 1: Implement `resolveCourseTargetDir` and wire into `buildUniqueZipPath`**

- Sanitize `roomName` via `FormatUtils::sanitizeFileComponent(roomName, QStringLiteral("LiveClass"))`, then normalize via `FormatUtils::normalizeForCourseMatch`.
- Scan direct non-hidden subdirectories of `downloadsDir` (skipping `.`-prefixed and hidden dirs).
- For each subdirectory, normalize its name; match when `!normFolder.isEmpty()` and `normRoom.startsWith(normFolder)` and (`normRoom.size() == normFolder.size()` || `!normRoom.at(normFolder.size()).isLetterOrNumber()`).
- Pick the matching folder with the largest `normFolder.size()`, falling back to `downloadsDir` when none match.
- `buildUniqueZipPath` uses `resolveCourseTargetDir(downloadsDir, roomName)` as the output directory.

---

### Task 4: Library Panel UI/UX Redesign (`LibraryPanel.qml`, `LibraryDialogs.qml`, `Main.qml`, `CMakeLists.txt`)

**Files:**
- Create: `qml/LibraryDialogs.qml`
- Modify: `qml/LibraryPanel.qml`
- Modify: `qml/Main.qml`
- Modify: `CMakeLists.txt`

**Interfaces:**
- `LibraryDialogs` exposes `openNewFolder()`, `openRenameFolder(name)`, `openDeleteFolder(name)`, `openRenameSession(filePath, title)`, `openMoveSession(filePath, title, currentCourse)`, `openTrashSession(filePath, title)`, and `readonly property bool anyOpen`.
- `LibraryPanel` exposes `readonly property bool modalOpen: dialogs.anyOpen` and `signal feedbackRequested(string message, bool isError)`.

- [ ] **Step 1: Create `qml/LibraryDialogs.qml` with `Overlay.overlay` `Popup` modals**

Implement dark-themed modal `Popup` dialogs (`parent: Overlay.overlay`, `modal: true`, `anchors.centerIn: parent`, `LayoutMirroring.enabled: true`):
1. Folder Name Dialog (Create / Rename course folder)
2. Rename Session Dialog (pre-filled with current title)
3. Move Session to Course Dialog (lists `عمومی` + existing custom folders + inline "create & move" input/button)
4. Confirmation Dialog (Delete empty folder / Move session to trash)

- [ ] **Step 2: Redesign `qml/LibraryPanel.qml`**

- **Header**: Title `کتابخانهٔ دروس`, total count badge, Open Folder icon button (`📁`), `+ پوشه جدید`, Refresh (`↻`), Close (`✕`).
- **Inline feedback banner**: Dismissible error/success banner shown on operation errors (or confirmations).
- **Search & Sort Bar**: Search `TextInput` + clear button paired with compact Sort menu button (`جدیدترین` / `نام` / `دیده‌نشده‌ها`).
- **Wrapping Course Chips (`Flow`)**: `Flickable` (capped max height `116`, vertical scrollbar as needed) containing RTL `Flow` of `courseChips` pills formatted as `همه (۷)` / `میدانها و امواج (۲)` with right-click context menu (`تغییر نام پوشه`, `حذف پوشه`) on custom folders.
- **Session Cards**: Title, `دیده‌شده` green pill (`isWatched`), `پخش` current badge (`isCurrent`), `courseName` pill, metadata row (`sizeText · modifiedDateText · %`), primary `پخش` button, `⋮` button + right-click `Menu` (`تغییر نام جلسه`, `انتقال به پوشه...`, `نمایش در پوشه`, `انتقال به سطل زباله`), and thin bottom progress bar.

- [ ] **Step 3: Wire `LibraryPanel` & `LibraryDialogs` in `Main.qml` and register in `CMakeLists.txt`**

- Add `qml/LibraryDialogs.qml` to `CMakeLists.txt` (`qt_add_qml_module` and `test_batch_qml` alongside `qml/LibraryPanel.qml`).
- In `Main.qml`, connect `libraryStore.sessionPathMigrated` to `engine.updateArchivePathIfMatching(oldPath, newPath)`, forward `LibraryPanel.feedbackRequested` to `root.showToast`, include `libraryPanel.modalOpen` in `modalOpen`, and adjust `SplitView.preferredWidth: 280` (`minimumWidth: 210`).

---

### Task 5: Unit Tests & Verification Gate (`tests/LiveTests.cpp`)

**Files:**
- Modify: `tests/LiveTests.cpp`

- [ ] **Step 1: Add unit tests to `tests/LiveTests.cpp`**

Add `testLibraryCourseManagementAndRouting()` and `testLibraryPanelQmlSmoke()` covering:
- `createCourseFolder`, empty-folder visibility in `courseChips`, `renameCourseFolder` (including `selectedCourse` update and `resumeProgress` + `pdfMappings` migration), `deleteCourseFolder` (empty succeeds, non-empty refused).
- `renameSession` (preserves `.zip`, refuses duplicate, rejects traversal/illegal chars, migrates `resumeProgress` & `pdfMappings`, updates `currentFilePath`).
- `moveSessionToCourse` (existing folder, auto-creating new folder, back to `عمومی`, migrates `resumeProgress`).
- `trashSession` and `sortMode` (`SortNewest`, `SortName`, `SortUnwatchedFirst`) + `ModifiedDateTextRole` + `IsWatchedRole`.
- `LiveSessionRecorder` auto-routing (`میدانها و امواج-s14051-290232031-1` -> `میدانها و امواج/`, longest prefix wins, boundary check prevents partial-word match).
- Offscreen QML load smoke test for `LibraryPanel.qml`.

- [ ] **Step 2: Run full build, test suite, and offscreen app QML smoke check**

Run:
```bash
cmake -B build -G Ninja && cmake --build build -j"$(nproc)" && QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -V
```
Verify offscreen app launch emits zero QML warnings/errors, then commit cleanly to `main`.
