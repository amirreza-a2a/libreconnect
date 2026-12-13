import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

ApplicationWindow {
    id: root

    property string initialZipPath: ""
    property int currentTab: 0 // 0 = Offline Player, 1 = Live Class & Portal
    property bool showMissingPdfPrompt: false
    property bool showSettings: false
    property bool showBatchDownload: false
    property bool showExportDialog: false
    property bool fullscreenMode: false
    property int preFullscreenVisibility: Window.Windowed
    property int pendingManualPdfCtId: -1

    // Responsive layout breakpoints for split-screen & narrow windows
    readonly property bool compactHeader: root.width < 1060
    readonly property bool singleSidePaneMode: root.width < 1200
    readonly property bool overlayDrawerMode: root.width < 800
    readonly property bool overlayDrawerOpen: root.currentTab === 0
                                              && !root.fullscreenMode
                                              && root.overlayDrawerMode
                                              && (settingsStore.libraryPanelVisible || settingsStore.chatPanelVisible)

    readonly property bool anyLibrarySearchFocused: libraryPanel.searchFocused || overlayLibraryPanel.searchFocused

    readonly property bool playerShortcutsEnabled: root.currentTab === 0
                                                   && !root.showMissingPdfPrompt
                                                   && !root.showSettings
                                                   && !root.showBatchDownload
                                                   && !root.showExportDialog
                                                   && !root.anyLibrarySearchFocused

    function openArchiveSafely(pathOrUrl) {
        playerView.saveCurrentProgress()
        root.currentTab = 0
        if (root.overlayDrawerMode) {
            settingsStore.libraryPanelVisible = false
        }
        engine.openZip(pathOrUrl)
    }

    function toggleLibraryPanel() {
        const next = !settingsStore.libraryPanelVisible
        if (next && root.singleSidePaneMode && settingsStore.chatPanelVisible) {
            settingsStore.chatPanelVisible = false
        }
        settingsStore.libraryPanelVisible = next
    }

    function toggleChatPanel() {
        const next = !settingsStore.chatPanelVisible
        if (next && root.singleSidePaneMode && settingsStore.libraryPanelVisible) {
            settingsStore.libraryPanelVisible = false
        }
        settingsStore.chatPanelVisible = next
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

    onSingleSidePaneModeChanged: {
        // When snapping into split-screen, avoid squeezing 3 columns simultaneously
        if (root.singleSidePaneMode && settingsStore.libraryPanelVisible && settingsStore.chatPanelVisible) {
            settingsStore.libraryPanelVisible = false
        }
    }

    onCurrentTabChanged: {
        if (root.currentTab !== 0 && root.fullscreenMode) {
            root.setFullscreen(false)
        }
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
    }

    width: 1380
    height: 850
    minimumWidth: 640
    minimumHeight: 500
    visible: true
    title: engine.loaded && root.currentTab === 0
           ? qsTr("LibreConnect — %1").arg(engine.archiveName)
           : qsTr("LibreConnect — کلاینت و پخش‌کنندهٔ کلاس")
    color: "#0b0e14"

    LayoutMirroring.enabled: true
    LayoutMirroring.childrenInherit: true

    // Distinct IDs (never matching child property names like appSettings / webSession / libraryModel)
    AppSettings {
        id: settingsStore
    }

    TimelineEngine {
        id: engine
        onTimelineReady: {
            playerView.loadTimeline()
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

    VideoExporter {
        id: videoExporter
    }

    LibraryModel {
        id: libraryStore
        downloadsDir: sessionManager.downloadsDir
        currentFilePath: engine.archivePath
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
        title: qsTr("انتخاب فایل زیپ کلاس ادوبی کانکت")
        nameFilters: [qsTr("فایل‌های زیپ (*.zip)")]
        onAccepted: root.openArchiveSafely(selectedFile)
    }

    FileDialog {
        id: pdfDialog
        title: engine.whiteboardEngine.expectedPdfName !== ""
               ? qsTr("انتخاب فایل PDF استاد (%1)").arg(engine.whiteboardEngine.expectedPdfName)
               : qsTr("انتخاب فایل PDF استاد")
        nameFilters: [qsTr("فایل‌های PDF (*.pdf)")]
        onAccepted: {
            const targetId = root.pendingManualPdfCtId > 0
                             ? root.pendingManualPdfCtId
                             : engine.whiteboardEngine.currentCtId
            root.pendingManualPdfCtId = -1
            engine.whiteboardEngine.loadLocalPdf(selectedFile, targetId)
        }
        onRejected: root.pendingManualPdfCtId = -1
    }

    // --- Pro Player Keyboard Shortcuts (guarded against modals & text search input) ---
    Shortcut {
        sequence: "Space"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.togglePlayPause()
    }

    Shortcut {
        sequence: "Left"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.seekRelative(-settingsStore.seekStepSeconds)
    }

    Shortcut {
        sequence: "Right"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.seekRelative(settingsStore.seekStepSeconds)
    }

    Shortcut {
        sequence: "J"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.seekRelative(-10)
    }

    Shortcut {
        sequence: "L"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.seekRelative(10)
    }

    Shortcut {
        sequence: "F"
        enabled: root.playerShortcutsEnabled
        onActivated: root.toggleFullscreen()
    }

    Shortcut {
        sequence: "M"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.toggleMute()
    }

    Shortcut {
        sequence: "V"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.toggleVoiceBoost()
    }

    Shortcut {
        sequence: "B"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.addQuickBookmark()
    }

    Shortcut {
        sequence: "["
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.stepSpeed(-0.25)
    }

    Shortcut {
        sequence: "]"
        enabled: root.playerShortcutsEnabled
        onActivated: playerView.stepSpeed(0.25)
    }

    Shortcut {
        sequence: "C"
        enabled: root.playerShortcutsEnabled && !root.fullscreenMode
        onActivated: root.toggleChatPanel()
    }

    Shortcut {
        sequence: "Ctrl+E"
        enabled: root.playerShortcutsEnabled && engine.loaded && !engine.loading
        onActivated: {
            if (!videoExporter.exporting) {
                videoExporter.resetStatus()
            }
            root.showExportDialog = true
        }
    }

    Shortcut {
        sequence: "K"
        enabled: root.playerShortcutsEnabled && !root.fullscreenMode
        onActivated: root.toggleLibraryPanel()
    }

    // Percentage jump shortcuts 0-9 (0%..90%)
    Shortcut { sequence: "0"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.0) }
    Shortcut { sequence: "1"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.1) }
    Shortcut { sequence: "2"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.2) }
    Shortcut { sequence: "3"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.3) }
    Shortcut { sequence: "4"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.4) }
    Shortcut { sequence: "5"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.5) }
    Shortcut { sequence: "6"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.6) }
    Shortcut { sequence: "7"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.7) }
    Shortcut { sequence: "8"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.8) }
    Shortcut { sequence: "9"; enabled: root.playerShortcutsEnabled; onActivated: playerView.seekToPercent(0.9) }

    Shortcut {
        sequence: "Escape"
        enabled: root.showSettings || root.showExportDialog || root.showMissingPdfPrompt || root.showBatchDownload || root.fullscreenMode || root.overlayDrawerOpen
        onActivated: {
            if (root.showSettings) {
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
    }

    header: Item {
        visible: !root.fullscreenMode
        implicitHeight: root.fullscreenMode ? 0 : headerCol.implicitHeight

        ColumnLayout {
            id: headerCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 54
                color: "#111622"
                clip: true

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: root.compactHeader ? 10 : 16
                    anchors.rightMargin: root.compactHeader ? 10 : 16
                    spacing: root.compactHeader ? 6 : 10

                    RowLayout {
                        spacing: 7

                        Image {
                            source: "qrc:/icons/libreconnect-128.png"
                            Layout.preferredWidth: root.compactHeader ? 24 : 28
                            Layout.preferredHeight: root.compactHeader ? 24 : 28
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            mipmap: true
                        }

                        Rectangle {
                            width: 8
                            height: 8
                            radius: 4
                            color: engine.errorMessage !== ""
                                   ? "#ef4444"
                                   : (engine.loaded ? "#22c55e" : "#3b82f6")
                        }

                        Label {
                            text: qsTr("LibreConnect")
                            font.pixelSize: root.compactHeader ? 14 : 16
                            font.bold: true
                            color: "#f8fafc"
                        }

                        Rectangle {
                            visible: !root.compactHeader
                            radius: 5
                            color: "#1b2335"
                            border.width: 1
                            border.color: "#28354f"
                            implicitWidth: badgeText.implicitWidth + 12
                            implicitHeight: 22

                            Label {
                                id: badgeText
                                anchors.centerIn: parent
                                text: "v" + Qt.application.version
                                font.pixelSize: 11
                                font.family: "monospace"
                                color: "#93c5fd"
                            }
                        }
                    }

                    // Mode switcher tabs
                    RowLayout {
                        spacing: 4

                        AppButton {
                            compact: true
                            active: root.currentTab === 0
                            text: root.compactHeader ? qsTr("آفلاین") : qsTr("پخش‌کنندهٔ آفلاین")
                            onClicked: root.currentTab = 0
                        }

                        AppButton {
                            compact: true
                            active: root.currentTab === 1
                            text: root.compactHeader ? qsTr("کلاس آنلاین") : qsTr("کلاس آنلاین و پورتال")
                            onClicked: root.currentTab = 1
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: !root.compactHeader || engine.errorMessage !== ""
                        text: engine.errorMessage !== ""
                              ? engine.errorMessage
                              : (engine.statusMessage !== ""
                                 ? engine.statusMessage
                                 : qsTr("پخش آنی کلاس‌های ضبط‌شده و اتصال مستقیم به کلاس آنلاین"))
                        color: engine.errorMessage !== "" ? "#f87171" : "#94a3b8"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    Item {
                        Layout.fillWidth: true
                        visible: root.compactHeader && engine.errorMessage === ""
                    }

                    // Live Export Progress Pill (clickable to reopen ExportDialog while exporting in background)
                    AppButton {
                        compact: true
                        primary: true
                        visible: videoExporter.exporting
                        text: qsTr("🎬 خروجی ⁦%1%⁩").arg(Math.round(videoExporter.progress * 100))
                        onClicked: root.showExportDialog = true
                    }

                    // Toggle Course Library drawer button
                    AppButton {
                        compact: true
                        visible: root.currentTab === 0
                        active: settingsStore.libraryPanelVisible
                        text: libraryStore.totalCount > 0
                              ? (root.compactHeader
                                 ? qsTr("دروس (%1)").arg(libraryStore.totalCount)
                                 : qsTr("کتابخانه (%1)").arg(libraryStore.totalCount))
                              : qsTr("کتابخانه")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("باز و بسته کردن کتابخانهٔ دروس (K)")
                        onClicked: root.toggleLibraryPanel()
                    }

                    // Toggle side chat panel button
                    AppButton {
                        compact: true
                        visible: root.currentTab === 0
                        active: settingsStore.chatPanelVisible
                        text: engine.chatModel.totalCount > 0
                              ? qsTr("چت (%1)").arg(engine.chatModel.totalCount)
                              : (root.compactHeader ? qsTr("چت") : qsTr("چت کلاس"))
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("باز و بسته کردن پنل چت (C)")
                        onClicked: root.toggleChatPanel()
                    }

                    AppButton {
                        compact: true
                        active: root.showSettings
                        text: root.compactHeader ? "⚙" : qsTr("تنظیمات")
                        ToolTip.visible: hovered && root.compactHeader
                        ToolTip.text: qsTr("تنظیمات")
                        onClicked: root.showSettings = !root.showSettings
                    }

                    AppButton {
                        primary: true
                        compact: true
                        text: root.compactHeader ? qsTr("📂 ZIP") : qsTr("باز کردن ZIP")
                        ToolTip.visible: hovered && root.compactHeader
                        ToolTip.text: qsTr("باز کردن فایل زیپ کلاس")
                        enabled: !engine.loading
                        onClicked: zipDialog.open()
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: "#1e2636"
                }
            }

            DownloadBanner {
                Layout.fillWidth: true
                webSession: sessionManager
                onOpenDownloadedZipRequested: (zipPath) => root.openArchiveSafely(zipPath)
            }
        }
    }

    Item {
        anchors.fill: parent

        StackLayout {
            anchors.fill: parent
            currentIndex: root.currentTab

            // Tab 0: Resizable 3-Pane Studio Workspace (docked on wide/medium; overlay drawers on < 800px)
            SplitView {
                id: playerSplit
                orientation: Qt.Horizontal
                clip: true

                handle: Rectangle {
                    implicitWidth: 4
                    color: SplitHandle.pressed
                           ? "#3b82f6"
                           : (SplitHandle.hovered ? "#334155" : "#1e2636")
                }

                LibraryPanel {
                    id: libraryPanel
                    visible: settingsStore.libraryPanelVisible && !root.fullscreenMode && !root.overlayDrawerMode
                    clip: true
                    SplitView.preferredWidth: 250
                    SplitView.minimumWidth: 190
                    SplitView.maximumWidth: 380
                    SplitView.fillHeight: true
                    libraryModel: libraryStore
                    onOpenSessionRequested: (filePath) => root.openArchiveSafely(filePath)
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
                    libraryModel: libraryStore
                    fullscreenMode: root.fullscreenMode
                    onOpenZipRequested: zipDialog.open()
                    onToggleFullscreenRequested: root.toggleFullscreen()
                    onExportRequested: {
                        if (!videoExporter.exporting) {
                            videoExporter.resetStatus()
                        }
                        root.showExportDialog = true
                    }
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

                ChatPanel {
                    id: chatPanel
                    visible: settingsStore.chatPanelVisible && !root.fullscreenMode && !root.overlayDrawerMode
                    clip: true
                    SplitView.preferredWidth: 290
                    SplitView.minimumWidth: 200
                    SplitView.maximumWidth: 420
                    SplitView.fillHeight: true
                    chatModel: engine.chatModel
                    onSeekToRecordingTime: (recordingSec) => {
                        playerView.seekToSeconds(recordingSec)
                    }
                    onCloseRequested: settingsStore.chatPanelVisible = false
                }
            }

            // Tab 1: Live Classroom & University Portal (QtWebEngine)
            LiveClassView {
                id: liveClassView
                webSession: sessionManager
                tabActive: root.currentTab === 1
                onOpenBatchDialogRequested: root.showBatchDownload = true
            }
        }

        // Responsive Overlay Drawer for narrow windows (< 800px) so the video never gets crushed
        Rectangle {
            id: overlayBackdrop
            anchors.fill: parent
            color: "#9905080f"
            visible: root.overlayDrawerOpen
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

                LibraryPanel {
                    id: overlayLibraryPanel
                    anchors.fill: parent
                    clip: true
                    libraryModel: libraryStore
                    onOpenSessionRequested: (filePath) => root.openArchiveSafely(filePath)
                    onCloseRequested: settingsStore.libraryPanelVisible = false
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

                ChatPanel {
                    id: overlayChatPanel
                    anchors.fill: parent
                    clip: true
                    chatModel: engine.chatModel
                    onSeekToRecordingTime: (recordingSec) => {
                        playerView.seekToSeconds(recordingSec)
                    }
                    onCloseRequested: settingsStore.chatPanelVisible = false
                }
            }
        }

        // Consent-first Missing PDF Dialog
        Loader {
            id: missingPdfLoader
            anchors.fill: parent
            active: root.showMissingPdfPrompt
            z: 50
            sourceComponent: Component {
                MissingPdfDialog {
                    whiteboardEngine: engine.whiteboardEngine
                    webSession: sessionManager
                    onManualPickRequested: (targetCtId) => {
                        root.pendingManualPdfCtId = targetCtId
                        pdfDialog.open()
                    }
                    onOpenLiveLoginRequested: {
                        root.showMissingPdfPrompt = false
                        root.currentTab = 1
                    }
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
                    timelineEngine: engine
                    appSettings: settingsStore
                    webSession: sessionManager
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
                    webSession: sessionManager
                    onClosed: root.showSettings = false
                }
            }
        }
    }

    Component.onCompleted: {
        if (root.singleSidePaneMode && settingsStore.libraryPanelVisible && settingsStore.chatPanelVisible) {
            settingsStore.libraryPanelVisible = false
        }
        if (root.initialZipPath !== "") {
            root.openArchiveSafely(root.initialZipPath)
        }
    }
}
