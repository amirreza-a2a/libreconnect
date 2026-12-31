import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property VideoExporter exporter
    property DeckPdfExporter deckPdfExporter: null
    required property TimelineEngine timelineEngine
    required property AppSettings appSettings
    property var deepFilterManager: null
    property var transcriptEngine: null
    required property WebSessionManager webSession
    property AccessibilityAnnouncer announcer: null
    property double currentPlaybackSec: 0.0

    signal closed()

    property string selectedPreset: "telegram" // "telegram" | "hd" | "audio" | "audio_review" | "pdf"
    property bool optTrimRange: false
    property string optTrimStartText: "00:00"
    property string optTrimEndText: ""
    property bool optTrimSilence: false
    property int optVoiceEnhanceMode: appSettings.defaultVoiceEnhanceMode
    property bool optIncludeChat: timelineEngine.chatModel.totalCount > 0
    property bool speechSubtitlesDirty: false
    property bool optIncludeSpeechSubtitles: Boolean(transcriptEngine && transcriptEngine.hasTranscript && !transcriptEngine.transcribing)

    property bool optDarkBoard: appSettings.defaultDarkBoard
    property bool optFollowPdfZoom: appSettings.defaultFollowPdfZoom
    property string optWebcamLayout: "pip_br" // "off" | "pip_br" | "pip_tr" | "pip_bl" | "pip_tl"
    property string customOutputPath: ""

    // PDF Deck export options
    readonly property bool hasNativeSlides: !root.timelineEngine.hasScreenshare && root.timelineEngine.whiteboardEngine.hasContent
    readonly property bool isScreenshareOnly: root.timelineEngine.hasScreenshare && !root.hasNativeSlides
    property string optPdfSourceMode: root.hasNativeSlides ? "native" : (root.isScreenshareOnly ? "auto" : "bookmarks") // "native" | "auto" | "bookmarks" | "combined"
    property string optPdfSensitivity: "balanced" // "conservative" | "balanced" | "sensitive" | "custom"
    property bool optPdfDeduplicate: true
    property int optPdfCustomChangePercent: 22
    property double optPdfCustomMinDuration: 2.0
    property bool optPdfMergeSmallScrolls: true
    readonly property bool isPdfCustomCalib: root.optPdfSensitivity === "custom"
    property rect optPdfCropRect: Qt.rect(0.0, 0.0, 1.0, 1.0)
    readonly property bool hasPdfCrop: root.optPdfCropRect.x > 0.001
                                       || root.optPdfCropRect.y > 0.001
                                       || root.optPdfCropRect.width < 0.999
                                       || root.optPdfCropRect.height < 0.999
    property bool cropDialogOpen: false
    property bool optPdfIncludeAnnotations: true
    property bool optPdfIncludeFooter: true
    property bool optPdfDarkBoard: false
    property string optPdfEnhancementMode: "crisp" // "original" | "crisp" | "print_bw"
    property bool optPdfStitchScrolling: false
    property bool optPdfExportStudyPack: Boolean(transcriptEngine && transcriptEngine.hasTranscript && !transcriptEngine.transcribing)
    property bool pdfStudyPackDirty: false

    readonly property bool isAudioPreset: root.selectedPreset === "audio" || root.selectedPreset === "audio_review"
    readonly property bool isPdfPreset: root.selectedPreset === "pdf"
    readonly property double totalDurationSec: Math.max(0.0, root.timelineEngine ? root.timelineEngine.totalDuration : 0.0)
    readonly property double parsedTrimStartSec: root.exporter ? root.exporter.parseTimestampText(root.optTrimStartText) : -1.0
    readonly property double parsedTrimEndSec: {
        if (root.optTrimEndText.trim() === "") {
            return root.totalDurationSec
        }
        return root.exporter ? root.exporter.parseTimestampText(root.optTrimEndText) : -1.0
    }
    readonly property bool trimRangeValid: {
        if (!root.optTrimRange) {
            return true
        }
        if (root.parsedTrimStartSec < 0.0 || root.parsedTrimEndSec <= 0.0) {
            return false
        }
        if (root.parsedTrimStartSec >= root.parsedTrimEndSec - 0.5) {
            return false
        }
        if (root.totalDurationSec > 0.0 && root.parsedTrimEndSec > root.totalDurationSec + 0.5) {
            return false
        }
        return true
    }
    readonly property double effectiveTrimDurationSec: (root.optTrimRange && root.trimRangeValid)
                                                       ? Math.max(0.0, root.parsedTrimEndSec - root.parsedTrimStartSec)
                                                       : root.totalDurationSec
    readonly property bool anyExporting: root.exporter.exporting || Boolean(root.deckPdfExporter && root.deckPdfExporter.exporting)
    readonly property bool anyScanning: Boolean(root.deckPdfExporter && root.deckPdfExporter.scanning)
    readonly property bool anyBusy: root.anyExporting || root.anyScanning
    readonly property bool hasScanForCurrentSession: Boolean(
        root.deckPdfExporter
        && root.timelineEngine.loaded
        && root.deckPdfExporter.scannedArchivePath === root.timelineEngine.archivePath
        && root.deckPdfExporter.detectedSlides.length > 0)
    readonly property bool showScreenshareAutoControls: root.isPdfPreset
        && root.isScreenshareOnly
        && (root.optPdfSourceMode === "auto" || root.optPdfSourceMode === "combined")
    readonly property bool pdfCanAutoScanOnExport: root.isScreenshareOnly
        && (root.optPdfSourceMode === "auto" || root.optPdfSourceMode === "combined")
        && !root.hasScanForCurrentSession
    readonly property bool activeExporting: root.isPdfPreset
                                            ? Boolean(root.deckPdfExporter && root.deckPdfExporter.exporting)
                                            : root.exporter.exporting
    readonly property bool activeCompleted: root.isPdfPreset
                                            ? Boolean(root.deckPdfExporter && root.deckPdfExporter.completed)
                                            : root.exporter.completed
    readonly property double activeProgress: root.isPdfPreset
                                             ? (root.deckPdfExporter ? root.deckPdfExporter.progress : 0.0)
                                             : root.exporter.progress
    readonly property string activeStageText: root.isPdfPreset
                                              ? (root.deckPdfExporter ? root.deckPdfExporter.stageText : "")
                                              : root.exporter.stageText
    readonly property string activeErrorMessage: root.isPdfPreset
                                                 ? (root.deckPdfExporter ? root.deckPdfExporter.errorMessage : "")
                                                 : root.exporter.errorMessage
    readonly property string activeOutputSizeText: root.isPdfPreset
                                                   ? (root.deckPdfExporter ? root.deckPdfExporter.outputSizeText : "")
                                                   : root.exporter.outputSizeText

    readonly property int pdfBookmarkCount: (root.timelineEngine.loaded && root.appSettings)
                                            ? root.appSettings.loadBookmarks(root.timelineEngine.archivePath).length
                                            : 0
    readonly property int pdfPreviewCount: {
        if (!root.deckPdfExporter || !root.timelineEngine.loaded) {
            return 0
        }
        // Touch reactive scan properties so QML re-evaluates count when scan/selection changes.
        const reactiveTouch = root.deckPdfExporter.selectedDetectedSlideCount + root.deckPdfExporter.scannedArchivePath.length
        if (reactiveTouch < -1) {
            return 0
        }
        return root.deckPdfExporter.countAvailableSlides(root.timelineEngine, root.appSettings, root.optPdfSourceMode)
    }
    readonly property bool pdfNeedsFfmpeg: root.timelineEngine.hasScreenshare && root.optPdfSourceMode !== "native"
    readonly property bool showFfmpegMissingWarning: root.isPdfPreset
                                                     ? (root.pdfNeedsFfmpeg && !(root.deckPdfExporter && root.deckPdfExporter.ffmpegAvailable))
                                                     : !root.exporter.ffmpegAvailable

    readonly property string effectiveOutputPath: {
        if (root.isPdfPreset && root.deckPdfExporter) {
            if ((root.deckPdfExporter.exporting || root.deckPdfExporter.completed) && root.deckPdfExporter.outputFilePath !== "") {
                return root.deckPdfExporter.outputFilePath
            }
            if (root.customOutputPath !== "") {
                return root.customOutputPath
            }
            return root.deckPdfExporter.suggestOutputPath(root.timelineEngine, root.webSession.downloadsDir)
        }
        if ((root.exporter.exporting || root.exporter.completed) && root.exporter.outputFilePath !== "") {
            return root.exporter.outputFilePath
        }
        if (root.customOutputPath !== "") {
            return root.customOutputPath
        }
        return root.exporter.suggestOutputPath(root.timelineEngine, root.webSession.downloadsDir, root.selectedPreset)
    }

    function syncDefaultPdfSourceMode() {
        root.optPdfSourceMode = root.hasNativeSlides ? "native" : (root.isScreenshareOnly ? "auto" : "bookmarks")
        root.optPdfCropRect = Qt.rect(0.0, 0.0, 1.0, 1.0)
        root.cropDialogOpen = false
        if (root.deckPdfExporter) {
            root.deckPdfExporter.clearCropPreview()
        }
        root.resetTrimRange()
    }

    function resetTrimRange() {
        root.optTrimRange = false
        root.optTrimStartText = "00:00"
        root.optTrimEndText = root.totalDurationSec > 0.0 ? root.formatDuration(root.totalDurationSec) : ""
    }

    Connections {
        target: root.timelineEngine
        function onLoadedChanged() {
            if (!root.anyBusy) {
                root.syncDefaultPdfSourceMode()
                if (root.deckPdfExporter && root.deckPdfExporter.scannedArchivePath !== root.timelineEngine.archivePath) {
                    root.deckPdfExporter.clearDetectedSlides()
                }
            }
        }
        function onArchivePathChanged() {
            if (!root.anyBusy) {
                root.syncDefaultPdfSourceMode()
                if (root.deckPdfExporter && root.deckPdfExporter.scannedArchivePath !== root.timelineEngine.archivePath) {
                    root.deckPdfExporter.clearDetectedSlides()
                }
            }
        }
    }

    Connections {
        target: root.transcriptEngine
        enabled: root.transcriptEngine !== null
        function onStateChanged() {
            if (!root.speechSubtitlesDirty && root.transcriptEngine) {
                root.optIncludeSpeechSubtitles = root.transcriptEngine.hasTranscript && !root.transcriptEngine.transcribing
            }
            if (!root.pdfStudyPackDirty && root.transcriptEngine) {
                root.optPdfExportStudyPack = root.transcriptEngine.hasTranscript && !root.transcriptEngine.transcribing
            }
        }
    }

    Connections {
        target: root.deckPdfExporter
        enabled: root.deckPdfExporter !== null
        function onExportFinished(outputPath, slideCount) {
            if (root.announcer) {
                root.announcer.announce(qsTr("PDF export completed with %1 slides.").arg(slideCount), false)
            }
        }
        function onExportFailed(error) {
            if (root.announcer && error !== "") {
                root.announcer.announce(error, true)
            }
        }
        function onScanFinished(slideCount) {
            if (root.announcer) {
                root.announcer.announce(qsTr("Detected %1 slides from screen share.").arg(slideCount), false)
            }
        }
        function onScanFailed(error) {
            if (root.announcer && error !== "") {
                root.announcer.announce(error, true)
            }
        }
    }

    function selectPreset(pid) {
        if (root.anyBusy) {
            return
        }
        const prev = root.selectedPreset
        root.selectedPreset = pid
        if (pid === "audio_review") {
            root.optTrimSilence = true
            if (root.optVoiceEnhanceMode === 0) {
                root.optVoiceEnhanceMode = 1
            }
        } else if (prev === "audio_review" && pid === "audio") {
            root.optTrimSilence = false
        }
        if (root.customOutputPath !== "") {
            const wantExt = (pid === "pdf") ? ".pdf" : ((pid === "audio" || pid === "audio_review") ? ".m4a" : ".mp4")
            root.customOutputPath = root.customOutputPath.replace(/\.(mp4|m4a|pdf)$/i, "") + wantExt
        }
    }

    function formatDuration(sec) {
        const total = Math.max(0, Math.floor(sec))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (n) => n < 10 ? "0" + n : "" + n
        return h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
    }

    color: "#cc05080f"
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Export Video, Audio & Slides")
    function focusPrimaryControl() { closeExportBtn.forceActiveFocus(Qt.TabFocusReason) }
    Component.onCompleted: {
        root.resetTrimRange()
        if (root.deckPdfExporter && (root.deckPdfExporter.exporting || root.deckPdfExporter.scanning)) {
            root.selectedPreset = "pdf"
        }
        if (visible) {
            Qt.callLater(root.focusPrimaryControl)
        }
    }
    onVisibleChanged: if (visible) Qt.callLater(root.focusPrimaryControl)

    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (!root.anyBusy) {
                root.closed()
            }
        }
    }

    FileDialog {
        id: saveFileDialog
        fileMode: FileDialog.SaveFile
        title: qsTr("Choose Export Destination")
        nameFilters: root.isPdfPreset
                     ? [qsTr("PDF document (*.pdf)"), qsTr("All files (*)")]
                     : (root.isAudioPreset
                        ? [qsTr("M4A audio (*.m4a)"), qsTr("All files (*)")]
                        : [qsTr("MP4 video (*.mp4)"), qsTr("All files (*)")])
        onAccepted: {
            const local = root.exporter.urlToLocalPath(String(selectedFile || ""))
            if (local !== "") {
                root.customOutputPath = local
            }
        }
    }

    component OptionToggle: RowLayout {
        id: tog
        property string title: ""
        property string subtitle: ""
        property bool checked: false
        property bool controlEnabled: true
        signal toggled(bool newValue)

        Layout.fillWidth: true
        spacing: 10
        opacity: controlEnabled ? 1.0 : 0.55

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                Layout.fillWidth: true
                text: tog.title
                color: "#f1f5f9"
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                visible: tog.subtitle !== ""
                text: tog.subtitle
                color: "#94a3b8"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }

        Rectangle {
            id: togSwitch
            readonly property bool consumesSpaceKey: true
            activeFocusOnTab: tog.controlEnabled
            Layout.preferredWidth: 42
            Layout.preferredHeight: 22
            radius: 11
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: false
            color: tog.checked ? "#2563eb" : "#1e293b"
            border.width: togSwitch.activeFocus ? 2 : 1
            border.color: togSwitch.activeFocus
                          ? "#93c5fd"
                          : (tog.checked ? "#3b82f6" : "#334155")

            Accessible.role: Accessible.CheckBox
            Accessible.name: tog.title
            Accessible.description: tog.subtitle
            Accessible.checkable: true
            Accessible.checked: tog.checked
            Accessible.focusable: tog.controlEnabled
            Accessible.focused: togSwitch.activeFocus

            Keys.onSpacePressed: (event) => {
                if (tog.controlEnabled) {
                    tog.toggled(!tog.checked)
                    event.accepted = true
                }
            }
            Keys.onReturnPressed: (event) => {
                if (tog.controlEnabled) {
                    tog.toggled(!tog.checked)
                    event.accepted = true
                }
            }
            Keys.onEnterPressed: (event) => {
                if (tog.controlEnabled) {
                    tog.toggled(!tog.checked)
                    event.accepted = true
                }
            }

            Rectangle {
                width: 16
                height: 16
                radius: 8
                y: 3
                x: tog.checked ? 23 : 3
                color: "#ffffff"
                Accessible.ignored: true
                Behavior on x { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
            }

            MouseArea {
                anchors.fill: parent
                enabled: tog.controlEnabled
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: {
                    togSwitch.forceActiveFocus(Qt.MouseFocusReason)
                    tog.toggled(!tog.checked)
                }
            }
        }
    }

    component PresetCard: Rectangle {
        id: pcard
        property string presetId: ""
        property string title: ""
        property string badge: ""
        property string desc: ""
        readonly property bool isSelected: root.selectedPreset === presetId

        readonly property bool consumesSpaceKey: true
        activeFocusOnTab: !root.anyBusy
        Layout.fillWidth: true
        implicitHeight: pcol.implicitHeight + 20
        radius: 10
        color: isSelected ? "#172554" : (pArea.containsMouse ? "#151c2b" : "#0d121c")
        border.width: pcard.activeFocus ? 2 : (isSelected ? 1.5 : 1)
        border.color: pcard.activeFocus ? "#93c5fd" : (isSelected ? "#3b82f6" : "#1e293b")
        opacity: root.anyBusy && !isSelected ? 0.5 : 1.0

        Accessible.role: Accessible.RadioButton
        Accessible.name: pcard.title + ", " + pcard.badge
        Accessible.description: pcard.desc
        Accessible.checkable: true
        Accessible.checked: pcard.isSelected
        Accessible.focusable: !root.anyBusy
        Accessible.focused: pcard.activeFocus

        Keys.onSpacePressed: (event) => {
            if (!root.anyBusy) {
                root.selectPreset(pcard.presetId)
                event.accepted = true
            }
        }
        Keys.onReturnPressed: (event) => {
            if (!root.anyBusy) {
                root.selectPreset(pcard.presetId)
                event.accepted = true
            }
        }
        Keys.onEnterPressed: (event) => {
            if (!root.anyBusy) {
                root.selectPreset(pcard.presetId)
                event.accepted = true
            }
        }

        MouseArea {
            id: pArea
            anchors.fill: parent
            hoverEnabled: true
            enabled: !root.anyBusy
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.selectPreset(pcard.presetId)
        }

        ColumnLayout {
            id: pcol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 10
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    text: pcard.title
                    color: pcard.isSelected ? "#ffffff" : "#e2e8f0"
                    font.pixelSize: 12
                    font.bold: true
                    elide: Text.ElideRight
                }

                Rectangle {
                    radius: 4
                    color: pcard.isSelected ? "#2563eb" : "#1e293b"
                    implicitWidth: bLbl.implicitWidth + 10
                    implicitHeight: 18

                    Label {
                        id: bLbl
                        anchors.centerIn: parent
                        text: pcard.badge
                        color: pcard.isSelected ? "#ffffff" : "#93c5fd"
                        font.pixelSize: 10
                        font.family: "monospace"
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                text: pcard.desc
                color: pcard.isSelected ? "#bfdbfe" : "#94a3b8"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }
    }

    Rectangle {
        id: modalCard
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 620)
        height: Math.min(parent.height - 40, 690)
        radius: 16
        color: "#111622"
        border.width: 1
        border.color: "#2563eb"

        MouseArea {
            anchors.fill: parent
            onClicked: {}
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 62
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 16
                    color: "#131926"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 10

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            text: qsTr("Export Video, Audio & Slides")
                            font.pixelSize: 15
                            font.bold: true
                            color: "#f8fafc"
                        }

                        Label {
                            Layout.fillWidth: true
                            text: root.timelineEngine.loaded
                                  ? qsTr("%1  •  Duration: %2  •  %3")
                                        .arg(root.timelineEngine.archiveName)
                                        .arg(root.formatDuration(root.timelineEngine.totalDuration))
                                        .arg(root.timelineEngine.hasScreenshare
                                             ? qsTr("Screen share (fast FFmpeg render)")
                                             : (root.timelineEngine.whiteboardEngine.hasContent
                                                ? qsTr("Whiteboard / PDF (hybrid render)")
                                                : qsTr("Audio class")))
                                  : qsTr("Open a recorded class first")
                            color: "#93c5fd"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }

                    AppButton {
                        id: closeExportBtn
                        compact: true
                        text: root.anyBusy ? qsTr("Hide") : qsTr("Close")
                        onClicked: root.closed()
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

            // Scrollable Body
            Flickable {
                id: scrollBody
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: bodyCol.implicitHeight + 32
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: bodyCol
                    x: 16
                    y: 16
                    width: scrollBody.width - 32
                    spacing: 12

                    // Missing FFmpeg warning
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.showFfmpegMissingWarning
                        implicitHeight: ffWarn.implicitHeight + 16
                        radius: 8
                        color: "#2a1215"
                        border.width: 1
                        border.color: "#7f1d1d"

                        Label {
                            id: ffWarn
                            anchors.fill: parent
                            anchors.margins: 8
                            text: Qt.platform.os === "windows"
                                ? qsTr("FFmpeg was not found on your system. Install it with: winget install Gyan.FFmpeg — or place ffmpeg.exe on PATH or next to libreconnect.exe.")
                                : qsTr("FFmpeg was not found on your system. Install it via your package manager (e.g. sudo apt install ffmpeg, sudo dnf install ffmpeg, or sudo pacman -S ffmpeg).")
                            color: "#fca5a5"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }

                    // Error banner
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.activeErrorMessage !== ""
                        implicitHeight: errLbl.implicitHeight + 16
                        radius: 8
                        color: "#2a1215"
                        border.width: 1
                        border.color: "#7f1d1d"

                        Label {
                            id: errLbl
                            anchors.fill: parent
                            anchors.margins: 8
                            text: root.activeErrorMessage
                            color: "#fca5a5"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }

                    // Presets section
                    Label {
                        text: qsTr("Choose output format and quality:")
                        color: "#cbd5e1"
                        font.pixelSize: 12
                        font.bold: true
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        PresetCard {
                            presetId: "telegram"
                            title: qsTr("Optimized for Telegram & sharing (recommended)")
                            badge: "720p MP4"
                            desc: qsTr("Compact size (~35 to 55 MB for 90 min), crisp text, instant playback on Telegram, phones, and browsers")
                        }

                        PresetCard {
                            presetId: "hd"
                            title: qsTr("High quality for archiving & large displays")
                            badge: "1080p MP4"
                            desc: qsTr("Full HD resolution with 96 kbps stereo audio, suited for slides and fine diagrams")
                        }

                        PresetCard {
                            presetId: "audio"
                            title: qsTr("Audio only (class podcast)")
                            badge: "M4A"
                            desc: qsTr("Very fast conversion (under 5 s); mixes all audio tracks for listening on the go")
                        }

                        PresetCard {
                            presetId: "audio_review"
                            title: qsTr("Audio review (compact pre-exam podcast)")
                            badge: "M4A ⚡"
                            desc: qsTr("Compact 48 kbps mono M4A with voice clarity and automatic silence removal for fast exam review")
                        }

                        PresetCard {
                            visible: root.deckPdfExporter !== null
                            presetId: "pdf"
                            title: qsTr("Slides & whiteboard deck (PDF)")
                            badge: "PDF"
                            desc: qsTr("Exports class slides, whiteboard pages, or saved bookmarks as a clean printable PDF")
                        }
                    }

                    // Options card (Video / Audio)
                    Rectangle {
                        Layout.fillWidth: true
                        visible: !root.isPdfPreset
                        implicitHeight: optCol.implicitHeight + 24
                        radius: 10
                        color: "#0d121c"
                        border.width: 1
                        border.color: "#1e293b"

                        ColumnLayout {
                            id: optCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 10

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Process & enhance instructor voice in export")
                                            color: "#f1f5f9"
                                            font.pixelSize: 12
                                            wrapMode: Text.Wrap
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: root.optVoiceEnhanceMode === 2
                                                  ? ((root.deepFilterManager && root.deepFilterManager.installed && root.appSettings.deepFilterEnabled)
                                                     ? qsTr("DeepFilterNet3 studio denoising + EQ + loudness normalization (-16 LUFS)")
                                                     : qsTr("Neural denoising + clarity EQ + standard loudness normalization (-16 LUFS)"))
                                                  : (root.optVoiceEnhanceMode === 1
                                                     ? qsTr("Low-cut filter + clarity EQ + standard loudness normalization (-16 LUFS)")
                                                     : qsTr("Export raw class audio without filtering or loudness changes"))
                                            color: "#94a3b8"
                                            font.pixelSize: 11
                                            wrapMode: Text.Wrap
                                        }
                                    }

                                    RowLayout {
                                        spacing: 4
                                        enabled: !root.anyExporting

                                        Repeater {
                                            model: [
                                                { mode: 0, label: qsTr("Off") },
                                                { mode: 1, label: qsTr("Clear") },
                                                { mode: 2, label: qsTr("Studio") }
                                            ]

                                            AppButton {
                                                required property var modelData
                                                compact: true
                                                active: root.optVoiceEnhanceMode === modelData.mode
                                                text: modelData.label
                                                onClicked: root.optVoiceEnhanceMode = modelData.mode
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                visible: !root.isAudioPreset
                                         && !root.isPdfPreset
                                         && Boolean(root.timelineEngine && root.timelineEngine.hasWebcam)
                                implicitHeight: webcamCardCol.implicitHeight + 20
                                radius: 10
                                color: "#0b111b"
                                border.width: 1
                                border.color: "#1e293b"

                                ColumnLayout {
                                    id: webcamCardCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 10
                                    spacing: 8

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 12

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2

                                            Label {
                                                Layout.fillWidth: true
                                                text: qsTr("Instructor webcam in exported video")
                                                color: "#e2e8f0"
                                                font.pixelSize: 12
                                                font.weight: Font.Medium
                                                wrapMode: Text.Wrap
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                text: root.optWebcamLayout === "off"
                                                      ? qsTr("Exclude instructor webcam from exported video")
                                                      : ((!root.timelineEngine.hasScreenshare && !root.hasNativeSlides)
                                                         ? qsTr("Webcam-only session — instructor video fills the main frame")
                                                         : qsTr("Overlay instructor webcam as picture-in-picture when active"))
                                                color: "#94a3b8"
                                                font.pixelSize: 11
                                                wrapMode: Text.Wrap
                                            }
                                        }
                                    }

                                    Flow {
                                        Layout.fillWidth: true
                                        spacing: 4
                                        enabled: !root.anyExporting

                                        Repeater {
                                            model: (!root.timelineEngine.hasScreenshare && !root.hasNativeSlides)
                                                   ? [
                                                       { id: "off", label: qsTr("Off"), a11y: qsTr("Exclude instructor webcam") },
                                                       { id: "pip_br", label: qsTr("Full Frame"), a11y: qsTr("Show instructor webcam full frame") }
                                                   ]
                                                   : [
                                                       { id: "off", label: qsTr("Off"), a11y: qsTr("Exclude instructor webcam") },
                                                       { id: "pip_br", label: qsTr("Bottom-Right"), a11y: qsTr("Picture-in-picture at bottom-right") },
                                                       { id: "pip_tr", label: qsTr("Top-Right"), a11y: qsTr("Picture-in-picture at top-right") },
                                                       { id: "pip_bl", label: qsTr("Bottom-Left"), a11y: qsTr("Picture-in-picture at bottom-left") },
                                                       { id: "pip_tl", label: qsTr("Top-Left"), a11y: qsTr("Picture-in-picture at top-left") }
                                                   ]

                                            AppButton {
                                                required property var modelData
                                                compact: true
                                                active: (root.optWebcamLayout === modelData.id)
                                                        || (modelData.id === "pip_br"
                                                            && root.optWebcamLayout !== "off"
                                                            && !root.timelineEngine.hasScreenshare
                                                            && !root.hasNativeSlides)
                                                text: modelData.label
                                                Accessible.name: modelData.a11y
                                                Accessible.checked: active
                                                onClicked: root.optWebcamLayout = modelData.id
                                            }
                                        }
                                    }
                                }
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && root.timelineEngine.chatModel.totalCount > 0
                                title: qsTr("Include class chat as soft subtitles (%1 messages)").arg(root.timelineEngine.chatModel.totalCount)
                                subtitle: qsTr("Viewers can toggle class chat on or off in Telegram or VLC")
                                checked: root.optIncludeChat
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => root.optIncludeChat = v
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && Boolean(root.transcriptEngine && root.transcriptEngine.hasTranscript)
                                title: qsTr("Include speech subtitles (TinyASR)")
                                subtitle: (root.transcriptEngine && root.transcriptEngine.transcribing)
                                          ? qsTr("Transcription is still running — exported subtitles will be partial")
                                          : qsTr("Adds an optional Persian/English spoken subtitle track")
                                checked: root.optIncludeSpeechSubtitles
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => {
                                    root.speechSubtitlesDirty = true
                                    root.optIncludeSpeechSubtitles = v
                                }
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && root.hasNativeSlides
                                title: qsTr("Follow instructor's PDF zoom and pan")
                                subtitle: qsTr("Shows the exact region of the slides the instructor zoomed into")
                                checked: root.optFollowPdfZoom
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => root.optFollowPdfZoom = v
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && root.hasNativeSlides
                                title: qsTr("Dark whiteboard theme (chalkboard)")
                                subtitle: qsTr("Easier on the eyes in low light; whiteboard strokes stay readable")
                                checked: root.optDarkBoard
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => root.optDarkBoard = v
                            }

                            OptionToggle {
                                visible: root.isAudioPreset
                                title: qsTr("Trim long silences from exported audio")
                                subtitle: qsTr("Automatically removes dead air and pauses longer than 0.8 s")
                                checked: root.selectedPreset === "audio_review" ? true : root.optTrimSilence
                                controlEnabled: !root.anyExporting && root.selectedPreset !== "audio_review"
                                onToggled: (v) => root.optTrimSilence = v
                            }

                            OptionToggle {
                                visible: root.totalDurationSec > 1.0
                                title: qsTr("Export a specific time range")
                                subtitle: qsTr("Trim video, audio, and subtitles to a custom start and end timestamp")
                                checked: root.optTrimRange
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => {
                                    root.optTrimRange = v
                                    if (v && root.optTrimEndText.trim() === "" && root.totalDurationSec > 0.0) {
                                        root.optTrimEndText = root.formatDuration(root.totalDurationSec)
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                visible: root.optTrimRange && root.totalDurationSec > 1.0
                                implicitHeight: trimCol.implicitHeight + 20
                                radius: 8
                                color: "#0a0f18"
                                border.width: 1
                                border.color: root.trimRangeValid ? "#1e293b" : "#7f1d1d"

                                ColumnLayout {
                                    id: trimCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 10
                                    spacing: 8

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        Label {
                                            Layout.preferredWidth: 46
                                            text: qsTr("Start:")
                                            color: "#cbd5e1"
                                            font.pixelSize: 12
                                        }

                                        Rectangle {
                                            Layout.preferredWidth: 100
                                            Layout.preferredHeight: 30
                                            LayoutMirroring.enabled: false
                                            LayoutMirroring.childrenInherit: true
                                            radius: 6
                                            color: "#111827"
                                            border.width: 1
                                            border.color: trimStartInput.activeFocus ? "#3b82f6" : "#334155"

                                            TextInput {
                                                id: trimStartInput
                                                anchors.fill: parent
                                                anchors.leftMargin: 8
                                                anchors.rightMargin: 8
                                                verticalAlignment: TextInput.AlignVCenter
                                                horizontalAlignment: TextInput.AlignHCenter
                                                color: "#f1f5f9"
                                                selectionColor: "#2563eb"
                                                selectedTextColor: "#ffffff"
                                                font.pixelSize: 12
                                                font.family: "monospace"
                                                selectByMouse: true
                                                activeFocusOnTab: true
                                                enabled: !root.anyExporting
                                                text: root.optTrimStartText
                                                Accessible.role: Accessible.EditableText
                                                Accessible.name: qsTr("Export range start time (MM:SS or HH:MM:SS)")
                                                onTextEdited: root.optTrimStartText = text
                                            }
                                        }

                                        AppButton {
                                            compact: true
                                            enabled: !root.anyExporting
                                            text: qsTr("Current")
                                            Accessible.name: qsTr("Set start time to current playback position")
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Set start to current player time (%1)").arg(root.formatDuration(root.currentPlaybackSec))
                                            onClicked: root.optTrimStartText = root.formatDuration(root.currentPlaybackSec)
                                        }

                                        Item { Layout.fillWidth: true }

                                        AppButton {
                                            compact: true
                                            enabled: !root.anyExporting
                                            text: qsTr("Reset")
                                            Accessible.name: qsTr("Reset export time range")
                                            onClicked: {
                                                root.optTrimStartText = "00:00"
                                                root.optTrimEndText = root.formatDuration(root.totalDurationSec)
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        Label {
                                            Layout.preferredWidth: 46
                                            text: qsTr("End:")
                                            color: "#cbd5e1"
                                            font.pixelSize: 12
                                        }

                                        Rectangle {
                                            Layout.preferredWidth: 100
                                            Layout.preferredHeight: 30
                                            LayoutMirroring.enabled: false
                                            LayoutMirroring.childrenInherit: true
                                            radius: 6
                                            color: "#111827"
                                            border.width: 1
                                            border.color: trimEndInput.activeFocus ? "#3b82f6" : "#334155"

                                            TextInput {
                                                id: trimEndInput
                                                anchors.fill: parent
                                                anchors.leftMargin: 8
                                                anchors.rightMargin: 8
                                                verticalAlignment: TextInput.AlignVCenter
                                                horizontalAlignment: TextInput.AlignHCenter
                                                color: "#f1f5f9"
                                                selectionColor: "#2563eb"
                                                selectedTextColor: "#ffffff"
                                                font.pixelSize: 12
                                                font.family: "monospace"
                                                selectByMouse: true
                                                activeFocusOnTab: true
                                                enabled: !root.anyExporting
                                                text: root.optTrimEndText
                                                Accessible.role: Accessible.EditableText
                                                Accessible.name: qsTr("Export range end time (MM:SS or HH:MM:SS)")
                                                onTextEdited: root.optTrimEndText = text
                                            }
                                        }

                                        AppButton {
                                            compact: true
                                            enabled: !root.anyExporting
                                            text: qsTr("Current")
                                            Accessible.name: qsTr("Set end time to current playback position")
                                            ToolTip.visible: hovered
                                            ToolTip.text: qsTr("Set end to current player time (%1)").arg(root.formatDuration(root.currentPlaybackSec))
                                            onClicked: root.optTrimEndText = root.formatDuration(Math.max(1.0, root.currentPlaybackSec))
                                        }

                                        Item { Layout.fillWidth: true }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: root.trimRangeValid
                                              ? qsTr("Selected range duration: %1 (of %2)")
                                                .arg(root.formatDuration(root.effectiveTrimDurationSec))
                                                .arg(root.formatDuration(root.totalDurationSec))
                                              : qsTr("Enter valid MM:SS or HH:MM:SS timestamps with start before end (max %1).")
                                                .arg(root.formatDuration(root.totalDurationSec))
                                        color: root.trimRangeValid ? "#94a3b8" : "#fca5a5"
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                    }

                    // Options card (PDF Deck)
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.isPdfPreset
                        implicitHeight: pdfOptCol.implicitHeight + 24
                        radius: 10
                        color: "#0d121c"
                        border.width: 1
                        border.color: "#1e293b"

                        ColumnLayout {
                            id: pdfOptCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Label {
                                        Layout.fillWidth: true
                                        text: root.pdfCanAutoScanOnExport
                                              ? qsTr("Slide source (auto-detect ready)")
                                              : qsTr("Slide source (%1 pages ready)").arg(root.pdfPreviewCount)
                                        color: "#f1f5f9"
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: root.optPdfSourceMode === "bookmarks"
                                              ? (root.pdfBookmarkCount > 0
                                                 ? qsTr("Exports each saved bookmark (%1) as a slide page").arg(root.pdfBookmarkCount)
                                                 : qsTr("No bookmarks saved yet — press B during playback to capture slides"))
                                              : (root.optPdfSourceMode === "auto"
                                                 ? (root.hasScanForCurrentSession
                                                    ? qsTr("%1 of %2 detected slides selected for PDF export")
                                                          .arg(root.deckPdfExporter ? root.deckPdfExporter.selectedDetectedSlideCount : 0)
                                                          .arg(root.deckPdfExporter ? root.deckPdfExporter.detectedSlides.length : 0)
                                                    : qsTr("Automatically detects unique slides from the screen-share video (ignores webcam & cursor)"))
                                                 : (root.optPdfSourceMode === "combined"
                                                    ? (root.isScreenshareOnly
                                                       ? qsTr("Combines auto-detected screen-share slides with your saved bookmarks chronologically")
                                                       : qsTr("Combines native slides/whiteboard pages with your saved bookmarks chronologically"))
                                                    : (root.hasNativeSlides
                                                       ? qsTr("Extracts every slide and whiteboard page shown during the class")
                                                       : qsTr("This screen-share recording has no native slides; use Auto-detect or Bookmarks"))))
                                        color: "#94a3b8"
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                }

                                RowLayout {
                                    spacing: 4
                                    enabled: !root.anyBusy

                                    Repeater {
                                        model: root.isScreenshareOnly
                                               ? [
                                                   { mode: "auto", label: qsTr("Auto-detect") },
                                                   { mode: "bookmarks", label: qsTr("Bookmarks") },
                                                   { mode: "combined", label: qsTr("Both") }
                                               ]
                                               : [
                                                   { mode: "native", label: qsTr("Slides") },
                                                   { mode: "bookmarks", label: qsTr("Bookmarks") },
                                                   { mode: "combined", label: qsTr("Both") }
                                               ]

                                        AppButton {
                                            required property var modelData
                                            compact: true
                                            active: root.optPdfSourceMode === modelData.mode
                                            text: modelData.label
                                            onClicked: root.optPdfSourceMode = modelData.mode
                                        }
                                    }
                                }
                            }

                            // Interactive screenshare crop region row (applies to detection & PDF export)
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: root.timelineEngine.hasScreenshare
                                spacing: 8

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: "#1e293b"
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Crop slide area (remove toolbars & taskbar)")
                                            color: "#f1f5f9"
                                            font.pixelSize: 12
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: root.hasPdfCrop
                                                  ? qsTr("Active crop: %1% × %2% — applied to both slide detection and exported PDF")
                                                        .arg(Math.round(root.optPdfCropRect.width * 100))
                                                        .arg(Math.round(root.optPdfCropRect.height * 100))
                                                  : qsTr("Full frame — select a region to remove browser toolbars, side margins, or the bottom taskbar")
                                            color: root.hasPdfCrop ? "#38bdf8" : "#94a3b8"
                                            font.pixelSize: 11
                                            wrapMode: Text.Wrap
                                        }
                                    }

                                    AppButton {
                                        compact: true
                                        visible: root.hasPdfCrop
                                        enabled: !root.anyBusy
                                        text: qsTr("Reset")
                                        onClicked: {
                                            root.optPdfCropRect = Qt.rect(0.0, 0.0, 1.0, 1.0)
                                            if (root.deckPdfExporter) {
                                                root.deckPdfExporter.clearDetectedSlides()
                                            }
                                        }
                                    }

                                    AppButton {
                                        compact: true
                                        active: root.hasPdfCrop
                                        enabled: root.timelineEngine.loaded
                                                 && !root.anyBusy
                                                 && Boolean(root.deckPdfExporter && root.deckPdfExporter.ffmpegAvailable)
                                        text: root.hasPdfCrop ? qsTr("Edit Crop Area...") : qsTr("Select Crop Area...")
                                        onClicked: {
                                            root.cropDialogOpen = true
                                        }
                                    }
                                }
                            }

                            // Phase 2: Automatic screenshare slide detection controls & preview strip
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: root.showScreenshareAutoControls
                                spacing: 10

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: "#1e293b"
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Detection sensitivity")
                                            color: "#f1f5f9"
                                            font.pixelSize: 12
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: root.optPdfSensitivity === "conservative"
                                                  ? qsTr("Fewer splits — best when instructor writes heavily on the same slide")
                                                  : (root.optPdfSensitivity === "sensitive"
                                                     ? qsTr("Catches subtle slide changes and small PDF scrolls")
                                                     : (root.optPdfSensitivity === "custom"
                                                        ? qsTr("Manual calibration — adjust change threshold, minimum duration, and scroll merging below")
                                                        : qsTr("Balanced automatic mode for PowerPoint, PDF, and OneNote lectures")))
                                            color: "#94a3b8"
                                            font.pixelSize: 11
                                            wrapMode: Text.Wrap
                                        }
                                    }

                                    RowLayout {
                                        spacing: 4
                                        enabled: !root.anyBusy

                                        Repeater {
                                            model: [
                                                { id: "conservative", label: qsTr("Conservative") },
                                                { id: "balanced", label: qsTr("Balanced") },
                                                { id: "sensitive", label: qsTr("Sensitive") },
                                                { id: "custom", label: qsTr("Custom") }
                                            ]

                                            AppButton {
                                                required property var modelData
                                                compact: true
                                                active: root.optPdfSensitivity === modelData.id
                                                text: modelData.label
                                                onClicked: {
                                                    if (modelData.id === "custom" && root.optPdfSensitivity !== "custom") {
                                                        if (root.optPdfSensitivity === "conservative") {
                                                            root.optPdfCustomChangePercent = 27
                                                            root.optPdfCustomMinDuration = 2.5
                                                            root.optPdfMergeSmallScrolls = true
                                                        } else if (root.optPdfSensitivity === "sensitive") {
                                                            root.optPdfCustomChangePercent = 14
                                                            root.optPdfCustomMinDuration = 1.5
                                                            root.optPdfMergeSmallScrolls = false
                                                        } else {
                                                            root.optPdfCustomChangePercent = 22
                                                            root.optPdfCustomMinDuration = 2.0
                                                            root.optPdfMergeSmallScrolls = true
                                                        }
                                                    }
                                                    if (root.optPdfSensitivity !== modelData.id) {
                                                        root.optPdfSensitivity = modelData.id
                                                        if (root.deckPdfExporter && root.hasScanForCurrentSession) {
                                                            root.deckPdfExporter.clearDetectedSlides()
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                // Manual Calibration Controls (shown when "Custom" sensitivity is selected)
                                Rectangle {
                                    Layout.fillWidth: true
                                    visible: root.isPdfCustomCalib
                                    implicitHeight: calibCol.implicitHeight + 16
                                    radius: 8
                                    color: "#090d16"
                                    border.width: 1
                                    border.color: "#1e293b"

                                    ColumnLayout {
                                        id: calibCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 8
                                        spacing: 8

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 1
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: qsTr("Slide change threshold")
                                                    color: "#e2e8f0"
                                                    font.pixelSize: 11
                                                }
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: qsTr("Lower catches smaller scrolls; higher only captures full page turns")
                                                    color: "#94a3b8"
                                                    font.pixelSize: 10
                                                    wrapMode: Text.Wrap
                                                }
                                            }

                                            RowLayout {
                                                spacing: 4
                                                LayoutMirroring.enabled: false
                                                LayoutMirroring.childrenInherit: false

                                                AppButton {
                                                    compact: true
                                                    enabled: !root.anyBusy && root.optPdfCustomChangePercent > 10
                                                    text: "-"
                                                    Accessible.name: qsTr("Decrease slide change threshold")
                                                    onClicked: { root.optPdfCustomChangePercent = Math.max(10, root.optPdfCustomChangePercent - 2); if (root.deckPdfExporter && root.hasScanForCurrentSession) root.deckPdfExporter.clearDetectedSlides() }
                                                }

                                                Label {
                                                    Layout.preferredWidth: 42
                                                    horizontalAlignment: Text.AlignHCenter
                                                    text: "⁦" + root.optPdfCustomChangePercent + "%⁩"
                                                    color: "#93c5fd"
                                                    font.family: "monospace"
                                                    font.pixelSize: 11
                                                    font.bold: true
                                                }

                                                AppButton {
                                                    compact: true
                                                    enabled: !root.anyBusy && root.optPdfCustomChangePercent < 44
                                                    text: "+"
                                                    Accessible.name: qsTr("Increase slide change threshold")
                                                    onClicked: { root.optPdfCustomChangePercent = Math.min(44, root.optPdfCustomChangePercent + 2); if (root.deckPdfExporter && root.hasScanForCurrentSession) root.deckPdfExporter.clearDetectedSlides() }
                                                }
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 1
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: qsTr("Minimum slide duration")
                                                    color: "#e2e8f0"
                                                    font.pixelSize: 11
                                                }
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: qsTr("Ignores brief page flips or fast scrolling shorter than this time")
                                                    color: "#94a3b8"
                                                    font.pixelSize: 10
                                                    wrapMode: Text.Wrap
                                                }
                                            }

                                            RowLayout {
                                                spacing: 4
                                                LayoutMirroring.enabled: false
                                                LayoutMirroring.childrenInherit: false

                                                AppButton {
                                                    compact: true
                                                    enabled: !root.anyBusy && root.optPdfCustomMinDuration > 1.0
                                                    text: "-"
                                                    Accessible.name: qsTr("Decrease minimum slide duration")
                                                    onClicked: { root.optPdfCustomMinDuration = Math.max(1.0, Math.round((root.optPdfCustomMinDuration - 0.5) * 10) / 10); if (root.deckPdfExporter && root.hasScanForCurrentSession) root.deckPdfExporter.clearDetectedSlides() }
                                                }

                                                Label {
                                                    Layout.preferredWidth: 42
                                                    horizontalAlignment: Text.AlignHCenter
                                                    text: "⁦" + root.optPdfCustomMinDuration.toFixed(1) + "s⁩"
                                                    color: "#93c5fd"
                                                    font.family: "monospace"
                                                    font.pixelSize: 11
                                                    font.bold: true
                                                }

                                                AppButton {
                                                    compact: true
                                                    enabled: !root.anyBusy && root.optPdfCustomMinDuration < 6.0
                                                    text: "+"
                                                    Accessible.name: qsTr("Increase minimum slide duration")
                                                    onClicked: { root.optPdfCustomMinDuration = Math.min(6.0, Math.round((root.optPdfCustomMinDuration + 0.5) * 10) / 10); if (root.deckPdfExporter && root.hasScanForCurrentSession) root.deckPdfExporter.clearDetectedSlides() }
                                                }
                                            }
                                        }

                                        OptionToggle {
                                            title: qsTr("Merge small vertical scrolls (PDF / OneNote)")
                                            subtitle: qsTr("Combines consecutive 1–3 line scrolls on the same page into the latest annotated view")
                                            checked: root.optPdfMergeSmallScrolls
                                            controlEnabled: !root.anyBusy
                                            onToggled: (v) => { root.optPdfMergeSmallScrolls = v; if (root.deckPdfExporter && root.hasScanForCurrentSession) root.deckPdfExporter.clearDetectedSlides() }
                                        }
                                    }
                                }

                                OptionToggle {
                                    title: qsTr("Remove duplicate slides (revisits)")
                                    subtitle: qsTr("Merges repeated slides and keeps the version with more handwriting or detail")
                                    checked: root.optPdfDeduplicate
                                    controlEnabled: !root.anyBusy
                                    onToggled: (v) => { root.optPdfDeduplicate = v; if (root.deckPdfExporter && root.hasScanForCurrentSession) root.deckPdfExporter.clearDetectedSlides() }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    Label {
                                        Layout.fillWidth: true
                                        text: root.anyScanning
                                              ? (root.deckPdfExporter ? root.deckPdfExporter.scanStageText : "")
                                              : (root.hasScanForCurrentSession
                                                 ? qsTr("Review detected slides below — uncheck any slide to skip it")
                                                 : qsTr("Scan video to preview and select slides, or click Start Export directly"))
                                        color: root.anyScanning ? "#93c5fd" : "#94a3b8"
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }

                                    AppButton {
                                        compact: true
                                        primary: !root.anyScanning && !root.hasScanForCurrentSession
                                        enabled: root.timelineEngine.loaded
                                                 && !root.anyExporting
                                                 && Boolean(root.deckPdfExporter && root.deckPdfExporter.ffmpegAvailable)
                                        text: root.anyScanning
                                              ? qsTr("Cancel Scan")
                                              : (root.hasScanForCurrentSession ? qsTr("Rescan Slides") : qsTr("Scan Slides"))
                                        onClicked: {
                                            if (!root.deckPdfExporter) {
                                                return
                                            }
                                            if (root.anyScanning) {
                                                root.deckPdfExporter.cancelScan()
                                            } else {
                                                root.deckPdfExporter.scanScreenshareSlides(
                                                    root.timelineEngine,
                                                    root.isPdfCustomCalib ? "balanced" : root.optPdfSensitivity,
                                                    root.optPdfDeduplicate,
                                                    root.isPdfCustomCalib ? (root.optPdfCustomChangePercent / 100.0) : -1.0,
                                                    root.isPdfCustomCalib ? root.optPdfCustomMinDuration : -1.0,
                                                    root.isPdfCustomCalib ? (root.optPdfMergeSmallScrolls ? 1 : 0) : -1,
                                                    root.optPdfCropRect
                                                )
                                            }
                                        }
                                    }
                                }

                                // Inline Scan Progress Bar
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    visible: root.anyScanning
                                    spacing: 4

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Item { Layout.fillWidth: true }
                                        Label {
                                            text: "⁦" + Math.round((root.deckPdfExporter ? root.deckPdfExporter.scanProgress : 0) * 100) + "%⁩"
                                            color: "#93c5fd"
                                            font.family: "monospace"
                                            font.pixelSize: 11
                                            font.bold: true
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 6
                                        radius: 3
                                        color: "#1e293b"
                                        LayoutMirroring.enabled: false
                                        LayoutMirroring.childrenInherit: false

                                        Rectangle {
                                            width: parent.width * Math.max(0.03, Math.min(1.0, root.deckPdfExporter ? root.deckPdfExporter.scanProgress : 0.0))
                                            height: parent.height
                                            radius: 3
                                            color: "#3b82f6"
                                            Behavior on width { NumberAnimation { duration: 150 } }
                                        }
                                    }
                                }

                                // Scan Error Banner
                                Rectangle {
                                    Layout.fillWidth: true
                                    visible: !root.anyScanning && Boolean(root.deckPdfExporter && root.deckPdfExporter.scanErrorMessage !== "")
                                    implicitHeight: scanErrLbl.implicitHeight + 12
                                    radius: 6
                                    color: "#2a1215"
                                    border.width: 1
                                    border.color: "#7f1d1d"

                                    Label {
                                        id: scanErrLbl
                                        anchors.fill: parent
                                        anchors.margins: 6
                                        text: root.deckPdfExporter ? root.deckPdfExporter.scanErrorMessage : ""
                                        color: "#fca5a5"
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                }

                                // Horizontal Thumbnail Preview Strip
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    visible: root.hasScanForCurrentSession && !root.anyScanning
                                    spacing: 6

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Detected slides (%1 / %2 selected)")
                                                  .arg(root.deckPdfExporter ? root.deckPdfExporter.selectedDetectedSlideCount : 0)
                                                  .arg(root.deckPdfExporter ? root.deckPdfExporter.detectedSlides.length : 0)
                                            color: "#cbd5e1"
                                            font.pixelSize: 11
                                            font.bold: true
                                        }

                                        AppButton {
                                            compact: true
                                            enabled: !root.anyBusy
                                            text: qsTr("Select All")
                                            onClicked: if (root.deckPdfExporter) root.deckPdfExporter.setAllDetectedSlidesSelected(true)
                                        }

                                        AppButton {
                                            compact: true
                                            enabled: !root.anyBusy
                                            text: qsTr("Select None")
                                            onClicked: if (root.deckPdfExporter) root.deckPdfExporter.setAllDetectedSlidesSelected(false)
                                        }
                                    }

                                    ListView {
                                        id: detectedStrip
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 118
                                        orientation: ListView.Horizontal
                                        spacing: 8
                                        clip: true
                                        boundsBehavior: Flickable.StopAtBounds
                                        model: root.deckPdfExporter ? root.deckPdfExporter.detectedSlides : []

                                        delegate: Rectangle {
                                            id: slideCard
                                            required property var modelData
                                            readonly property bool isChecked: Boolean(modelData.selected)
                                            readonly property bool consumesSpaceKey: true

                                            width: 144
                                            height: 112
                                            radius: 8
                                            activeFocusOnTab: !root.anyBusy
                                            color: isChecked ? "#101b30" : "#0b0f17"
                                            border.width: slideCard.activeFocus ? 2 : (isChecked ? 1.5 : 1)
                                            border.color: slideCard.activeFocus
                                                          ? "#93c5fd"
                                                          : (isChecked ? "#3b82f6" : "#1e293b")
                                            opacity: isChecked ? 1.0 : 0.55

                                            Accessible.role: Accessible.CheckBox
                                            Accessible.name: qsTr("Slide %1 at %2").arg(modelData.index + 1).arg(modelData.timeText)
                                            Accessible.description: isChecked ? qsTr("Included in PDF export") : qsTr("Excluded from PDF export")
                                            Accessible.checkable: true
                                            Accessible.checked: isChecked
                                            Accessible.focusable: !root.anyBusy
                                            Accessible.focused: slideCard.activeFocus

                                            Keys.onSpacePressed: (event) => {
                                                if (!root.anyBusy && root.deckPdfExporter) {
                                                    root.deckPdfExporter.toggleDetectedSlide(modelData.index)
                                                    event.accepted = true
                                                }
                                            }
                                            Keys.onReturnPressed: (event) => {
                                                if (!root.anyBusy && root.deckPdfExporter) {
                                                    root.deckPdfExporter.toggleDetectedSlide(modelData.index)
                                                    event.accepted = true
                                                }
                                            }
                                            Keys.onEnterPressed: (event) => {
                                                if (!root.anyBusy && root.deckPdfExporter) {
                                                    root.deckPdfExporter.toggleDetectedSlide(modelData.index)
                                                    event.accepted = true
                                                }
                                            }

                                            ColumnLayout {
                                                anchors.fill: parent
                                                anchors.margins: 4
                                                spacing: 3

                                                Item {
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true

                                                    Rectangle {
                                                        anchors.fill: parent
                                                        radius: 5
                                                        color: "#020617"
                                                        clip: true

                                                        Image {
                                                            anchors.fill: parent
                                                            source: slideCard.modelData.thumbnailUrl || ""
                                                            fillMode: Image.PreserveAspectFit
                                                            asynchronous: true
                                                            cache: false
                                                            Accessible.ignored: true
                                                        }

                                                        Rectangle {
                                                            anchors.top: parent.top
                                                            anchors.right: parent.right
                                                            anchors.margins: 4
                                                            width: 18
                                                            height: 18
                                                            radius: 4
                                                            color: slideCard.isChecked ? "#2563eb" : "#0f172a"
                                                            border.width: 1
                                                            border.color: slideCard.isChecked ? "#60a5fa" : "#475569"

                                                            Label {
                                                                anchors.centerIn: parent
                                                                text: slideCard.isChecked ? "✓" : ""
                                                                color: "#ffffff"
                                                                font.pixelSize: 11
                                                                font.bold: true
                                                                Accessible.ignored: true
                                                            }
                                                        }
                                                    }
                                                }

                                                RowLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 4

                                                    Label {
                                                        text: "#" + (slideCard.modelData.index + 1)
                                                        color: "#cbd5e1"
                                                        font.pixelSize: 10
                                                        font.bold: true
                                                    }

                                                    Item { Layout.fillWidth: true }

                                                    Label {
                                                        text: "⁦" + modelData.timeText + "⁩"
                                                        color: "#94a3b8"
                                                        font.family: "monospace"
                                                        font.pixelSize: 10
                                                    }
                                                }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                enabled: !root.anyBusy
                                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                                onClicked: {
                                                    slideCard.forceActiveFocus(Qt.MouseFocusReason)
                                                    if (root.deckPdfExporter) {
                                                        root.deckPdfExporter.toggleDetectedSlide(modelData.index)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Production Post-Processing Controls (Document Enhancement & Scroll Stitching)
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: root.timelineEngine.hasScreenshare && root.optPdfSourceMode !== "native"
                                spacing: 10

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: "#1e293b"
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Document enhancement")
                                            color: "#f1f5f9"
                                            font.pixelSize: 12
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: root.optPdfEnhancementMode === "crisp"
                                                  ? qsTr("Whitens paper background and sharpens handwriting while preserving colored pens & highlights")
                                                  : (root.optPdfEnhancementMode === "print_bw"
                                                     ? qsTr("High-contrast monochrome optimized for crisp laser printing (inverts dark slides)")
                                                     : qsTr("Keeps raw captured video frames unchanged"))
                                            color: "#94a3b8"
                                            font.pixelSize: 11
                                            wrapMode: Text.Wrap
                                        }
                                    }

                                    RowLayout {
                                        spacing: 4
                                        enabled: !root.anyBusy

                                        Repeater {
                                            model: [
                                                { id: "original", label: qsTr("Original") },
                                                { id: "crisp", label: qsTr("Crisp") },
                                                { id: "print_bw", label: qsTr("Print B&W") }
                                            ]

                                            AppButton {
                                                required property var modelData
                                                compact: true
                                                active: root.optPdfEnhancementMode === modelData.id
                                                text: modelData.label
                                                onClicked: root.optPdfEnhancementMode = modelData.id
                                            }
                                        }
                                    }
                                }

                                OptionToggle {
                                    title: qsTr("Stitch scrolling pages & remove overlap")
                                    subtitle: qsTr("Detects vertical overlaps between consecutive PDF or OneNote captures, merges them seamlessly, and splits on whitespace")
                                    checked: root.optPdfStitchScrolling
                                    controlEnabled: !root.anyBusy
                                    onToggled: (v) => root.optPdfStitchScrolling = v
                                }
                            }

                            OptionToggle {
                                visible: root.hasNativeSlides
                                title: qsTr("Include instructor handwriting & annotations")
                                subtitle: qsTr("Captures completed whiteboard strokes on each slide; turn off for clean original slides")
                                checked: root.optPdfIncludeAnnotations
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => root.optPdfIncludeAnnotations = v
                            }

                            OptionToggle {
                                title: qsTr("Include slide title, timestamp & page number")
                                subtitle: qsTr("Adds a subtle footer bar at the bottom of every PDF page")
                                checked: root.optPdfIncludeFooter
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => root.optPdfIncludeFooter = v
                            }

                            OptionToggle {
                                visible: root.hasNativeSlides
                                title: qsTr("Dark whiteboard background")
                                subtitle: qsTr("Off uses white paper background (recommended for printing)")
                                checked: root.optPdfDarkBoard
                                controlEnabled: !root.anyExporting
                                onToggled: (v) => root.optPdfDarkBoard = v
                            }

                            OptionToggle {
                                visible: Boolean(root.transcriptEngine && root.transcriptEngine.hasTranscript)
                                title: qsTr("Also save slide-aligned Markdown Study Pack (.md)")
                                subtitle: qsTr("Saves a companion _study.md file aligned 1-to-1 with each exported PDF page for NotebookLM / AI")
                                checked: root.optPdfExportStudyPack
                                controlEnabled: !root.anyBusy
                                onToggled: (v) => {
                                    root.pdfStudyPackDirty = true
                                    root.optPdfExportStudyPack = v
                                }
                            }
                        }
                    }

                    // Output file path
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Label {
                            text: qsTr("Output file path:")
                            color: "#cbd5e1"
                            font.pixelSize: 12
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 34
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: false
                                radius: 8
                                color: "#0b0e14"
                                border.width: 1
                                border.color: "#1e293b"

                                Label {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    verticalAlignment: Text.AlignVCenter
                                    text: root.effectiveOutputPath
                                    color: "#94a3b8"
                                    font.family: "monospace"
                                    font.pixelSize: 11
                                    elide: Text.ElideMiddle
                                }
                            }

                            AppButton {
                                compact: true
                                enabled: !root.anyBusy
                                text: qsTr("Change Path")
                                onClicked: saveFileDialog.open()
                            }
                        }
                    }

                    // Live Progress Card
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.activeExporting
                        implicitHeight: progCol.implicitHeight + 24
                        radius: 10
                        color: "#0f172a"
                        border.width: 1
                        border.color: "#2563eb"

                        ColumnLayout {
                            id: progCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 8

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Label {
                                    Layout.fillWidth: true
                                    text: root.activeStageText
                                    color: "#f8fafc"
                                    font.pixelSize: 12
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    visible: !root.isPdfPreset && root.exporter.speedText !== ""
                                    text: qsTr("Speed: %1").arg(root.exporter.speedText)
                                    color: "#60a5fa"
                                    font.pixelSize: 11
                                }

                                Label {
                                    visible: !root.isPdfPreset && root.exporter.etaText !== ""
                                    text: qsTr("Remaining: %1").arg(root.exporter.etaText)
                                    color: "#94a3b8"
                                    font.pixelSize: 11
                                }

                                Label {
                                    text: "\u2066" + Math.round(root.activeProgress * 100) + "%\u2069"
                                    color: "#93c5fd"
                                    font.family: "monospace"
                                    font.pixelSize: 12
                                    font.bold: true
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 8
                                radius: 4
                                color: "#1e293b"
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: false

                                Rectangle {
                                    width: parent.width * Math.max(0.02, Math.min(1.0, root.activeProgress))
                                    height: parent.height
                                    radius: 4
                                    color: "#3b82f6"
                                    Behavior on width { NumberAnimation { duration: 180 } }
                                }
                            }
                        }
                    }

                    // Completion Card
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.activeCompleted && !root.activeExporting
                        implicitHeight: doneCol.implicitHeight + 24
                        radius: 10
                        color: "#052e16"
                        border.width: 1
                        border.color: "#15803d"

                        ColumnLayout {
                            id: doneCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 8

                            Label {
                                Layout.fillWidth: true
                                text: root.isPdfPreset && root.deckPdfExporter
                                      ? qsTr("PDF export completed (%1 slides, size: %2)")
                                            .arg(root.deckPdfExporter.exportedSlideCount)
                                            .arg(root.activeOutputSizeText)
                                      : qsTr("Export completed (size: %1)").arg(root.activeOutputSizeText)
                                color: "#86efac"
                                font.pixelSize: 13
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: root.isPdfPreset && Boolean(root.deckPdfExporter && root.deckPdfExporter.lastExportedStudyPath !== "")
                                text: qsTr("Companion slide-aligned Study Pack (.md) saved in the same folder.")
                                color: "#bbf7d0"
                                font.pixelSize: 11
                                wrapMode: Text.Wrap
                            }

                            RowLayout {
                                spacing: 8

                                AppButton {
                                    compact: true
                                    primary: true
                                    text: qsTr("Open Output Folder")
                                    onClicked: {
                                        if (root.isPdfPreset && root.deckPdfExporter) {
                                            root.deckPdfExporter.openOutputFolder()
                                        } else {
                                            root.exporter.openOutputFolder()
                                        }
                                    }
                                }

                                AppButton {
                                    compact: true
                                    text: root.isPdfPreset ? qsTr("Open Exported PDF") : qsTr("Play Exported File")
                                    onClicked: {
                                        if (root.isPdfPreset && root.deckPdfExporter) {
                                            root.deckPdfExporter.openOutputFile()
                                        } else {
                                            root.exporter.openOutputFile()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Footer
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 54
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 16
                    color: "#131926"
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 1
                    color: "#1e2636"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 10

                    AppButton {
                        visible: root.activeExporting
                        compact: true
                        text: qsTr("Cancel Export")
                        onClicked: {
                            if (root.isPdfPreset && root.deckPdfExporter) {
                                root.deckPdfExporter.cancelExport()
                            } else {
                                root.exporter.cancelExport()
                            }
                        }
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        primary: true
                        visible: !root.activeExporting
                        enabled: root.timelineEngine.loaded
                                 && !root.anyBusy
                                 && (root.isPdfPreset
                                     ? (root.deckPdfExporter !== null
                                        && (root.pdfPreviewCount > 0 || root.pdfCanAutoScanOnExport)
                                        && (!root.pdfNeedsFfmpeg || root.deckPdfExporter.ffmpegAvailable))
                                     : (root.exporter.ffmpegAvailable && root.trimRangeValid))
                        text: root.activeCompleted ? qsTr("Export Again") : qsTr("Start Export")
                        onClicked: {
                            if (root.isPdfPreset && root.deckPdfExporter) {
                                root.deckPdfExporter.startExport(
                                    root.timelineEngine,
                                    root.appSettings,
                                    root.effectiveOutputPath,
                                    root.optPdfSourceMode,
                                    root.optPdfIncludeAnnotations,
                                    root.optPdfIncludeFooter,
                                    root.optPdfDarkBoard,
                                    root.isPdfCustomCalib ? "balanced" : root.optPdfSensitivity,
                                    root.optPdfDeduplicate,
                                    root.isPdfCustomCalib ? (root.optPdfCustomChangePercent / 100.0) : -1.0,
                                    root.isPdfCustomCalib ? root.optPdfCustomMinDuration : -1.0,
                                    root.isPdfCustomCalib ? (root.optPdfMergeSmallScrolls ? 1 : 0) : -1,
                                    root.optPdfCropRect,
                                    root.optPdfEnhancementMode,
                                    root.optPdfStitchScrolling,
                                    true,
                                    root.transcriptEngine ? root.transcriptEngine.model : null,
                                    root.optPdfExportStudyPack && Boolean(root.transcriptEngine && root.transcriptEngine.hasTranscript),
                                    true,
                                    Boolean(root.timelineEngine && root.timelineEngine.chatModel && root.timelineEngine.chatModel.totalCount > 0),
                                    root.appSettings ? root.appSettings.uiLanguage : "fa"
                                )
                            } else {
                                root.exporter.startExport(
                                    root.timelineEngine,
                                    root.effectiveOutputPath,
                                    root.selectedPreset,
                                    root.optVoiceEnhanceMode,
                                    root.optIncludeChat,
                                    root.optDarkBoard,
                                    root.optFollowPdfZoom,
                                    root.optIncludeSpeechSubtitles && !root.isAudioPreset,
                                    root.transcriptEngine,
                                    root.optTrimRange ? root.parsedTrimStartSec : 0.0,
                                    root.optTrimRange ? root.parsedTrimEndSec : 0.0,
                                    root.isAudioPreset && (root.selectedPreset === "audio_review" || root.optTrimSilence),
                                    root.isAudioPreset ? "off" : root.optWebcamLayout
                                )
                            }
                        }
                    }
                }
            }
        }
    }

    Loader {
        id: slideCropLoader
        anchors.fill: parent
        z: 20
        active: root.cropDialogOpen && root.deckPdfExporter !== null

        sourceComponent: SlideCropDialog {
            deckPdfExporter: root.deckPdfExporter
            timelineEngine: root.timelineEngine
            Component.onCompleted: openWithCrop(root.optPdfCropRect)
            onCropApplied: (newRect) => {
                const changed = Math.abs(newRect.x - root.optPdfCropRect.x) > 0.002
                                || Math.abs(newRect.y - root.optPdfCropRect.y) > 0.002
                                || Math.abs(newRect.width - root.optPdfCropRect.width) > 0.002
                                || Math.abs(newRect.height - root.optPdfCropRect.height) > 0.002
                root.optPdfCropRect = newRect
                if (changed && root.deckPdfExporter) {
                    root.deckPdfExporter.clearDetectedSlides()
                }
            }
            onClosed: {
                root.cropDialogOpen = false
            }
        }
    }
}
