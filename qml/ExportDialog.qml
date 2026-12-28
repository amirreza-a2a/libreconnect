import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property VideoExporter exporter
    required property TimelineEngine timelineEngine
    required property AppSettings appSettings
    property var deepFilterManager: null
    property var transcriptEngine: null
    required property WebSessionManager webSession

    signal closed()

    property string selectedPreset: "telegram" // "telegram" | "hd" | "audio"
    property int optVoiceEnhanceMode: appSettings.defaultVoiceEnhanceMode
    property bool optIncludeChat: timelineEngine.chatModel.totalCount > 0
    property bool speechSubtitlesDirty: false
    property bool optIncludeSpeechSubtitles: Boolean(transcriptEngine && transcriptEngine.hasTranscript && !transcriptEngine.transcribing)

    Connections {
        target: root.transcriptEngine
        enabled: root.transcriptEngine !== null
        function onStateChanged() {
            if (!root.speechSubtitlesDirty && root.transcriptEngine) {
                root.optIncludeSpeechSubtitles = root.transcriptEngine.hasTranscript && !root.transcriptEngine.transcribing
            }
        }
    }
    property bool optDarkBoard: appSettings.defaultDarkBoard
    property bool optFollowPdfZoom: appSettings.defaultFollowPdfZoom
    property string customOutputPath: ""

    readonly property bool isAudioPreset: root.selectedPreset === "audio"
    readonly property string effectiveOutputPath: {
        if ((root.exporter.exporting || root.exporter.completed) && root.exporter.outputFilePath !== "") {
            return root.exporter.outputFilePath
        }
        if (root.customOutputPath !== "") {
            return root.customOutputPath
        }
        return root.exporter.suggestOutputPath(root.timelineEngine, root.webSession.downloadsDir, root.selectedPreset)
    }

    function selectPreset(pid) {
        if (root.exporter.exporting) {
            return
        }
        root.selectedPreset = pid
        if (root.customOutputPath !== "") {
            const wantExt = (pid === "audio") ? ".m4a" : ".mp4"
            root.customOutputPath = root.customOutputPath.replace(/\.(mp4|m4a)$/i, "") + wantExt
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
    Accessible.name: qsTr("Export Video & Audio for Sharing")
    function focusPrimaryControl() { closeExportBtn.forceActiveFocus(Qt.TabFocusReason) }
    Component.onCompleted: if (visible) Qt.callLater(root.focusPrimaryControl)
    onVisibleChanged: if (visible) Qt.callLater(root.focusPrimaryControl)

    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (!root.exporter.exporting) {
                root.closed()
            }
        }
    }

    FileDialog {
        id: saveFileDialog
        fileMode: FileDialog.SaveFile
        title: qsTr("Choose Export Destination")
        nameFilters: root.isAudioPreset
                     ? [qsTr("M4A audio (*.m4a)"), qsTr("All files (*)")]
                     : [qsTr("MP4 video (*.mp4)"), qsTr("All files (*)")]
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
        activeFocusOnTab: !root.exporter.exporting
        Layout.fillWidth: true
        implicitHeight: pcol.implicitHeight + 20
        radius: 10
        color: isSelected ? "#172554" : (pArea.containsMouse ? "#151c2b" : "#0d121c")
        border.width: pcard.activeFocus ? 2 : (isSelected ? 1.5 : 1)
        border.color: pcard.activeFocus ? "#93c5fd" : (isSelected ? "#3b82f6" : "#1e293b")
        opacity: root.exporter.exporting && !isSelected ? 0.5 : 1.0

        Accessible.role: Accessible.RadioButton
        Accessible.name: pcard.title + ", " + pcard.badge
        Accessible.description: pcard.desc
        Accessible.checkable: true
        Accessible.checked: pcard.isSelected
        Accessible.focusable: !root.exporter.exporting
        Accessible.focused: pcard.activeFocus

        Keys.onSpacePressed: (event) => {
            if (!root.exporter.exporting) {
                root.selectPreset(pcard.presetId)
                event.accepted = true
            }
        }
        Keys.onReturnPressed: (event) => {
            if (!root.exporter.exporting) {
                root.selectPreset(pcard.presetId)
                event.accepted = true
            }
        }
        Keys.onEnterPressed: (event) => {
            if (!root.exporter.exporting) {
                root.selectPreset(pcard.presetId)
                event.accepted = true
            }
        }

        MouseArea {
            id: pArea
            anchors.fill: parent
            hoverEnabled: true
            enabled: !root.exporter.exporting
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
        height: Math.min(parent.height - 40, 670)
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
                            text: qsTr("Export Video & Audio for Sharing")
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
                        text: root.exporter.exporting ? qsTr("Hide") : qsTr("Close")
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
                        visible: !root.exporter.ffmpegAvailable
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
                        visible: root.exporter.errorMessage !== ""
                        implicitHeight: errLbl.implicitHeight + 16
                        radius: 8
                        color: "#2a1215"
                        border.width: 1
                        border.color: "#7f1d1d"

                        Label {
                            id: errLbl
                            anchors.fill: parent
                            anchors.margins: 8
                            text: root.exporter.errorMessage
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
                    }

                    // Options card
                    Rectangle {
                        Layout.fillWidth: true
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
                                        enabled: !root.exporter.exporting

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

                            OptionToggle {
                                visible: !root.isAudioPreset && root.timelineEngine.chatModel.totalCount > 0
                                title: qsTr("Include class chat as soft subtitles (%1 messages)").arg(root.timelineEngine.chatModel.totalCount)
                                subtitle: qsTr("Viewers can toggle class chat on or off in Telegram or VLC")
                                checked: root.optIncludeChat
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => root.optIncludeChat = v
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && Boolean(root.transcriptEngine && root.transcriptEngine.hasTranscript)
                                title: qsTr("Include speech subtitles (TinyASR)")
                                subtitle: (root.transcriptEngine && root.transcriptEngine.transcribing)
                                          ? qsTr("Transcription is still running — exported subtitles will be partial")
                                          : qsTr("Adds an optional Persian/English spoken subtitle track")
                                checked: root.optIncludeSpeechSubtitles
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => {
                                    root.speechSubtitlesDirty = true
                                    root.optIncludeSpeechSubtitles = v
                                }
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && !root.timelineEngine.hasScreenshare && root.timelineEngine.whiteboardEngine.hasContent
                                title: qsTr("Follow instructor's PDF zoom and pan")
                                subtitle: qsTr("Shows the exact region of the slides the instructor zoomed into")
                                checked: root.optFollowPdfZoom
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => root.optFollowPdfZoom = v
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && !root.timelineEngine.hasScreenshare && root.timelineEngine.whiteboardEngine.hasContent
                                title: qsTr("Dark whiteboard theme (chalkboard)")
                                subtitle: qsTr("Easier on the eyes in low light; whiteboard strokes stay readable")
                                checked: root.optDarkBoard
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => root.optDarkBoard = v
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
                                enabled: !root.exporter.exporting
                                text: qsTr("Change Path")
                                onClicked: saveFileDialog.open()
                            }
                        }
                    }

                    // Live Progress Card
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.exporter.exporting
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
                                    text: root.exporter.stageText
                                    color: "#f8fafc"
                                    font.pixelSize: 12
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    visible: root.exporter.speedText !== ""
                                    text: qsTr("Speed: %1").arg(root.exporter.speedText)
                                    color: "#60a5fa"
                                    font.pixelSize: 11
                                }

                                Label {
                                    visible: root.exporter.etaText !== ""
                                    text: qsTr("Remaining: %1").arg(root.exporter.etaText)
                                    color: "#94a3b8"
                                    font.pixelSize: 11
                                }

                                Label {
                                    text: "\u2066" + Math.round(root.exporter.progress * 100) + "%\u2069"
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
                                    width: parent.width * Math.max(0.02, Math.min(1.0, root.exporter.progress))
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
                        visible: root.exporter.completed && !root.exporter.exporting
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
                                text: qsTr("Export completed (size: %1)").arg(root.exporter.outputSizeText)
                                color: "#86efac"
                                font.pixelSize: 13
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            RowLayout {
                                spacing: 8

                                AppButton {
                                    compact: true
                                    primary: true
                                    text: qsTr("Open Output Folder")
                                    onClicked: root.exporter.openOutputFolder()
                                }

                                AppButton {
                                    compact: true
                                    text: qsTr("Play Exported File")
                                    onClicked: root.exporter.openOutputFile()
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
                        visible: root.exporter.exporting
                        compact: true
                        text: qsTr("Cancel Export")
                        onClicked: root.exporter.cancelExport()
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        primary: true
                        visible: !root.exporter.exporting
                        enabled: root.exporter.ffmpegAvailable && root.timelineEngine.loaded
                        text: root.exporter.completed ? qsTr("Export Again") : qsTr("Start Export")
                        onClicked: {
                            root.exporter.startExport(
                                root.timelineEngine,
                                root.effectiveOutputPath,
                                root.selectedPreset,
                                root.optVoiceEnhanceMode,
                                root.optIncludeChat,
                                root.optDarkBoard,
                                root.optFollowPdfZoom,
                                root.optIncludeSpeechSubtitles && !root.isAudioPreset,
                                root.transcriptEngine
                            )
                        }
                    }
                }
            }
        }
    }
}
