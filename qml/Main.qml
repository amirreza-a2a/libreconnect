import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Templates as T
import LibreConnect

ApplicationWindow {
    id: root

    property string initialZipPath: ""
    property string initialUrl: ""
    property var instanceGuard: null
    required property AppSettings settingsStore
    required property TranslationManager translationStore
    property AiPromptStore promptStore: null
    readonly property AiPromptStore activePromptStore: root.promptStore ? root.promptStore : fallbackPromptStore
    property string pendingLiveUrl: ""
    property string pendingLiveRawUrl: ""
    property string toastMessage: ""
    property bool toastIsError: false
    property int currentTab: 0 // 0 = Offline Player, 1 = Live Class & Portal
    property bool liveTabEverOpened: false
    property bool showLanguagePicker: false
    property bool showMissingPdfPrompt: false
    property bool showSettings: false
    property bool showPromptManager: false
    property bool showBatchDownload: false
    property bool showExportDialog: false
    property bool fullscreenMode: false
    property int preFullscreenVisibility: Window.Windowed
    property int pendingManualPdfCtId: -1
    property string pendingSeekPath: ""
    property double pendingSeekSec: -1.0

    // Responsive layout breakpoints for split-screen & narrow windows
    readonly property bool compactHeader: root.width < 1060
    readonly property bool singleSidePaneMode: root.width < 1200
    readonly property bool overlayDrawerMode: root.width < 800
    readonly property bool overlayDrawerOpen: root.currentTab === 0
                                              && !root.fullscreenMode
                                              && root.overlayDrawerMode
                                              && (settingsStore.libraryPanelVisible || settingsStore.chatPanelVisible)

    readonly property bool modalOpen: root.showLanguagePicker
                                      || root.showMissingPdfPrompt
                                      || root.showSettings
                                      || root.showPromptManager
                                      || root.showBatchDownload
                                      || root.showExportDialog
                                      || libraryPanel.modalOpen
                                      || (overlayLibraryLoader.item ? overlayLibraryLoader.item.modalOpen : false)

    readonly property bool anyLibrarySearchFocused: libraryPanel.searchFocused
                                                    || (overlayLibraryLoader.item ? overlayLibraryLoader.item.searchFocused : false)

    property int lastLandmarkIndex: 0

    readonly property bool focusedControlConsumesText: a11y.itemConsumesTextInput(root.activeFocusItem)
    readonly property bool focusedControlConsumesSpace: a11y.itemConsumesSpaceKey(root.activeFocusItem)
    readonly property bool focusedControlConsumesArrows: a11y.itemConsumesArrowKeys(root.activeFocusItem)

    readonly property bool playerShortcutsEnabled: root.currentTab === 0
                                                   && !root.modalOpen
                                                   && !root.anyLibrarySearchFocused
                                                   && !root.focusedControlConsumesText

    function openArchiveSafely(pathOrUrl, keepPendingSeek) {
        const target = String(pathOrUrl || "").trim()
        if (target === "") {
            return
        }
        if (!keepPendingSeek) {
            root.pendingSeekPath = ""
            root.pendingSeekSec = -1.0
        }
        playerView.saveCurrentProgress()
        root.currentTab = 0
        if (root.overlayDrawerMode) {
            settingsStore.libraryPanelVisible = false
        }
        libraryStore.refresh()
        engine.openZip(target)
    }

    function openArchiveAt(pathOrUrl, startSec) {
        const target = String(pathOrUrl || "").trim()
        const sec = Math.max(0.0, Number(startSec || 0.0))
        if (target === "") {
            return
        }
        if (engine.loaded && !engine.loading && engine.archivePath === target) {
            root.currentTab = 0
            if (root.overlayDrawerMode) {
                settingsStore.libraryPanelVisible = false
            }
            playerView.seekToSeconds(sec)
            return
        }
        root.pendingSeekPath = target
        root.pendingSeekSec = sec
        root.openArchiveSafely(target, true)
    }

    function openExportDialog() {
        if (!videoExporter.exporting) {
            videoExporter.resetStatus()
        }
        if (!deckPdfStore.exporting) {
            deckPdfStore.resetStatus()
        }
        root.showExportDialog = true
    }

    function showToast(msg, isError) {
        root.toastMessage = msg
        root.toastIsError = Boolean(isError)
        toastHideTimer.restart()
        if (msg && String(msg).trim() !== "") {
            a11y.announce(msg, Boolean(isError))
        }
    }

    function cycleLandmark(direction) {
        const targets = []
        if (!root.fullscreenMode) {
            targets.push({ name: qsTr("Main navigation toolbar"), focusFn: () => appHeader.focusPrimaryControl() })
        }
        if (root.currentTab === 0) {
            if (libraryPanel.visible) {
                targets.push({ name: qsTr("Course library"), focusFn: () => libraryPanel.focusPrimaryControl() })
            }
            targets.push({ name: qsTr("Class player controls"), focusFn: () => playerView.focusPrimaryControl() })
            if (chatPanel.visible) {
                targets.push({ name: qsTr("Class chat and transcript"), focusFn: () => chatPanel.focusPrimaryControl() })
            }
        }
        if (targets.length === 0) {
            return
        }
        const step = direction < 0 ? -1 : 1
        root.lastLandmarkIndex = (root.lastLandmarkIndex + step + targets.length) % targets.length
        const chosen = targets[root.lastLandmarkIndex]
        chosen.focusFn()
        a11y.announcePolite(chosen.name)
    }

    function announceCurrentStatus() {
        if (root.currentTab === 0) {
            playerView.announceStatus()
        } else {
            a11y.announcePolite(qsTr("Live Class and Portal tab"))
        }
    }

    function bringToFront() {
        root.show()
        root.raise()
        root.requestActivate()
    }

    function handleExternalUrl(rawUrl) {
        const res = sessionManager.resolveAndPrepareUrl(rawUrl)
        if (!res || !res.valid) {
            root.showToast(res && res.error ? res.error : qsTr("The class link URL is invalid."), true)
            root.bringToFront()
            return
        }
        const cleanRaw = String(rawUrl || "").trim()
        root.pendingLiveUrl = res.roomUrl
        root.pendingLiveRawUrl = cleanRaw
        root.liveTabEverOpened = true
        root.currentTab = 1
        if (liveClassLoader.item) {
            liveClassLoader.item.openExternalRoomUrl(res.roomUrl, cleanRaw)
            root.pendingLiveUrl = ""
            root.pendingLiveRawUrl = ""
        }
        root.bringToFront()
        if (res.injectedSession) {
            root.showToast(qsTr("Injected %1 session; opening class...").arg(res.host), false)
        } else {
            root.showToast(qsTr("Opening class on %1...").arg(res.host), false)
        }
    }

    function openPortalForMissingPdf() {
        root.showMissingPdfPrompt = false
        root.liveTabEverOpened = true
        root.currentTab = 1
    }

    function openManualPdfPicker(targetCtId) {
        root.pendingManualPdfCtId = targetCtId
        root.showMissingPdfPrompt = false
        manualPdfOpenTimer.restart()
    }

    function toggleLibraryPanel() {
        const next = !settingsStore.libraryPanelVisible
        if (next && root.singleSidePaneMode && settingsStore.chatPanelVisible) {
            settingsStore.chatPanelVisible = false
        }
        settingsStore.libraryPanelVisible = next
        a11y.announcePolite(next ? qsTr("Course library opened") : qsTr("Course library closed"))
    }

    function toggleChatPanel() {
        const next = !settingsStore.chatPanelVisible
        if (next && root.singleSidePaneMode && settingsStore.libraryPanelVisible) {
            settingsStore.libraryPanelVisible = false
        }
        settingsStore.chatPanelVisible = next
        a11y.announcePolite(next ? qsTr("Chat and transcript panel opened") : qsTr("Chat and transcript panel closed"))
    }

    function setFullscreen(enabled) {
        if (root.fullscreenMode === enabled) {
            return
        }
        if (enabled) {
            if (root.visibility !== Window.FullScreen) {
                root.preFullscreenVisibility = root.visibility
            }
            root.fullscreenMode = true
            root.visibility = Window.FullScreen
        } else {
            root.fullscreenMode = false
            root.visibility = (root.preFullscreenVisibility === Window.Maximized)
                              ? Window.Maximized
                              : Window.Windowed
        }
    }

    function toggleFullscreen() {
        if (root.currentTab !== 0) {
            return
        }
        root.setFullscreen(!root.fullscreenMode)
    }

    function handleEscape() {
        if (root.showLanguagePicker) {
            return
        }
        if (root.showPromptManager) {
            root.showPromptManager = false
        } else if (root.showSettings) {
            root.showSettings = false
        } else if (root.showExportDialog) {
            root.showExportDialog = false
        } else if (root.showBatchDownload) {
            root.showBatchDownload = false
        } else if (root.showMissingPdfPrompt && !sessionManager.downloading) {
            root.showMissingPdfPrompt = false
        } else if (root.overlayDrawerOpen) {
            settingsStore.libraryPanelVisible = false
            settingsStore.chatPanelVisible = false
        } else if (root.fullscreenMode) {
            root.setFullscreen(false)
        }
    }

    onSingleSidePaneModeChanged: {
        // When snapping into split-screen, avoid squeezing 3 columns simultaneously
        if (root.singleSidePaneMode && settingsStore.libraryPanelVisible && settingsStore.chatPanelVisible) {
            settingsStore.libraryPanelVisible = false
        }
    }

    onCurrentTabChanged: {
        if (root.currentTab === 1) {
            root.liveTabEverOpened = true
        }
        if (root.currentTab !== 0 && root.fullscreenMode) {
            root.setFullscreen(false)
        }
        a11y.announcePolite(root.currentTab === 0 ? qsTr("Offline Player tab") : qsTr("Live Class and Portal tab"))
    }

    onVisibilityChanged: {
        if (root.visibility !== Window.FullScreen && root.fullscreenMode) {
            root.fullscreenMode = false
        }
    }

    onClosing: {
        playerView.saveCurrentProgress()
        if (videoExporter.exporting) {
            videoExporter.cancelExport()
        }
        if (batchTranscriptStore.running) {
            batchTranscriptStore.cancel()
        }
    }

    width: 1380
    height: 850
    minimumWidth: 640
    minimumHeight: 500
    visible: true
    title: engine.loaded && root.currentTab === 0
           ? qsTr("LibreConnect — %1").arg(engine.archiveName)
           : qsTr("LibreConnect — Native Client & Offline Player")
    color: "#0b0e14"

    LayoutMirroring.enabled: root.translationStore ? root.translationStore.isRtl : true
    LayoutMirroring.childrenInherit: true

    // Distinct IDs (never matching child property names like appSettings / webSession / libraryModel)
    AccessibilityAnnouncer {
        id: a11y
        liveRegionTarget: a11yLiveRegion
    }

    AiPromptStore {
        id: fallbackPromptStore
    }

    // Off-screen polite/assertive live region for Qt 6.4-6.7 AT-SPI2 / Orca compatibility
    Item {
        id: a11yLiveRegion
        width: 1
        height: 1
        opacity: 0
        Accessible.role: Accessible.AlertMessage
        Accessible.name: a11y.lastAnnouncement
    }

    DeepFilterManager {
        id: deepFilterStore
    }

    TinyAsrManager {
        id: tinyAsrStore
        selectedModel: settingsStore.tinyAsrModel
    }

    SilenceSkipper {
        id: silenceSkipper
    }

    TranscriptEngine {
        id: transcriptStore
        property bool _wasTranscribing: false
        onStateChanged: {
            if (transcribing && !_wasTranscribing) {
                a11y.announcePolite(qsTr("Speech transcription started"))
            }
            if (hasTranscript && !transcribing && engine.loaded) {
                silenceSkipper.syncFromTranscript(transcriptStore, engine.totalDuration)
            }
            _wasTranscribing = transcribing
        }
        onTranscriptionCompleted: {
            transcriptSearchStore.invalidateCache()
            if (engine.loaded) {
                silenceSkipper.syncFromTranscript(transcriptStore, engine.totalDuration)
            }
            a11y.announcePolite(qsTr("Speech transcription completed"))
        }
        onTranscriptionFailed: (message) => {
            if (message !== "") {
                a11y.announceAssertive(qsTr("Transcription error: %1").arg(message))
            }
        }
    }

    TimelineEngine {
        id: engine
        onTimelineReady: {
            let seekTarget = -1.0
            if (root.pendingSeekSec >= 0.0
                && (root.pendingSeekPath === "" || root.pendingSeekPath === engine.archivePath)) {
                seekTarget = root.pendingSeekSec
            }
            root.pendingSeekPath = ""
            root.pendingSeekSec = -1.0
            playerView.loadTimeline(seekTarget >= 0.0 ? seekTarget : undefined)
            transcriptStore.loadSession(engine, settingsStore.tinyAsrModel)
            silenceSkipper.loadSession(engine, transcriptStore)
            if (settingsStore.smartSilenceSkip && !silenceSkipper.ready) {
                silenceSkipper.analyzeAudioIfNeeded(engine)
            }
            a11y.announcePolite(qsTr("Class loaded: %1").arg(engine.archiveName))
        }
        onErrorMessageChanged: {
            if (errorMessage !== "") {
                root.pendingSeekPath = ""
                root.pendingSeekSec = -1.0
                a11y.announceAssertive(errorMessage)
            }
        }
    }

    WebSessionManager {
        id: sessionManager

        onPdfDownloadCompleted: (filePath, targetCtId) => {
            root.showMissingPdfPrompt = false
            engine.whiteboardEngine.loadLocalPdf(filePath, targetCtId)
        }

        onZipDownloadCompleted: (filePath) => {
            libraryStore.refresh()
        }
    }

    // Always-active lightweight WebEngineProfile host so Tab 0 persistent cookies work without instantiating Chromium views
    WebProfileHost {
        id: webProfileHost
        webSession: sessionManager
        onQueueDownloadClaimed: {
            if (liveClassLoader.item) {
                liveClassLoader.item.onQueueDownloadClaimed()
            }
        }
    }

    VideoExporter {
        id: videoExporter
        deepFilterCliPath: deepFilterStore.cliExecutablePath
        deepFilterEnabled: settingsStore.deepFilterEnabled && deepFilterStore.installed
    }

    DeckPdfExporter {
        id: deckPdfStore
    }

    LibraryModel {
        id: libraryStore
        downloadsDir: sessionManager.downloadsDir
        currentFilePath: engine.archivePath
        uiLanguage: root.translationStore ? root.translationStore.currentLanguage : "fa"
        onSessionPathMigrated: (oldPath, newPath) => {
            transcriptStore.migrateCacheForSession(oldPath, newPath)
            engine.updateArchivePathIfMatching(oldPath, newPath)
            settingsStore.refreshRememberedPdfCount()
            transcriptSearchStore.invalidateCache()
        }
    }

    LibraryTranscriptSearchModel {
        id: transcriptSearchStore
        libraryModel: libraryStore
        activeModelId: settingsStore.tinyAsrModel
    }

    BatchTranscriptQueue {
        id: batchTranscriptStore
        onSessionTranscribed: (filePath, modelId) => {
            transcriptSearchStore.invalidateCache()
            if (engine.loaded && engine.archivePath === filePath) {
                transcriptStore.loadSession(engine, settingsStore.tinyAsrModel)
            }
        }
        onQueueFinished: (completed, skipped, failed) => {
            transcriptSearchStore.invalidateCache()
            if (batchTranscriptStore.statusText !== "") {
                root.showToast(batchTranscriptStore.statusText, failed > 0 && completed === 0)
            }
        }
        onQueueCancelled: {
            a11y.announcePolite(qsTr("Batch transcription cancelled"))
        }
    }

    Connections {
        target: sessionManager.recordingQueue
        function onItemDownloadCompleted(filePath) {
            libraryStore.refresh()
        }
    }

    Connections {
        target: engine.whiteboardEngine
        function onMissingPdfsDetected() {
            if (root.currentTab === 0 && settingsStore.promptMissingPdf) {
                root.showMissingPdfPrompt = true
            }
        }
        function onPdfStateChanged() {
            settingsStore.refreshRememberedPdfCount()
        }
    }

    FileDialog {
        id: zipDialog
        title: qsTr("Select Adobe Connect Class ZIP")
        nameFilters: [qsTr("ZIP files (*.zip *.ZIP)"), qsTr("All files (*)")]
        onAccepted: root.openArchiveSafely(selectedFile)
    }

    FileDialog {
        id: pdfDialog
        title: engine.whiteboardEngine.expectedPdfName !== ""
               ? (engine.whiteboardEngine.expectedPdfIsPowerPoint
                  ? qsTr("Select Instructor Slides (%1)").arg(engine.whiteboardEngine.expectedPdfName)
                  : qsTr("Select Instructor PDF (%1)").arg(engine.whiteboardEngine.expectedPdfName))
               : qsTr("Select Instructor Slides")
        nameFilters: [
            qsTr("Slides (*.pdf *.PDF *.pptx *.PPTX *.ppt *.PPT)"),
            qsTr("PDF files (*.pdf *.PDF)"),
            qsTr("PowerPoint files (*.pptx *.PPTX *.ppt *.PPT)"),
            qsTr("All files (*)")
        ]
        onAccepted: {
            const targetId = root.pendingManualPdfCtId > 0
                             ? root.pendingManualPdfCtId
                             : engine.whiteboardEngine.currentCtId
            root.pendingManualPdfCtId = -1
            engine.whiteboardEngine.loadLocalPdf(selectedFile, targetId)
        }
        onRejected: root.pendingManualPdfCtId = -1
    }

    // Owned by root so closing missingPdfLoader never cancels the deferred FileDialog.open()
    Timer {
        id: manualPdfOpenTimer
        interval: 0
        repeat: false
        onTriggered: pdfDialog.open()
    }

    // Pro Player Keyboard Shortcuts (guarded against modals & text search input)
    AppShortcuts {
        playerShortcutsEnabled: root.playerShortcutsEnabled
        spaceShortcutEnabled: !root.focusedControlConsumesSpace
        arrowShortcutsEnabled: !root.focusedControlConsumesArrows
        fullscreenMode: root.fullscreenMode
        modalOpen: root.modalOpen
        overlayDrawerOpen: root.overlayDrawerOpen
        exportAvailable: engine.loaded && !engine.loading
        seekStepSeconds: settingsStore.seekStepSeconds

        onTogglePlayPauseRequested: playerView.togglePlayPause()
        onSeekRelativeRequested: (deltaSec) => playerView.seekRelative(deltaSec)
        onSeekToPercentRequested: (percent) => playerView.seekToPercent(percent)
        onToggleFullscreenRequested: root.toggleFullscreen()
        onToggleMuteRequested: playerView.toggleMute()
        onToggleVoiceBoostRequested: playerView.toggleVoiceBoost()
        onToggleSilenceSkipRequested: playerView.toggleSmartSilenceSkip()
        onCycleSilenceSkipSpeedRequested: playerView.cycleSilenceSkipSpeed()
        onAddQuickBookmarkRequested: playerView.addQuickBookmark()
        onStepSpeedRequested: (delta) => playerView.stepSpeed(delta)
        onToggleChatRequested: root.toggleChatPanel()
        onToggleLibraryRequested: root.toggleLibraryPanel()
        onOpenExportRequested: root.openExportDialog()
        onEscapeRequested: root.handleEscape()
        onCycleLandmarkRequested: (dir) => root.cycleLandmark(dir)
        onSwitchTabRequested: (tabIndex) => { root.currentTab = tabIndex }
        onAnnounceStatusRequested: root.announceCurrentStatus()
    }

    header: AppHeader {
        id: appHeader
        visible: !root.fullscreenMode
        enabled: !root.showLanguagePicker
        opacity: root.showLanguagePicker ? 0.25 : 1.0
        compactHeader: root.compactHeader
        currentTab: root.currentTab
        showSettings: root.showSettings
        timelineEngine: engine
        webSession: sessionManager
        exporter: videoExporter
        libraryModel: libraryStore
        appSettings: settingsStore
        hasActiveExport: videoExporter.exporting || deckPdfStore.exporting || deckPdfStore.scanning

        onRequestOpenZip: zipDialog.open()
        onRequestOpenSettings: root.showSettings = !root.showSettings
        onRequestOpenExport: root.showExportDialog = true
        onRequestToggleLibrary: root.toggleLibraryPanel()
        onRequestToggleChat: root.toggleChatPanel()
        onRequestSwitchTab: (tab) => root.currentTab = tab
        onRequestOpenDownloadedZip: (zipPath) => root.openArchiveSafely(zipPath)
    }

    Item {
        anchors.fill: parent

        StackLayout {
            anchors.fill: parent
            enabled: !root.showLanguagePicker
            currentIndex: root.currentTab

            // Tab 0: Resizable 3-Pane Studio Workspace (docked on wide/medium; overlay drawers on < 800px)
            SplitView {
                id: playerSplit
                orientation: Qt.Horizontal
                clip: true

                handle: Rectangle {
                    implicitWidth: 4
                    color: T.SplitHandle.pressed
                           ? "#3b82f6"
                           : (T.SplitHandle.hovered ? "#334155" : "#1e2636")
                }

                LibraryPanel {
                    id: libraryPanel
                    visible: settingsStore.libraryPanelVisible && !root.fullscreenMode && !root.overlayDrawerMode
                    clip: true
                    SplitView.preferredWidth: 300
                    SplitView.minimumWidth: 230
                    SplitView.maximumWidth: 420
                    SplitView.fillHeight: true
                    libraryModel: libraryStore
                    transcriptSearchModel: transcriptSearchStore
                    batchQueue: batchTranscriptStore
                    tinyAsrManager: tinyAsrStore
                    appSettings: settingsStore
                    onOpenSessionRequested: (filePath) => root.openArchiveSafely(filePath)
                    onOpenSessionAtRequested: (filePath, startSec) => root.openArchiveAt(filePath, startSec)
                    onCloseRequested: settingsStore.libraryPanelVisible = false
                }

                PlayerView {
                    id: playerView
                    clip: true
                    SplitView.fillWidth: true
                    SplitView.fillHeight: true
                    SplitView.minimumWidth: 320
                    timelineEngine: engine
                    appSettings: settingsStore
                    deepFilterManager: deepFilterStore
                    transcriptModel: transcriptStore.model
                    silenceSkipper: silenceSkipper
                    libraryModel: libraryStore
                    announcer: a11y
                    fullscreenMode: root.fullscreenMode
                    onOpenZipRequested: zipDialog.open()
                    onToggleFullscreenRequested: root.toggleFullscreen()
                    onExportRequested: root.openExportDialog()
                    onOpenSessionRequested: (filePath) => root.openArchiveSafely(filePath)
                    onOpenPdfRequested: {
                        if (engine.whiteboardEngine.pdfLoaded) {
                            root.pendingManualPdfCtId = engine.whiteboardEngine.currentCtId
                            pdfDialog.open()
                        } else {
                            root.showMissingPdfPrompt = true
                        }
                    }
                }

                RightSidebarPanel {
                    id: chatPanel
                    visible: settingsStore.chatPanelVisible && !root.fullscreenMode && !root.overlayDrawerMode
                    clip: true
                    SplitView.preferredWidth: 310
                    SplitView.minimumWidth: 220
                    SplitView.maximumWidth: 440
                    SplitView.fillHeight: true
                    chatModel: engine.chatModel
                    transcriptEngine: transcriptStore
                    tinyAsrManager: tinyAsrStore
                    timelineEngine: engine
                    appSettings: settingsStore
                    deckPdfExporter: deckPdfStore
                    promptStore: root.activePromptStore
                    onSeekToRecordingTime: (recordingSec) => {
                        playerView.seekToSeconds(recordingSec)
                    }
                    onCloseRequested: settingsStore.chatPanelVisible = false
                    onManagePromptsRequested: root.showPromptManager = true
                }
            }

            // Tab 1: Live Classroom & Server Portal (QtWebEngine — deferred until first open)
            Loader {
                id: liveClassLoader
                active: root.currentTab === 1 || root.liveTabEverOpened
                sourceComponent: Component {
                    LiveClassView {
                        webSession: sessionManager
                        webProfile: webProfileHost.profile
                        appSettings: settingsStore
                        deepFilterManager: deepFilterStore
                        tabActive: root.currentTab === 1
                        initialExternalUrl: root.pendingLiveUrl
                        initialExternalRawUrl: root.pendingLiveRawUrl
                        onExternalUrlConsumed: {
                            root.pendingLiveUrl = ""
                            root.pendingLiveRawUrl = ""
                        }
                        onOpenBatchDialogRequested: root.showBatchDownload = true
                        onToastRequested: (msg, isError) => root.showToast(msg, isError)
                        onRecordingSaved: (zipPath) => {
                            libraryStore.refresh()
                            root.showToast(qsTr("Class recording saved to library."), false)
                        }
                        onOpenRecordedZipRequested: (zipPath) => root.openArchiveSafely(zipPath)
                    }
                }
            }
        }

        // Responsive Overlay Drawer for narrow windows (< 800px) so the video never gets crushed
        Rectangle {
            id: overlayBackdrop
            anchors.fill: parent
            color: "#9905080f"
            visible: root.overlayDrawerOpen
            enabled: !root.showLanguagePicker
            z: 30

            MouseArea {
                anchors.fill: parent
                onClicked: {
                    settingsStore.libraryPanelVisible = false
                    settingsStore.chatPanelVisible = false
                }
            }

            Item {
                visible: root.overlayDrawerOpen && settingsStore.libraryPanelVisible
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.min(parent.width - 48, 300)

                MouseArea {
                    anchors.fill: parent
                    onClicked: {}
                }

                Loader {
                    id: overlayLibraryLoader
                    anchors.fill: parent
                    active: root.overlayDrawerOpen && settingsStore.libraryPanelVisible
                    sourceComponent: Component {
                        LibraryPanel {
                            clip: true
                            libraryModel: libraryStore
                            transcriptSearchModel: transcriptSearchStore
                            batchQueue: batchTranscriptStore
                            tinyAsrManager: tinyAsrStore
                            appSettings: settingsStore
                            onOpenSessionRequested: (filePath) => root.openArchiveSafely(filePath)
                            onOpenSessionAtRequested: (filePath, startSec) => root.openArchiveAt(filePath, startSec)
                            onCloseRequested: settingsStore.libraryPanelVisible = false
                        }
                    }
                }
            }

            Item {
                visible: root.overlayDrawerOpen && settingsStore.chatPanelVisible && !settingsStore.libraryPanelVisible
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.min(parent.width - 48, 320)

                MouseArea {
                    anchors.fill: parent
                    onClicked: {}
                }

                Loader {
                    id: overlayChatLoader
                    anchors.fill: parent
                    active: root.overlayDrawerOpen && settingsStore.chatPanelVisible && !settingsStore.libraryPanelVisible
                    sourceComponent: Component {
                        RightSidebarPanel {
                            clip: true
                            chatModel: engine.chatModel
                            transcriptEngine: transcriptStore
                            tinyAsrManager: tinyAsrStore
                            timelineEngine: engine
                            appSettings: settingsStore
                            deckPdfExporter: deckPdfStore
                            promptStore: root.activePromptStore
                            onSeekToRecordingTime: (recordingSec) => {
                                playerView.seekToSeconds(recordingSec)
                            }
                            onCloseRequested: settingsStore.chatPanelVisible = false
                            onManagePromptsRequested: root.showPromptManager = true
                        }
                    }
                }
            }
        }

        // Consent-first Missing PDF Dialog
        Loader {
            id: missingPdfLoader
            anchors.fill: parent
            active: root.showMissingPdfPrompt
            enabled: !root.showLanguagePicker
            z: 50
            sourceComponent: Component {
                MissingPdfDialog {
                    whiteboardEngine: engine.whiteboardEngine
                    webSession: sessionManager
                    onManualPickRequested: (targetCtId) => root.openManualPdfPicker(targetCtId)
                    onOpenLiveLoginRequested: root.openPortalForMissingPdf()
                    onClosed: root.showMissingPdfPrompt = false
                }
            }
        }

        // Batch Recording Downloader Dialog
        Loader {
            id: batchDownloadLoader
            anchors.fill: parent
            active: root.showBatchDownload
            z: 55
            sourceComponent: Component {
                BatchDownloadDialog {
                    queueModel: sessionManager.recordingQueue
                    onPlayDownloadedZipRequested: (filePath) => {
                        root.showBatchDownload = false
                        root.openArchiveSafely(filePath)
                    }
                    onClosed: root.showBatchDownload = false
                }
            }
        }

        // Shareable Video & Audio Export Dialog
        Loader {
            id: exportDialogLoader
            anchors.fill: parent
            active: root.showExportDialog
            z: 58
            sourceComponent: Component {
                ExportDialog {
                    exporter: videoExporter
                    deckPdfExporter: deckPdfStore
                    timelineEngine: engine
                    appSettings: settingsStore
                    deepFilterManager: deepFilterStore
                    transcriptEngine: transcriptStore
                    webSession: sessionManager
                    announcer: a11y
                    currentPlaybackSec: playerView.currentPosition
                    onClosed: root.showExportDialog = false
                }
            }
        }

        // Settings Dialog
        Loader {
            id: settingsLoader
            anchors.fill: parent
            active: root.showSettings
            z: 60
            sourceComponent: Component {
                SettingsDialog {
                    appSettings: settingsStore
                    translationManager: root.translationStore
                    deepFilterManager: deepFilterStore
                    tinyAsrManager: tinyAsrStore
                    webSession: sessionManager
                    onClosed: root.showSettings = false
                    onManagePromptsRequested: root.showPromptManager = true
                }
            }
        }

        // AI Study Prompt Manager Dialog
        Loader {
            id: promptManagerLoader
            anchors.fill: parent
            active: root.showPromptManager
            z: 65
            sourceComponent: Component {
                PromptManagerDialog {
                    promptStore: root.activePromptStore
                    appSettings: settingsStore
                    transcriptEngine: transcriptStore
                    timelineEngine: engine
                    deckPdfExporter: deckPdfStore
                    onClosed: root.showPromptManager = false
                }
            }
        }

        // First-Run Bilingual Language Picker
        Loader {
            id: languagePickerLoader
            anchors.fill: parent
            active: root.showLanguagePicker
            z: 70
            sourceComponent: Component {
                LanguagePickerDialog {
                    onLanguageSelected: (lang) => {
                        if (root.translationStore.applyLanguage(lang)) {
                            root.settingsStore.selectInitialLanguage(lang)
                            root.showLanguagePicker = false
                        } else {
                            root.showToast(qsTr("Failed to switch language."), true)
                        }
                    }
                }
            }
        }
    }

    Timer {
        id: toastHideTimer
        interval: 4200
        onTriggered: root.toastMessage = ""
    }

    Connections {
        target: root.instanceGuard
        enabled: root.instanceGuard !== null
        function onExternalUrlReceived(url) {
            root.handleExternalUrl(url)
        }
        function onExternalZipReceived(zipPath) {
            root.openArchiveSafely(zipPath)
            root.bringToFront()
        }
        function onRaiseWindowRequested() {
            root.bringToFront()
        }
    }

    Rectangle {
        visible: root.toastMessage !== ""
        Accessible.ignored: true
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        z: 90
        radius: 10
        color: root.toastIsError ? "#3b1116" : "#0b2919"
        border.width: 1
        border.color: root.toastIsError ? "#ef4444" : "#22c55e"
        width: Math.min(root.width - 48, Math.max(220, toastLbl.contentWidth + 36))
        height: toastLbl.contentHeight + 18

        Label {
            id: toastLbl
            anchors.centerIn: parent
            width: Math.min(root.width - 84, 520)
            text: root.toastMessage
            color: root.toastIsError ? "#fecaca" : "#bbf7d0"
            font.pixelSize: 12
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
        }
    }

    Component.onCompleted: {
        root.showLanguagePicker = root.settingsStore.languagePromptNeeded
        if (root.singleSidePaneMode && settingsStore.libraryPanelVisible && settingsStore.chatPanelVisible) {
            settingsStore.libraryPanelVisible = false
        }
        if (root.initialUrl !== "") {
            root.handleExternalUrl(root.initialUrl)
        } else if (root.initialZipPath !== "") {
            root.openArchiveSafely(root.initialZipPath)
        }
    }
}
