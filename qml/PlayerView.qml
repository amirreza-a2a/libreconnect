import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Item {
    id: root
    clip: true

    required property TimelineEngine timelineEngine
    required property AppSettings appSettings
    property var deepFilterManager: null
    property var transcriptModel: null
    property var silenceSkipper: null
    required property LibraryModel libraryModel
    property var announcer: null
    property bool fullscreenMode: false
    property string lastAnnouncedSlideKey: ""

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Class player")

    function focusPrimaryControl() {
        if (root.mediaReady) {
            playPauseBtn.forceActiveFocus(Qt.TabFocusReason)
        } else {
            seekSlider.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    function announceStatus() {
        if (!root.announcer) {
            return
        }
        if (!root.mediaReady) {
            root.announcer.announcePolite(qsTr("No class loaded. Press Open ZIP to select a recording."))
            return
        }
        const stateStr = mpv.playing ? qsTr("Playing") : qsTr("Paused")
        const timeStr = root.announcer.formatTimePositionSpoken(mpv.position, root.effectiveDuration)
        const speedStr = qsTr("Speed %1x").arg(mpv.speed.toFixed(2).replace(/\.00$/, ".0"))
        const volStr = mpv.muted ? qsTr("Muted") : qsTr("Volume %1 percent").arg(Math.round(mpv.volume))
        const wb = root.timelineEngine.whiteboardEngine
        let slideStr = ""
        if (wb.hasContent) {
            if (wb.currentContentIsPdf) {
                const label = wb.currentContentIsPowerPoint
                              ? qsTr("Slide %1").arg(wb.currentPdfPage)
                              : qsTr("Page %1").arg(wb.currentPdfPage)
                slideStr = wb.currentSlideTitle !== "" ? (label + ", " + wb.currentSlideTitle) : label
            } else {
                slideStr = qsTr("Whiteboard page %1").arg(wb.currentWbPage)
            }
        }
        const parts = [stateStr, timeStr, speedStr, volStr]
        if (slideStr !== "") {
            parts.push(slideStr)
        }
        root.announcer.announcePolite(parts.join(". "))
    }

    property var currentBookmarks: []
    property bool preScrubPlaying: false
    property bool hudHovered: false
    property bool hudVisible: true
    property bool showRemainingTime: false
    property bool followPdfZoom: root.appSettings.defaultFollowPdfZoom
    property bool darkBoard: root.appSettings.defaultDarkBoard
    property bool webcamVisible: true
    property bool webcamExpanded: false
    property double basePlaybackSpeed: root.appSettings.defaultPlaybackSpeed
    property bool silenceSkippingActive: false
    property double lastSoftJumpWallMs: 0
    property double manualSeekHoldUntilMs: 0

    readonly property double currentPosition: mpv.position
    readonly property bool mediaReady: root.timelineEngine.loaded && !root.timelineEngine.loading
    readonly property bool hasPrimaryStageContent: mpv.videoActive || root.timelineEngine.whiteboardEngine.hasContent
    readonly property bool webcamAvailable: root.mediaReady && root.timelineEngine.hasWebcam
    readonly property bool webcamInMainStage: webcamLoader.item ? webcamLoader.item.inMainStage : false
    readonly property bool compactControls: root.width < 920
    readonly property bool ultraCompactControls: root.width < 640
    readonly property double effectiveDuration: Math.max(1.0, mpv.duration > 0 ? mpv.duration : root.timelineEngine.totalDuration)
    readonly property int positionSec: Math.floor(mpv.position)

    component DarkMenuItem: MenuItem {
        id: menuItemControl
        width: parent ? parent.width : 220
        implicitWidth: Math.max(160, itemLabel.implicitWidth + leftPadding + rightPadding)
        implicitHeight: 34
        leftPadding: 12
        rightPadding: 12
        hoverEnabled: true

        contentItem: Text {
            id: itemLabel
            width: Math.max(0, menuItemControl.availableWidth)
            text: menuItemControl.text
            font.pixelSize: 12
            color: menuItemControl.highlighted ? "#ffffff" : "#e2e8f0"
            horizontalAlignment: menuItemControl.LayoutMirroring.enabled ? Text.AlignRight : Text.AlignLeft
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: 6
            color: menuItemControl.highlighted ? "#1e293b" : "transparent"
        }
    }

    signal openZipRequested()
    signal openPdfRequested()
    signal toggleFullscreenRequested()
    signal openSessionRequested(string filePath)
    signal exportRequested()

    function wakeHud() {
        root.hudVisible = true
        if (root.fullscreenMode && mpv.playing && !root.hudHovered && !seekSlider.pressed) {
            hudHideTimer.restart()
        } else {
            hudHideTimer.stop()
        }
    }

    function showOsd(icon, message) {
        osdPill.show(icon, message)
        if (root.announcer && message && String(message).trim() !== "") {
            root.announcer.announcePolite(message)
        }
    }

    function saveCurrentProgress() {
        if (!root.timelineEngine.loaded) {
            return
        }
        const path = root.timelineEngine.archivePath
        if (path === "") {
            return
        }
        root.appSettings.saveResumePosition(path, mpv.position, root.effectiveDuration)
        root.libraryModel.refreshProgress()
    }

    function reloadBookmarks() {
        const path = root.timelineEngine.archivePath
        root.currentBookmarks = path !== "" ? root.appSettings.loadBookmarks(path) : []
    }

    function loadTimeline(initialSeekSec) {
        mpv.loadFromTimeline(root.timelineEngine)
        root.basePlaybackSpeed = root.appSettings.defaultPlaybackSpeed
        root.silenceSkippingActive = false
        mpv.setSpeed(root.basePlaybackSpeed)
        mpv.voiceEnhanceMode = root.appSettings.defaultVoiceEnhanceMode
        root.followPdfZoom = root.appSettings.defaultFollowPdfZoom
        root.darkBoard = root.appSettings.defaultDarkBoard
        root.webcamVisible = true
        root.webcamExpanded = false
        root.timelineEngine.whiteboardEngine.updatePosition(0.0)
        root.reloadBookmarks()

        const dur = root.effectiveDuration
        if (initialSeekSec !== undefined && initialSeekSec !== null && initialSeekSec >= 0.0) {
            const targetSec = Math.max(0.0, Math.min(dur, Number(initialSeekSec)))
            mpv.seek(targetSec)
            root.timelineEngine.whiteboardEngine.updatePosition(targetSec)
            root.showOsd("⏱", root.formatTime(targetSec))
        } else {
            const path = root.timelineEngine.archivePath
            if (path !== "") {
                const savedPos = root.appSettings.loadResumePosition(path)
                if (savedPos >= 5.0 && savedPos < dur - 10.0) {
                    mpv.seek(savedPos)
                    root.showOsd("⏮", qsTr("Resumed from %1").arg(root.formatTime(savedPos)))
                }
            }
        }
        if (webcamLoader.item) {
            webcamLoader.item.reloadFromTimeline()
        }
        root.wakeHud()
    }

    function toggleWebcam() {
        if (!root.webcamAvailable) {
            return
        }
        root.webcamVisible = !root.webcamVisible
        if (!root.webcamVisible) {
            root.webcamExpanded = false
        }
        root.showOsd("📷", root.webcamVisible ? qsTr("Webcam: On") : qsTr("Webcam: Hidden"))
        root.wakeHud()
    }

    function toggleWebcamExpanded() {
        if (!root.webcamAvailable || !root.webcamVisible || !root.hasPrimaryStageContent) {
            return
        }
        root.webcamExpanded = !root.webcamExpanded
        root.showOsd(root.webcamExpanded ? "⤢" : "⤡",
                     root.webcamExpanded ? qsTr("Webcam: Main stage") : qsTr("Webcam: Picture-in-picture"))
        root.wakeHud()
    }

    function togglePlayPause() {
        if (!root.mediaReady) {
            return
        }
        mpv.togglePlayPause()
        root.showOsd(mpv.playing ? "▶" : "⏸", mpv.playing ? qsTr("Play") : qsTr("Paused"))
        root.wakeHud()
    }

    function seekToSeconds(sec) {
        if (!root.mediaReady) {
            return
        }
        root.manualSeekHoldUntilMs = Date.now() + 2500
        const clamped = Math.max(0.0, Math.min(root.effectiveDuration, sec))
        mpv.seek(clamped)
        root.showOsd("⏱", root.formatTime(clamped))
        root.wakeHud()
    }

    function seekRelative(deltaSec) {
        if (!root.mediaReady) {
            return
        }
        root.manualSeekHoldUntilMs = Date.now() + 2500
        const target = Math.max(0.0, Math.min(root.effectiveDuration, mpv.position + deltaSec))
        mpv.seek(target)
        const sign = deltaSec >= 0 ? "+" : ""
        root.showOsd(deltaSec >= 0 ? "⏩" : "⏪",
                     qsTr("%1%2s (%3)").arg(sign).arg(Math.round(deltaSec)).arg(root.formatTime(target)))
        root.wakeHud()
    }

    function seekToPercent(percent) {
        if (!root.mediaReady) {
            return
        }
        root.manualSeekHoldUntilMs = Date.now() + 2500
        const target = Math.max(0.0, Math.min(root.effectiveDuration, root.effectiveDuration * percent))
        mpv.seek(target)
        root.showOsd("🎯", qsTr("%1%  (%2)").arg(Math.round(percent * 100)).arg(root.formatTime(target)))
        root.wakeHud()
    }

    function toggleMute() {
        mpv.toggleMute()
        root.showOsd(mpv.muted ? "🔇" : "🔊",
                     mpv.muted ? qsTr("Muted") : qsTr("Volume: %1%").arg(Math.round(mpv.volume)))
        root.wakeHud()
    }

    function toggleVoiceBoost() {
        mpv.cycleVoiceEnhanceMode()
        if (mpv.voiceEnhanceMode === 1) {
            root.showOsd("🎙", qsTr("Voice enhance: Clear (low-cut & speech clarity)"))
        } else if (mpv.voiceEnhanceMode === 2) {
            root.showOsd("🎙✨", qsTr("Voice enhance: Studio (neural denoising)"))
        } else {
            root.showOsd("🎙", qsTr("Voice enhance: Off"))
        }
        root.wakeHud()
    }

    function applyEffectivePlaybackSpeed() {
        if (!root.mediaReady) {
            root.silenceSkippingActive = false
            return
        }
        const silEnd = (root.appSettings.smartSilenceSkip
                        && mpv.playing
                        && !seekSlider.pressed
                        && root.silenceSkipper
                        && root.silenceSkipper.ready)
                       ? root.silenceSkipper.silenceEndAt(mpv.position)
                       : -1.0
        const canSkip = silEnd > mpv.position

        // Hybrid soft jump: for long uninterrupted silences (> 5 s remaining), jump smoothly
        // to just before the next spoken word while respecting a cooldown and manual-seek hold.
        if (canSkip && root.appSettings.silenceSoftJump) {
            const remainingSil = silEnd - mpv.position
            const nowMs = Date.now()
            if (remainingSil >= 5.0
                && (nowMs - root.lastSoftJumpWallMs) >= 1200
                && nowMs >= root.manualSeekHoldUntilMs) {
                const jumpTarget = Math.min(root.effectiveDuration - 0.2,
                                            Math.max(mpv.position + 0.5, silEnd - 0.15))
                if (jumpTarget > mpv.position + 0.5) {
                    const jumpedSec = Math.round(jumpTarget - mpv.position)
                    root.lastSoftJumpWallMs = nowMs
                    root.silenceSkippingActive = false
                    if (Math.abs(mpv.speed - root.basePlaybackSpeed) > 0.02) {
                        mpv.setSpeed(root.basePlaybackSpeed)
                    }
                    mpv.seek(jumpTarget)
                    root.showOsd("⏩", qsTr("Skipped %1s of silence").arg(jumpedSec))
                    return
                }
            }
        }

        const boostSpeed = Math.max(root.basePlaybackSpeed, root.appSettings.silenceSkipSpeed)
        const targetSpeed = canSkip ? boostSpeed : root.basePlaybackSpeed
        root.silenceSkippingActive = canSkip && (boostSpeed > root.basePlaybackSpeed + 0.05)
        if (Math.abs(mpv.speed - targetSpeed) > 0.02) {
            mpv.setSpeed(targetSpeed)
        }
    }

    function setSilenceSkipSpeedPreset(val) {
        root.appSettings.silenceSkipSpeed = val
        if (!root.appSettings.smartSilenceSkip) {
            root.appSettings.smartSilenceSkip = true
        }
        root.applyEffectivePlaybackSpeed()
        root.showOsd("⏩", qsTr("Silence skip speed: %1x").arg(root.appSettings.silenceSkipSpeed.toFixed(1)))
        root.wakeHud()
    }

    function cycleSilenceSkipSpeed() {
        const presets = [2.0, 2.5, 3.0, 4.0]
        let next = presets[0]
        for (let i = 0; i < presets.length; i++) {
            if (root.appSettings.silenceSkipSpeed < presets[i] - 0.05) {
                next = presets[i]
                break
            }
        }
        root.setSilenceSkipSpeedPreset(next)
    }

    function toggleSmartSilenceSkip() {
        const next = !root.appSettings.smartSilenceSkip
        root.appSettings.smartSilenceSkip = next
        if (next && root.mediaReady && root.silenceSkipper
            && !root.silenceSkipper.ready && !root.silenceSkipper.analyzing) {
            root.silenceSkipper.analyzeAudioIfNeeded(root.timelineEngine)
        }
        root.applyEffectivePlaybackSpeed()
        if (next) {
            if (root.silenceSkipper && root.silenceSkipper.analyzing) {
                root.showOsd("⏩", qsTr("Smart silence skip: Analyzing audio..."))
            } else {
                root.showOsd("⏩", qsTr("Smart silence skip: On (%1x)")
                                     .arg(root.appSettings.silenceSkipSpeed.toFixed(1)))
            }
        } else {
            root.showOsd("⏩", qsTr("Smart silence skip: Off"))
        }
        root.wakeHud()
    }

    function setSpeed(val) {
        if (!root.mediaReady) {
            return
        }
        const clamped = Math.max(0.5, Math.min(3.0, Math.round(Number(val) * 20) / 20))
        root.basePlaybackSpeed = clamped
        root.applyEffectivePlaybackSpeed()
        root.showOsd("⚡", qsTr("Speed: %1x").arg(root.basePlaybackSpeed.toFixed(2).replace(/\.00$/, ".0")))
        root.wakeHud()
    }

    function stepSpeed(delta) {
        if (!root.mediaReady) {
            return
        }
        const next = Math.max(0.5, Math.min(3.0, Math.round((root.basePlaybackSpeed + delta) * 20) / 20))
        root.setSpeed(next)
    }

    function cycleSpeed() {
        const presets = [1.0, 1.25, 1.5, 1.75, 2.0]
        for (let i = 0; i < presets.length; i++) {
            if (root.basePlaybackSpeed < presets[i] - 0.05) {
                root.setSpeed(presets[i])
                return
            }
        }
        root.setSpeed(1.0)
    }

    function addQuickBookmark() {
        if (!root.mediaReady || root.timelineEngine.archivePath === "") {
            return
        }
        const wb = root.timelineEngine.whiteboardEngine
        let label = qsTr("Bookmark")
        if (wb.hasContent) {
            if (wb.currentContentIsPdf) {
                label = wb.currentContentIsPowerPoint
                        ? qsTr("Slide %1").arg(wb.currentPdfPage)
                        : qsTr("PDF Page %1").arg(wb.currentPdfPage)
            } else {
                label = qsTr("Board %1").arg(wb.currentWbPage)
            }
        }
        const beforeCount = root.currentBookmarks.length
        root.currentBookmarks = root.appSettings.addBookmark(root.timelineEngine.archivePath, mpv.position, label)
        if (root.currentBookmarks.length === beforeCount) {
            root.showOsd("★", qsTr("A bookmark already exists here"))
        } else {
            root.showOsd("★", qsTr("Bookmark saved (%1)").arg(root.formatTime(mpv.position)))
        }
        root.wakeHud()
    }

    function removeBookmarkAt(index) {
        if (root.timelineEngine.archivePath === "") {
            return
        }
        root.currentBookmarks = root.appSettings.removeBookmark(root.timelineEngine.archivePath, index)
        root.showOsd("✕", qsTr("Bookmark removed"))
    }

    function openAdjacentSession(delta) {
        const nextPath = root.libraryModel.adjacentSessionPath(delta)
        if (nextPath !== "") {
            root.saveCurrentProgress()
            root.openSessionRequested(nextPath)
        }
    }

    function formatTime(sec) {
        const total = Math.max(0, Math.floor(sec))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (n) => n < 10 ? "0" + n : "" + n
        return h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
    }

    onFullscreenModeChanged: {
        root.wakeHud()
    }

    Component.onDestruction: {
        root.saveCurrentProgress()
    }

    // Periodic auto-save of resume position every 5s while playing
    Timer {
        id: resumeSaveTimer
        interval: 5000
        repeat: true
        running: root.timelineEngine.loaded && mpv.playing
        onTriggered: root.saveCurrentProgress()
    }

    // Fullscreen HUD auto-hide timer (inspired by KDE Haruna's hideFooterTimer)
    Timer {
        id: hudHideTimer
        interval: 2500
        repeat: false
        onTriggered: {
            if (root.fullscreenMode && mpv.playing && !root.hudHovered && !seekSlider.pressed) {
                root.hudVisible = false
            }
        }
    }

    Connections {
        target: root.timelineEngine.whiteboardEngine
        function onCurrentPdfPageChanged() {
            const wb = root.timelineEngine.whiteboardEngine
            if (!root.mediaReady || !wb.currentContentIsPdf || !root.announcer) {
                return
            }
            const key = "pdf:" + wb.currentCtId + ":" + wb.currentPdfPage
            if (key === root.lastAnnouncedSlideKey) {
                return
            }
            root.lastAnnouncedSlideKey = key
            const pageLabel = wb.currentContentIsPowerPoint
                              ? qsTr("Slide %1").arg(wb.currentPdfPage)
                              : qsTr("PDF page %1").arg(wb.currentPdfPage)
            const msg = wb.currentSlideTitle !== "" ? (pageLabel + ": " + wb.currentSlideTitle) : pageLabel
            root.announcer.announcePolite(msg)
        }
        function onCurrentWbPageChanged() {
            const wb = root.timelineEngine.whiteboardEngine
            if (!root.mediaReady || wb.currentContentIsPdf || !wb.hasContent || !root.announcer) {
                return
            }
            const key = "wb:" + wb.currentCtId + ":" + wb.currentWbPage
            if (key === root.lastAnnouncedSlideKey) {
                return
            }
            root.lastAnnouncedSlideKey = key
            root.announcer.announcePolite(qsTr("Whiteboard page %1").arg(wb.currentWbPage))
        }
    }

    Connections {
        target: root.appSettings
        function onDefaultPlaybackSpeedChanged() {
            root.basePlaybackSpeed = root.appSettings.defaultPlaybackSpeed
            if (root.timelineEngine.loaded) {
                root.applyEffectivePlaybackSpeed()
            }
        }
        function onSmartSilenceSkipChanged() {
            if (root.appSettings.smartSilenceSkip && root.mediaReady && root.silenceSkipper
                && !root.silenceSkipper.ready && !root.silenceSkipper.analyzing) {
                root.silenceSkipper.analyzeAudioIfNeeded(root.timelineEngine)
            }
            root.applyEffectivePlaybackSpeed()
        }
        function onSilenceSkipSpeedChanged() {
            root.applyEffectivePlaybackSpeed()
        }
        function onSilenceSoftJumpChanged() {
            root.applyEffectivePlaybackSpeed()
        }
        function onDefaultFollowPdfZoomChanged() {
            root.followPdfZoom = root.appSettings.defaultFollowPdfZoom
        }
        function onDefaultDarkBoardChanged() {
            root.darkBoard = root.appSettings.defaultDarkBoard
        }
        function onDefaultVoiceEnhanceModeChanged() {
            mpv.voiceEnhanceMode = root.appSettings.defaultVoiceEnhanceMode
        }
    }

    Connections {
        target: root.silenceSkipper
        enabled: root.silenceSkipper !== null
        function onStateChanged() {
            root.applyEffectivePlaybackSpeed()
        }
    }

    Item {
        anchors.fill: parent

        // Main stage area (expands full height in fullscreen mode; stops above control bar in windowed mode)
        Rectangle {
            id: stageContainer
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: root.fullscreenMode ? parent.bottom : controlBar.top
            color: "#0b0e14"

            MpvItem {
                id: mpv
                anchors.fill: parent
                visible: root.timelineEngine.loaded && mpv.videoActive
                deepFilterLadspaPath: root.deepFilterManager ? root.deepFilterManager.ladspaPluginPath : ""
                deepFilterEnabled: root.appSettings.deepFilterEnabled
                                   && (root.deepFilterManager ? root.deepFilterManager.ladspaInstalled : false)

                onPositionChanged: {
                    root.timelineEngine.chatModel.updatePlaybackRecordingTime(position)
                    root.timelineEngine.whiteboardEngine.updatePosition(position)
                    if (root.transcriptModel) {
                        root.transcriptModel.updatePosition(position)
                    }
                    if (webcamLoader.item) {
                        webcamLoader.item.syncClock(position, mpv.playing, mpv.speed, false)
                    }
                    root.applyEffectivePlaybackSpeed()
                }

                onPlayingChanged: {
                    root.applyEffectivePlaybackSpeed()
                    if (webcamLoader.item) {
                        webcamLoader.item.syncClock(mpv.position, playing, mpv.speed, false)
                    }
                    if (!playing) {
                        root.saveCurrentProgress()
                        root.hudVisible = true
                        hudHideTimer.stop()
                    } else if (root.fullscreenMode) {
                        hudHideTimer.restart()
                    }
                }

                onSpeedChanged: {
                    if (webcamLoader.item) {
                        webcamLoader.item.syncClock(mpv.position, mpv.playing, speed, false)
                    }
                }
            }

            // Live Whiteboard + PDF Stage
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                visible: root.timelineEngine.loaded && !mpv.videoActive && root.timelineEngine.whiteboardEngine.hasContent

                // Stage top bar (hidden in fullscreen cinema mode for maximum canvas)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 46
                    color: "#111622"
                    visible: !root.fullscreenMode

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: 8

                        Rectangle {
                            radius: 7
                            color: root.timelineEngine.whiteboardEngine.currentContentIsPdf ? "#172554" : "#2e1065"
                            border.width: 1
                            border.color: root.timelineEngine.whiteboardEngine.currentContentIsPdf ? "#1d4ed8" : "#7c3aed"
                            Layout.maximumWidth: 260
                            implicitWidth: Math.min(260, contentBadgeRow.implicitWidth + 16)
                            implicitHeight: 28

                            RowLayout {
                                id: contentBadgeRow
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                spacing: 6

                                Label {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: 170
                                    text: root.timelineEngine.whiteboardEngine.currentContentName
                                    color: "#f8fafc"
                                    font.pixelSize: 12
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    text: root.timelineEngine.whiteboardEngine.currentContentIsPdf
                                          ? (root.timelineEngine.whiteboardEngine.currentContentIsPowerPoint
                                             ? qsTr("• Slide %1").arg(root.timelineEngine.whiteboardEngine.currentPdfPage)
                                             : qsTr("• Page %1").arg(root.timelineEngine.whiteboardEngine.currentPdfPage))
                                          : qsTr("• Page %1").arg(root.timelineEngine.whiteboardEngine.currentWbPage)
                                    color: "#cbd5e1"
                                    font.pixelSize: 12
                                }
                            }
                        }

                        Label {
                            text: qsTr("%1 whiteboard strokes").arg(root.timelineEngine.whiteboardEngine.activeShapeCount)
                            color: "#94a3b8"
                            font.pixelSize: 12
                        }

                        Label {
                            Layout.fillWidth: true
                            text: {
                                const wb = root.timelineEngine.whiteboardEngine
                                if (wb.pdfLoading) {
                                    return wb.pdfStatusMessage
                                }
                                if (wb.pdfLoaded && wb.currentContentIsPowerPoint && wb.currentSlideTitle !== "") {
                                    return wb.currentSlideTitle
                                }
                                if (wb.pdfStatusMessage !== "") {
                                    return wb.pdfStatusMessage
                                }
                                if (wb.currentContentIsPdf && !wb.pdfLoaded) {
                                    if (wb.currentContentIsPowerPoint) {
                                        return wb.currentSlideTitle !== ""
                                               ? qsTr("%1 • Load .pptx or exported PDF to view slides").arg(wb.currentSlideTitle)
                                               : qsTr("Adobe Connect does not bundle PowerPoint files in the ZIP; load the .pptx or exported PDF")
                                    }
                                    return qsTr("Adobe Connect does not bundle PDFs in the ZIP; load the file if you have it")
                                }
                                return ""
                            }
                            color: root.timelineEngine.whiteboardEngine.pdfLoading
                                   ? "#60a5fa"
                                   : (root.timelineEngine.whiteboardEngine.pdfLoaded ? "#4ade80" : "#94a3b8")
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }

                        AppButton {
                            compact: true
                            primary: root.timelineEngine.whiteboardEngine.expectedPdfName !== "" && !root.timelineEngine.whiteboardEngine.pdfLoaded
                            visible: root.timelineEngine.whiteboardEngine.expectedPdfName !== ""
                            enabled: !root.timelineEngine.whiteboardEngine.pdfLoading
                            text: {
                                const wb = root.timelineEngine.whiteboardEngine
                                const isPpt = wb.expectedPdfIsPowerPoint
                                if (wb.pdfLoading) {
                                    return isPpt ? qsTr("Loading slides...") : qsTr("Loading PDF...")
                                }
                                if (wb.pdfLoaded) {
                                    return isPpt ? qsTr("Change Slides") : qsTr("Change PDF")
                                }
                                return isPpt ? qsTr("Load Slides") : qsTr("Load PDF")
                            }
                            ToolTip.visible: hovered && root.timelineEngine.whiteboardEngine.expectedPdfName !== ""
                            ToolTip.text: root.timelineEngine.whiteboardEngine.expectedPdfName
                            onClicked: root.openPdfRequested()
                        }

                        AppButton {
                            compact: true
                            visible: root.timelineEngine.whiteboardEngine.pdfLoaded && root.timelineEngine.whiteboardEngine.currentContentIsPdf
                            active: root.followPdfZoom
                            text: root.followPdfZoom ? qsTr("Full Page View") : qsTr("Instructor Zoom")
                            onClicked: root.followPdfZoom = !root.followPdfZoom
                        }

                        AppButton {
                            compact: true
                            visible: !root.timelineEngine.whiteboardEngine.pdfLoaded || !root.timelineEngine.whiteboardEngine.currentContentIsPdf
                            active: root.darkBoard
                            text: root.darkBoard ? qsTr("Light Board") : qsTr("Dark Board")
                            onClicked: root.darkBoard = !root.darkBoard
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

                // Vector Whiteboard + PDF Canvas + Non-Blocking PDF Loading Overlay
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    WhiteboardCanvas {
                        id: wbCanvas
                        anchors.fill: parent
                        engine: root.timelineEngine.whiteboardEngine
                        followPdfZoom: root.followPdfZoom
                        darkBoard: root.darkBoard
                    }

                    // Non-blocking PDF conversion loading overlay (Loader-gated so SpinnerRing Canvas only exists while loading)
                    Loader {
                        anchors.fill: parent
                        z: 10
                        active: root.timelineEngine.whiteboardEngine.pdfLoading
                        sourceComponent: Component {
                            Rectangle {
                                color: "#cc0b0e14"

                                Rectangle {
                                    anchors.centerIn: parent
                                    width: Math.min(parent.width - 48, 380)
                                    implicitHeight: pdfLoadCol.implicitHeight + 40
                                    radius: 14
                                    color: "#111622"
                                    border.width: 1
                                    border.color: "#2563eb"

                                    ColumnLayout {
                                        id: pdfLoadCol
                                        anchors.centerIn: parent
                                        width: parent.width - 40
                                        spacing: 14

                                        SpinnerRing {
                                            Layout.alignment: Qt.AlignHCenter
                                            ringSize: 42
                                            accentColor: "#3b82f6"
                                        }

                                        Label {
                                            Layout.alignment: Qt.AlignHCenter
                                            text: qsTr("Preparing PDF pages")
                                            font.pixelSize: 15
                                            font.bold: true
                                            color: "#f8fafc"
                                        }

                                        Label {
                                            Layout.alignment: Qt.AlignHCenter
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignHCenter
                                            wrapMode: Text.Wrap
                                            text: root.timelineEngine.whiteboardEngine.pdfStatusMessage
                                            font.pixelSize: 12
                                            color: "#94a3b8"
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Quick-jump bar (Bookmarks + Sections + Audio Tracks; hidden in fullscreen)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    color: "#0e131d"
                    visible: !root.fullscreenMode
                             && (root.currentBookmarks.length > 0
                                 || root.timelineEngine.whiteboardEngine.contentSections.length > 0
                                 || root.timelineEngine.audioTimelineMarkers.length > 0)

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: 1
                        color: "#1e2636"
                    }

                    Flickable {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        contentWidth: jumpRow.implicitWidth
                        contentHeight: height
                        clip: true
                        flickableDirection: Flickable.HorizontalFlick

                        Row {
                            id: jumpRow
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Quick jump:")
                                color: "#64748b"
                                font.pixelSize: 11
                            }

                            // User Bookmarks (amber chips with quick delete)
                            Repeater {
                                model: root.currentBookmarks

                                Rectangle {
                                    id: bmChip
                                    required property var modelData
                                    required property int index
                                    readonly property bool consumesSpaceKey: true
                                    anchors.verticalCenter: parent.verticalCenter
                                    activeFocusOnTab: true
                                    radius: 6
                                    height: 28
                                    width: bmRow.implicitWidth + 14
                                    color: bmArea.containsMouse ? "#451a03" : "#291808"
                                    border.width: bmChip.activeFocus ? 2 : 1
                                    border.color: bmChip.activeFocus ? "#93c5fd" : "#d97706"

                                    Accessible.role: Accessible.Button
                                    Accessible.name: qsTr("Bookmark: %1 at %2").arg(bmChip.modelData.label).arg(root.formatTime(bmChip.modelData.timeSec))
                                    Accessible.description: qsTr("Press Enter to jump, Delete to remove")
                                    Accessible.focusable: true
                                    Accessible.focused: bmChip.activeFocus

                                    Keys.onReturnPressed: (event) => {
                                        root.seekToSeconds(bmChip.modelData.timeSec)
                                        event.accepted = true
                                    }
                                    Keys.onEnterPressed: (event) => {
                                        root.seekToSeconds(bmChip.modelData.timeSec)
                                        event.accepted = true
                                    }
                                    Keys.onSpacePressed: (event) => {
                                        root.seekToSeconds(bmChip.modelData.timeSec)
                                        event.accepted = true
                                    }
                                    Keys.onDeletePressed: (event) => {
                                        root.removeBookmarkAt(bmChip.index)
                                        event.accepted = true
                                    }

                                    Row {
                                        id: bmRow
                                        anchors.centerIn: parent
                                        spacing: 6

                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "★ " + bmChip.modelData.label + " (" + root.formatTime(bmChip.modelData.timeSec) + ")"
                                            color: "#fcd34d"
                                            font.pixelSize: 11
                                            font.bold: true
                                            Accessible.ignored: true
                                        }

                                        Text {
                                            id: bmDelBtn
                                            readonly property bool consumesSpaceKey: true
                                            anchors.verticalCenter: parent.verticalCenter
                                            activeFocusOnTab: true
                                            text: "✕"
                                            color: (bmDelArea.containsMouse || bmDelBtn.activeFocus) ? "#f87171" : "#b45309"
                                            font.pixelSize: 11
                                            font.bold: true

                                            Accessible.role: Accessible.Button
                                            Accessible.name: qsTr("Remove bookmark %1").arg(bmChip.modelData.label)
                                            Accessible.focusable: true
                                            Accessible.focused: bmDelBtn.activeFocus

                                            Keys.onReturnPressed: (event) => {
                                                root.removeBookmarkAt(bmChip.index)
                                                event.accepted = true
                                            }
                                            Keys.onSpacePressed: (event) => {
                                                root.removeBookmarkAt(bmChip.index)
                                                event.accepted = true
                                            }

                                            MouseArea {
                                                id: bmDelArea
                                                anchors.fill: parent
                                                anchors.margins: -4
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                z: 2
                                                onClicked: root.removeBookmarkAt(bmChip.index)
                                            }
                                        }
                                    }

                                    MouseArea {
                                        id: bmArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.seekToSeconds(bmChip.modelData.timeSec)
                                    }
                                }
                            }

                            Repeater {
                                model: root.timelineEngine.whiteboardEngine.contentSections

                                AppButton {
                                    required property var modelData
                                    anchors.verticalCenter: parent.verticalCenter
                                    compact: true
                                    active: root.timelineEngine.whiteboardEngine.currentCtId === modelData.ctId
                                    text: modelData.label + " (" + root.formatTime(modelData.timeSec) + ")"
                                    onClicked: root.seekToSeconds(modelData.timeSec)
                                }
                            }

                            Repeater {
                                model: root.timelineEngine.audioTimelineMarkers

                                AppButton {
                                    required property var modelData
                                    anchors.verticalCenter: parent.verticalCenter
                                    compact: true
                                    text: "🎙 " + modelData.name + " (" + root.formatTime(modelData.startSec) + ")"
                                    onClicked: root.seekToSeconds(modelData.startSec)
                                }
                            }
                        }
                    }
                }
            }

            // Stage gesture overlay: mouse move wakes fullscreen HUD; double-click toggles fullscreen
            MouseArea {
                anchors.fill: parent
                anchors.topMargin: (!root.fullscreenMode && root.timelineEngine.loaded && !mpv.videoActive && root.timelineEngine.whiteboardEngine.hasContent) ? 46 : 0
                anchors.bottomMargin: (!root.fullscreenMode && root.timelineEngine.loaded && !mpv.videoActive && root.timelineEngine.whiteboardEngine.hasContent) ? 40 : 0
                visible: root.mediaReady
                hoverEnabled: true
                acceptedButtons: Qt.LeftButton
                z: 5

                onPositionChanged: {
                    if (root.fullscreenMode) {
                        root.wakeHud()
                    }
                }
                onDoubleClicked: {
                    root.toggleFullscreenRequested()
                }
            }

            // Floating OSD Pill (Haruna-inspired)
            PlayerOsd {
                id: osdPill
                anchors.horizontalCenter: parent.horizontalCenter
                y: root.fullscreenMode ? 24 : 58
            }

            // Live Speech Subtitle Overlay (works on screenshare, whiteboard, PDF, and PPT)
            Rectangle {
                id: speechSubtitlePill
                visible: root.mediaReady
                         && root.appSettings.showSpeechSubtitles
                         && root.transcriptModel !== null
                         && root.transcriptModel.activeSubtitleText !== ""
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: root.fullscreenMode ? 132 : 48
                width: Math.max(0, Math.min((parent ? parent.width : 0) - 48, speechSubLabel.implicitWidth + 32))
                height: speechSubLabel.implicitHeight + 16
                radius: 10
                color: "#d9090d16"
                border.width: 1
                border.color: "#334155"
                z: 18

                Label {
                    id: speechSubLabel
                    anchors.centerIn: parent
                    width: Math.max(0, Math.min((speechSubtitlePill.parent ? speechSubtitlePill.parent.width : 0) - 80, implicitWidth))
                    text: root.transcriptModel ? root.transcriptModel.activeSubtitleText : ""
                    textFormat: Text.PlainText
                    color: "#f8fafc"
                    font.pixelSize: 15
                    font.weight: Font.Medium
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    lineHeight: 1.35
                }
            }

            // Lazy Instructor Webcam Stage / Picture-in-Picture Overlay (zero overhead when absent)
            Loader {
                id: webcamLoader
                anchors.fill: parent
                active: root.webcamAvailable
                z: item ? item.z : 0
                sourceComponent: Component {
                    WebcamStageOverlay {
                        timelineEngine: root.timelineEngine
                        webcamVisible: root.webcamVisible
                        expanded: root.webcamExpanded
                        hasPrimaryStageContent: root.hasPrimaryStageContent
                        fullscreenMode: root.fullscreenMode
                        masterPosition: mpv.position
                        masterPlaying: mpv.playing
                        masterSpeed: mpv.speed
                        onToggleExpandRequested: root.toggleWebcamExpanded()
                        onHideRequested: root.toggleWebcam()
                    }
                }
            }

            // Loader-gated Stage Overlays (Empty State, Audio-Only Fallback, ZIP Loading)
            PlayerOverlays {
                anchors.fill: parent
                timelineEngine: root.timelineEngine
                videoActive: mpv.videoActive || root.webcamInMainStage
                activeTracksText: mpv.activeTracksText
                onOpenZipRequested: root.openZipRequested()
            }
        }

        // Bottom control bar (docked in windowed mode; floating auto-hide HUD in fullscreen mode)
        Rectangle {
            id: controlBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 118
            z: 25
            color: root.fullscreenMode ? "#e6111622" : "#111622"
            opacity: (!root.fullscreenMode || root.hudVisible) ? 1.0 : 0.0
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
            }

            // HoverHandler stays hovered even when pointer is over child buttons/sliders
            HoverHandler {
                id: controlBarHover
                onHoveredChanged: {
                    root.hudHovered = hovered
                    if (hovered) {
                        hudHideTimer.stop()
                    } else if (root.fullscreenMode && mpv.playing && !seekSlider.pressed) {
                        hudHideTimer.restart()
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: "#1e2636"
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: root.ultraCompactControls ? 10 : 16
                anchors.rightMargin: root.ultraCompactControls ? 10 : 16
                anchors.topMargin: 8
                anchors.bottomMargin: 10
                spacing: 5

                // Multi-track visual map (strictly LTR)
                Item {
                    id: trackMap
                    Layout.fillWidth: true
                    Layout.preferredHeight: 10
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    visible: root.timelineEngine.loaded
                    Accessible.ignored: true

                    Rectangle {
                        anchors.fill: parent
                        radius: 4
                        color: "#0b0e14"
                        border.width: 1
                        border.color: "#1e2636"
                    }

                    Repeater {
                        model: root.timelineEngine.audioTimelineMarkers

                        Rectangle {
                            required property var modelData
                            x: modelData.startRatio * trackMap.width
                            width: Math.max(5, modelData.widthRatio * trackMap.width)
                            y: 2
                            height: 6
                            radius: 3
                            color: "#22c55e"
                            opacity: 0.65
                        }
                    }

                    Repeater {
                        model: root.timelineEngine.videoTimelineMarkers

                        Rectangle {
                            required property var modelData
                            x: modelData.startRatio * trackMap.width
                            width: Math.max(5, modelData.widthRatio * trackMap.width)
                            y: 3
                            height: 4
                            radius: 2
                            color: "#3b82f6"
                        }
                    }
                }

                // Scrubber row (strictly LTR)
                RowLayout {
                    Layout.fillWidth: true
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    spacing: 12

                    Label {
                        text: root.formatTime(root.positionSec)
                        color: "#e2e8f0"
                        font.family: "monospace"
                        font.pixelSize: 12
                    }

                    TimelineSlider {
                        id: seekSlider
                        Layout.fillWidth: true
                        from: 0
                        to: root.effectiveDuration
                        enabled: root.mediaReady
                        keyboardStepSeconds: root.appSettings.seekStepSeconds
                        sectionMarkers: root.timelineEngine.whiteboardEngine.contentSections
                        bookmarkMarkers: root.currentBookmarks

                        onScrubStarted: {
                            root.preScrubPlaying = mpv.playing
                            if (mpv.playing) {
                                mpv.pause()
                            }
                            hudHideTimer.stop()
                        }
                        onMoved: mpv.seek(value)
                        onScrubFinished: (targetValue) => {
                            root.manualSeekHoldUntilMs = Date.now() + 2500
                            mpv.seek(targetValue)
                            if (root.preScrubPlaying) {
                                mpv.play()
                            }
                            root.wakeHud()
                        }
                        onWheelSeek: (dir) => {
                            root.seekRelative(dir * root.appSettings.seekStepSeconds)
                        }

                        Binding {
                            target: seekSlider
                            property: "value"
                            value: mpv.position
                            when: !seekSlider.pressed
                        }
                    }

                    // Clickable duration / remaining time label (inspired by KDE Haruna Footer.qml)
                    Label {
                        id: durationToggleLbl
                        readonly property bool consumesSpaceKey: true
                        activeFocusOnTab: true
                        text: root.showRemainingTime
                              ? ("-" + root.formatTime(Math.max(0, seekSlider.to - root.positionSec)))
                              : root.formatTime(seekSlider.to)
                        color: durationToggleLbl.activeFocus ? "#93c5fd" : "#94a3b8"
                        font.family: "monospace"
                        font.pixelSize: 12

                        Accessible.role: Accessible.Button
                        Accessible.name: root.showRemainingTime
                                         ? qsTr("Remaining time: %1").arg(root.formatTime(Math.max(0, seekSlider.to - root.positionSec)))
                                         : qsTr("Total duration: %1").arg(root.formatTime(seekSlider.to))
                        Accessible.description: qsTr("Toggle between remaining time and total duration")
                        Accessible.focusable: true
                        Accessible.focused: durationToggleLbl.activeFocus

                        Keys.onSpacePressed: (event) => {
                            root.showRemainingTime = !root.showRemainingTime
                            event.accepted = true
                        }
                        Keys.onReturnPressed: (event) => {
                            root.showRemainingTime = !root.showRemainingTime
                            event.accepted = true
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.showRemainingTime = !root.showRemainingTime
                        }
                    }
                }

                // Transport, volume, voice boost, bookmarks, speed & fullscreen controls
                RowLayout {
                    Layout.fillWidth: true
                    spacing: root.ultraCompactControls ? 4 : 6

                    AppButton {
                        compact: true
                        visible: root.width >= 480
                        text: "⏮"
                        Accessible.name: qsTr("Previous session in library")
                        enabled: root.libraryModel.hasPreviousSession
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Previous session in library")
                        onClicked: root.openAdjacentSession(-1)
                    }

                    AppButton {
                        id: playPauseBtn
                        primary: true
                        compact: true
                        text: root.ultraCompactControls
                              ? (mpv.playing ? "⏸" : "▶")
                              : (mpv.playing ? qsTr("⏸ Pause") : qsTr("▶ Play"))
                        Accessible.name: mpv.playing ? qsTr("Pause") : qsTr("Play")
                        Accessible.description: mpv.playing ? qsTr("Pause (Space)") : qsTr("Play (Space)")
                        ToolTip.visible: hovered && root.ultraCompactControls
                        ToolTip.text: mpv.playing ? qsTr("Pause (Space)") : qsTr("Play (Space)")
                        enabled: root.mediaReady
                        onClicked: root.togglePlayPause()
                    }

                    AppButton {
                        compact: true
                        visible: root.width >= 480
                        text: "⏭"
                        Accessible.name: qsTr("Next session in library")
                        enabled: root.libraryModel.hasNextSession
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Next session in library")
                        onClicked: root.openAdjacentSession(1)
                    }

                    AppButton {
                        compact: true
                        text: "\u2066-" + root.appSettings.seekStepSeconds + "s\u2069"
                        Accessible.name: qsTr("Back %1 seconds").arg(root.appSettings.seekStepSeconds)
                        enabled: root.mediaReady
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Back %1s").arg(root.appSettings.seekStepSeconds)
                        onClicked: root.seekRelative(-root.appSettings.seekStepSeconds)
                    }

                    AppButton {
                        compact: true
                        text: "\u2066+" + root.appSettings.seekStepSeconds + "s\u2069"
                        Accessible.name: qsTr("Forward %1 seconds").arg(root.appSettings.seekStepSeconds)
                        enabled: root.mediaReady
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Forward %1s").arg(root.appSettings.seekStepSeconds)
                        onClicked: root.seekRelative(root.appSettings.seekStepSeconds)
                    }

                    // Compact Volume Group (strictly LTR)
                    RowLayout {
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: false
                        spacing: 4

                        AppButton {
                            compact: true
                            text: (mpv.muted || mpv.volume <= 0) ? "🔇" : (mpv.volume < 55 ? "🔉" : "🔊")
                            Accessible.name: mpv.muted ? qsTr("Unmute") : qsTr("Mute")
                            Accessible.description: mpv.muted
                                                    ? qsTr("Unmute (M)")
                                                    : qsTr("Volume: %1 percent").arg(Math.round(mpv.volume))
                            Accessible.checkable: true
                            Accessible.checked: mpv.muted
                            ToolTip.visible: hovered
                            ToolTip.text: mpv.muted
                                          ? qsTr("Unmute (M)")
                                          : qsTr("Volume: %1% — click to mute, scroll to adjust").arg(Math.round(mpv.volume))
                            onClicked: root.toggleMute()

                            WheelHandler {
                                onWheel: (event) => {
                                    const delta = event.angleDelta.y > 0 ? 5 : -5
                                    if (mpv.muted && delta > 0) {
                                        mpv.muted = false
                                    }
                                    mpv.volume = Math.max(0, Math.min(200, mpv.volume + delta))
                                    root.showOsd(mpv.volume <= 0 ? "🔇" : "🔊",
                                                 qsTr("Volume: %1%").arg(Math.round(mpv.volume)))
                                    event.accepted = true
                                }
                            }
                        }

                        VolumeSlider {
                            id: volSlider
                            visible: !root.ultraCompactControls
                            Layout.preferredWidth: 74
                            boosted: mpv.volume > 100
                            onMoved: {
                                if (mpv.muted && value > 0) {
                                    mpv.muted = false
                                }
                                mpv.volume = value
                            }

                            Binding {
                                target: volSlider
                                property: "value"
                                value: mpv.muted ? 0 : mpv.volume
                                when: !volSlider.pressed
                            }
                        }

                        Label {
                            visible: !root.compactControls
                            text: mpv.muted ? "0%" : (Math.round(mpv.volume) + "%")
                            color: mpv.volume > 100 ? "#fbbf24" : "#94a3b8"
                            font.family: "monospace"
                            font.pixelSize: 11
                            Layout.preferredWidth: 34
                        }
                    }

                    // Voice Enhance 3-Mode Toggle (Off -> Clear -> Studio)
                    AppButton {
                        compact: true
                        active: mpv.voiceEnhanceMode > 0
                        text: root.compactControls
                              ? (mpv.voiceEnhanceMode === 2 ? "🎙✨" : "🎙")
                              : (mpv.voiceEnhanceMode === 0
                                 ? qsTr("🎙 Voice Boost")
                                 : (mpv.voiceEnhanceMode === 1 ? qsTr("🎙 Clear") : qsTr("🎙 Studio")))
                        Accessible.name: qsTr("Voice enhancement: %1").arg(root.appSettings.voiceEnhanceModeLabel(mpv.voiceEnhanceMode))
                        Accessible.description: qsTr("Cycle voice enhancement (V): Off → Clear → Studio — current: %1")
                                                    .arg(root.appSettings.voiceEnhanceModeLabel(mpv.voiceEnhanceMode))
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Cycle voice enhancement (V): Off → Clear → Studio — current: %1")
                                          .arg(root.appSettings.voiceEnhanceModeLabel(mpv.voiceEnhanceMode))
                        onClicked: root.toggleVoiceBoost()
                    }

                    // Instructor Webcam Toggle (visible only when class has cameraVoip video tracks)
                    AppButton {
                        compact: true
                        visible: root.webcamAvailable
                        active: root.webcamVisible
                        text: root.compactControls ? "📷" : qsTr("📷 Webcam")
                        Accessible.name: root.webcamVisible ? qsTr("Hide instructor webcam") : qsTr("Show instructor webcam")
                        Accessible.checkable: true
                        Accessible.checked: root.webcamVisible
                        ToolTip.visible: hovered
                        ToolTip.text: root.webcamVisible ? qsTr("Hide instructor webcam") : qsTr("Show instructor webcam")
                        onClicked: root.toggleWebcam()
                    }

                    // Quick Bookmark Button
                    AppButton {
                        compact: true
                        enabled: root.mediaReady
                        text: root.compactControls ? "★" : qsTr("★ Bookmark")
                        Accessible.name: qsTr("Add bookmark")
                        Accessible.description: qsTr("Add bookmark at current time (B)")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Add bookmark at current time (B)")
                        onClicked: root.addQuickBookmark()
                    }

                    // Shareable Video/Audio Export Button
                    AppButton {
                        compact: true
                        visible: root.width >= 420
                        enabled: root.mediaReady
                        text: root.compactControls ? "🎬" : qsTr("🎬 Export")
                        Accessible.name: qsTr("Export video or audio")
                        Accessible.description: qsTr("Export shareable MP4 video or audio (Ctrl+E)")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Export shareable MP4 video or audio (Ctrl+E)")
                        onClicked: root.exportRequested()
                    }

                    Item { Layout.fillWidth: true }

                    // Smart Silence Skipper opt-in toggle (S) + right-click speed/soft-jump menu (Shift+S)
                    AppButton {
                        id: silenceSkipBtn
                        compact: true
                        visible: root.width >= 480 && root.silenceSkipper !== null
                        enabled: root.mediaReady
                        active: root.appSettings.smartSilenceSkip
                        text: root.silenceSkippingActive
                              ? ("\u2066⏩ " + mpv.speed.toFixed(1) + "x\u2069")
                              : ((root.appSettings.smartSilenceSkip && root.silenceSkipper && root.silenceSkipper.analyzing)
                                 ? "⏩ …"
                                 : (root.compactControls ? "⏩" : qsTr("⏩ Skip Silence")))
                        Accessible.name: root.appSettings.smartSilenceSkip
                                         ? qsTr("Disable smart silence skipping")
                                         : qsTr("Enable smart silence skipping")
                        Accessible.checkable: true
                        Accessible.checked: root.appSettings.smartSilenceSkip
                        ToolTip.visible: hovered && !silenceSkipMenu.visible
                        ToolTip.text: {
                            const hint = qsTr("Right-click or Shift+S for speed & soft jump")
                            if (!root.appSettings.smartSilenceSkip) {
                                return qsTr("Smart silence skip (S): Off — speed up long pauses to %1x (%2)")
                                       .arg(root.appSettings.silenceSkipSpeed.toFixed(1))
                                       .arg(hint)
                            }
                            if (root.silenceSkipper && root.silenceSkipper.analyzing) {
                                return qsTr("Smart silence skip (S): Analyzing audio pauses...")
                            }
                            if (root.silenceSkipper && root.silenceSkipper.ready && root.silenceSkipper.silenceCount > 0) {
                                return qsTr("Smart silence skip (S): On (%1x) — %2 of silence detected (%3)")
                                       .arg(root.appSettings.silenceSkipSpeed.toFixed(1))
                                       .arg(root.formatTime(root.silenceSkipper.totalSilenceSec))
                                       .arg(hint)
                            }
                            return qsTr("Smart silence skip (S): On (%1x) (%2)")
                                   .arg(root.appSettings.silenceSkipSpeed.toFixed(1))
                                   .arg(hint)
                        }
                        onClicked: root.toggleSmartSilenceSkip()

                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.RightButton
                            onClicked: silenceSkipMenu.open()
                        }

                        Menu {
                            id: silenceSkipMenu
                            y: -implicitHeight - 6
                            width: 240
                            padding: 6
                            background: Rectangle {
                                radius: 10
                                color: "#111622"
                                border.width: 1
                                border.color: "#283244"
                            }

                            DarkMenuItem {
                                text: (Math.abs(root.appSettings.silenceSkipSpeed - 2.0) < 0.05 ? "✓  " : "    ") + qsTr("Silence speed: 2.0x")
                                onTriggered: root.setSilenceSkipSpeedPreset(2.0)
                            }
                            DarkMenuItem {
                                text: (Math.abs(root.appSettings.silenceSkipSpeed - 2.5) < 0.05 ? "✓  " : "    ") + qsTr("Silence speed: 2.5x")
                                onTriggered: root.setSilenceSkipSpeedPreset(2.5)
                            }
                            DarkMenuItem {
                                text: (Math.abs(root.appSettings.silenceSkipSpeed - 3.0) < 0.05 ? "✓  " : "    ") + qsTr("Silence speed: 3.0x")
                                onTriggered: root.setSilenceSkipSpeedPreset(3.0)
                            }
                            DarkMenuItem {
                                text: (Math.abs(root.appSettings.silenceSkipSpeed - 4.0) < 0.05 ? "✓  " : "    ") + qsTr("Silence speed: 4.0x")
                                onTriggered: root.setSilenceSkipSpeedPreset(4.0)
                            }
                            MenuSeparator {
                                contentItem: Rectangle {
                                    implicitHeight: 1
                                    color: "#1e2636"
                                }
                            }
                            DarkMenuItem {
                                text: (root.appSettings.silenceSoftJump ? "✓  " : "    ") + qsTr("Soft jump (> 5 s)")
                                onTriggered: {
                                    root.appSettings.silenceSoftJump = !root.appSettings.silenceSoftJump
                                    if (root.appSettings.silenceSoftJump && !root.appSettings.smartSilenceSkip) {
                                        root.appSettings.smartSilenceSkip = true
                                    }
                                    root.showOsd("⏩", root.appSettings.silenceSoftJump
                                                      ? qsTr("Soft jump over long silences: On")
                                                      : qsTr("Soft jump over long silences: Off"))
                                }
                            }
                        }
                    }

                    // Speed step & presets
                    AppButton {
                        compact: true
                        visible: !root.ultraCompactControls
                        enabled: root.mediaReady && root.basePlaybackSpeed > 0.51
                        text: "−"
                        Accessible.name: qsTr("Decrease playback speed")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Decrease speed ([)")
                        onClicked: root.stepSpeed(-0.25)
                    }

                    AppButton {
                        visible: root.compactControls
                        compact: true
                        active: Math.abs(root.basePlaybackSpeed - 1.0) > 0.05
                        enabled: root.mediaReady
                        text: "\u2066" + root.basePlaybackSpeed.toFixed(2).replace(/\.00$/, ".0") + "x\u2069"
                        Accessible.name: qsTr("Playback speed %1x").arg(root.basePlaybackSpeed.toFixed(2).replace(/\.00$/, ".0"))
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Change playback speed")
                        onClicked: root.cycleSpeed()
                    }

                    Repeater {
                        model: root.compactControls ? [] : [1.0, 1.25, 1.5, 2.0]

                        AppButton {
                            required property double modelData
                            compact: true
                            text: modelData + "x"
                            Accessible.name: qsTr("Playback speed %1x").arg(modelData)
                            Accessible.checkable: true
                            Accessible.checked: Math.abs(root.basePlaybackSpeed - modelData) < 0.05
                            active: Math.abs(root.basePlaybackSpeed - modelData) < 0.05
                            enabled: root.mediaReady
                            onClicked: root.setSpeed(modelData)
                        }
                    }

                    AppButton {
                        compact: true
                        visible: !root.ultraCompactControls
                        enabled: root.mediaReady && root.basePlaybackSpeed < 2.99
                        text: "+"
                        Accessible.name: qsTr("Increase playback speed")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Increase speed (])")
                        onClicked: root.stepSpeed(0.25)
                    }

                    // Fullscreen Cinema Mode button
                    AppButton {
                        compact: true
                        active: root.fullscreenMode
                        text: root.fullscreenMode ? "⤡" : "⛶"
                        Accessible.name: root.fullscreenMode ? qsTr("Exit fullscreen") : qsTr("Enter fullscreen")
                        Accessible.checkable: true
                        Accessible.checked: root.fullscreenMode
                        ToolTip.visible: hovered
                        ToolTip.text: root.fullscreenMode ? qsTr("Exit fullscreen (F / Esc)") : qsTr("Cinema fullscreen mode (F)")
                        onClicked: root.toggleFullscreenRequested()
                    }
                }
            }
        }
    }
}
