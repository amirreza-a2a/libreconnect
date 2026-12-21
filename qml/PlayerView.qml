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
    required property LibraryModel libraryModel
    property bool fullscreenMode: false

    property var currentBookmarks: []
    property bool preScrubPlaying: false
    property bool hudHovered: false
    property bool hudVisible: true
    property bool showRemainingTime: false
    property bool followPdfZoom: root.appSettings.defaultFollowPdfZoom
    property bool darkBoard: root.appSettings.defaultDarkBoard

    readonly property bool mediaReady: root.timelineEngine.loaded && !root.timelineEngine.loading
    readonly property bool compactControls: root.width < 920
    readonly property bool ultraCompactControls: root.width < 640
    readonly property double effectiveDuration: Math.max(1.0, mpv.duration > 0 ? mpv.duration : root.timelineEngine.totalDuration)
    readonly property int positionSec: Math.floor(mpv.position)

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

    function loadTimeline() {
        mpv.loadFromTimeline(root.timelineEngine)
        mpv.setSpeed(root.appSettings.defaultPlaybackSpeed)
        mpv.voiceEnhanceMode = root.appSettings.defaultVoiceEnhanceMode
        root.followPdfZoom = root.appSettings.defaultFollowPdfZoom
        root.darkBoard = root.appSettings.defaultDarkBoard
        root.timelineEngine.whiteboardEngine.updatePosition(0.0)
        root.reloadBookmarks()

        const path = root.timelineEngine.archivePath
        if (path !== "") {
            const savedPos = root.appSettings.loadResumePosition(path)
            const dur = root.effectiveDuration
            if (savedPos >= 5.0 && savedPos < dur - 10.0) {
                mpv.seek(savedPos)
                root.showOsd("⏮", qsTr("Resumed from %1").arg(root.formatTime(savedPos)))
            }
        }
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
        const clamped = Math.max(0.0, Math.min(root.effectiveDuration, sec))
        mpv.seek(clamped)
        root.showOsd("⏱", root.formatTime(clamped))
        root.wakeHud()
    }

    function seekRelative(deltaSec) {
        if (!root.mediaReady) {
            return
        }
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

    function setSpeed(val) {
        if (!root.mediaReady) {
            return
        }
        mpv.setSpeed(val)
        root.showOsd("⚡", qsTr("Speed: %1x").arg(mpv.speed.toFixed(2).replace(/\.00$/, ".0")))
        root.wakeHud()
    }

    function stepSpeed(delta) {
        if (!root.mediaReady) {
            return
        }
        mpv.stepSpeed(delta)
        root.showOsd("⚡", qsTr("Speed: %1x").arg(mpv.speed.toFixed(2).replace(/\.00$/, ".0")))
        root.wakeHud()
    }

    function cycleSpeed() {
        const presets = [1.0, 1.25, 1.5, 1.75, 2.0]
        for (let i = 0; i < presets.length; i++) {
            if (mpv.speed < presets[i] - 0.05) {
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
                label = qsTr("PDF Page %1").arg(wb.currentPdfPage)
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
        target: root.appSettings
        function onDefaultPlaybackSpeedChanged() {
            if (root.timelineEngine.loaded) {
                mpv.setSpeed(root.appSettings.defaultPlaybackSpeed)
            }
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
                }

                onPlayingChanged: {
                    if (!playing) {
                        root.saveCurrentProgress()
                        root.hudVisible = true
                        hudHideTimer.stop()
                    } else if (root.fullscreenMode) {
                        hudHideTimer.restart()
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
                            implicitWidth: contentBadgeRow.implicitWidth + 16
                            implicitHeight: 28

                            RowLayout {
                                id: contentBadgeRow
                                anchors.centerIn: parent
                                spacing: 6

                                Label {
                                    text: root.timelineEngine.whiteboardEngine.currentContentName
                                    color: "#f8fafc"
                                    font.pixelSize: 12
                                    font.bold: true
                                }

                                Label {
                                    text: root.timelineEngine.whiteboardEngine.currentContentIsPdf
                                          ? qsTr("• Page %1").arg(root.timelineEngine.whiteboardEngine.currentPdfPage)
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
                            text: root.timelineEngine.whiteboardEngine.pdfStatusMessage !== ""
                                  ? root.timelineEngine.whiteboardEngine.pdfStatusMessage
                                  : (root.timelineEngine.whiteboardEngine.currentContentIsPdf && !root.timelineEngine.whiteboardEngine.pdfLoaded
                                     ? qsTr("Adobe Connect does not bundle PDFs in the ZIP; load the file if you have it")
                                     : "")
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
                            text: root.timelineEngine.whiteboardEngine.pdfLoading
                                  ? qsTr("Loading PDF...")
                                  : (root.timelineEngine.whiteboardEngine.pdfLoaded
                                     ? qsTr("Change PDF")
                                     : qsTr("Load PDF (%1)").arg(root.timelineEngine.whiteboardEngine.expectedPdfName))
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
                                    anchors.verticalCenter: parent.verticalCenter
                                    radius: 6
                                    height: 28
                                    width: bmRow.implicitWidth + 14
                                    color: bmArea.containsMouse ? "#451a03" : "#291808"
                                    border.width: 1
                                    border.color: "#d97706"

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
                                        }

                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "✕"
                                            color: bmDelArea.containsMouse ? "#f87171" : "#b45309"
                                            font.pixelSize: 11
                                            font.bold: true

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

            // Loader-gated Stage Overlays (Empty State, Audio-Only Fallback, ZIP Loading)
            PlayerOverlays {
                anchors.fill: parent
                timelineEngine: root.timelineEngine
                videoActive: mpv.videoActive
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
                        text: root.showRemainingTime
                              ? ("-" + root.formatTime(Math.max(0, seekSlider.to - root.positionSec)))
                              : root.formatTime(seekSlider.to)
                        color: "#94a3b8"
                        font.family: "monospace"
                        font.pixelSize: 12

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
                        enabled: root.libraryModel.hasPreviousSession
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Previous session in library")
                        onClicked: root.openAdjacentSession(-1)
                    }

                    AppButton {
                        primary: true
                        compact: true
                        text: root.ultraCompactControls
                              ? (mpv.playing ? "⏸" : "▶")
                              : (mpv.playing ? qsTr("⏸ Pause") : qsTr("▶ Play"))
                        ToolTip.visible: hovered && root.ultraCompactControls
                        ToolTip.text: mpv.playing ? qsTr("Pause (Space)") : qsTr("Play (Space)")
                        enabled: root.mediaReady
                        onClicked: root.togglePlayPause()
                    }

                    AppButton {
                        compact: true
                        visible: root.width >= 480
                        text: "⏭"
                        enabled: root.libraryModel.hasNextSession
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Next session in library")
                        onClicked: root.openAdjacentSession(1)
                    }

                    AppButton {
                        compact: true
                        text: "\u2066-" + root.appSettings.seekStepSeconds + "s\u2069"
                        enabled: root.mediaReady
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Back %1s").arg(root.appSettings.seekStepSeconds)
                        onClicked: root.seekRelative(-root.appSettings.seekStepSeconds)
                    }

                    AppButton {
                        compact: true
                        text: "\u2066+" + root.appSettings.seekStepSeconds + "s\u2069"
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
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Cycle voice enhancement (V): Off → Clear → Studio — current: %1")
                                          .arg(root.appSettings.voiceEnhanceModeLabel(mpv.voiceEnhanceMode))
                        onClicked: root.toggleVoiceBoost()
                    }

                    // Quick Bookmark Button
                    AppButton {
                        compact: true
                        enabled: root.mediaReady
                        text: root.compactControls ? "★" : qsTr("★ Bookmark")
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
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Export shareable MP4 video or audio (Ctrl+E)")
                        onClicked: root.exportRequested()
                    }

                    Item { Layout.fillWidth: true }

                    // Speed step & presets
                    AppButton {
                        compact: true
                        visible: !root.ultraCompactControls
                        enabled: root.mediaReady && mpv.speed > 0.51
                        text: "−"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Decrease speed ([)")
                        onClicked: root.stepSpeed(-0.25)
                    }

                    AppButton {
                        visible: root.compactControls
                        compact: true
                        active: Math.abs(mpv.speed - 1.0) > 0.05
                        enabled: root.mediaReady
                        text: "\u2066" + mpv.speed.toFixed(2).replace(/\.00$/, ".0") + "x\u2069"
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
                            active: Math.abs(mpv.speed - modelData) < 0.05
                            enabled: root.mediaReady
                            onClicked: root.setSpeed(modelData)
                        }
                    }

                    AppButton {
                        compact: true
                        visible: !root.ultraCompactControls
                        enabled: root.mediaReady && mpv.speed < 2.99
                        text: "+"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Increase speed (])")
                        onClicked: root.stepSpeed(0.25)
                    }

                    // Fullscreen Cinema Mode button
                    AppButton {
                        compact: true
                        active: root.fullscreenMode
                        text: root.fullscreenMode ? "⤡" : "⛶"
                        ToolTip.visible: hovered
                        ToolTip.text: root.fullscreenMode ? qsTr("Exit fullscreen (F / Esc)") : qsTr("Cinema fullscreen mode (F)")
                        onClicked: root.toggleFullscreenRequested()
                    }
                }
            }
        }
    }
}
