import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property TranscriptEngine transcriptEngine
    required property TinyAsrManager tinyAsrManager
    required property TimelineEngine timelineEngine
    required property AppSettings appSettings
    property DeckPdfExporter deckPdfExporter: null
    property AiPromptStore promptStore: null

    readonly property bool isRtl: Qt.application.layoutDirection === Qt.RightToLeft
    property int promptListRevision: 0
    property string autoSavedFilePath: ""
    property string autoSavedFileName: ""
    property int autoSavedTokens: 0
    property string lastDispatchedPromptId: ""

    readonly property string effectivePromptLang: root.promptStore
        ? root.promptStore.resolveEffectiveLanguage(root.appSettings ? root.appSettings.uiLanguage : "fa")
        : (root.appSettings ? root.appSettings.uiLanguage : "fa")

    readonly property var aiPromptEntries: {
        const _rev = root.promptListRevision
        const _lang = root.effectivePromptLang
        if (root.promptStore) {
            return root.promptStore.promptsForLanguage(_lang)
        }
        return [
            { id: "notes", title: qsTr("Structured Lecture Notes"), subtitle: qsTr("Clean headings, LaTeX equations & fixed terms"), isBuiltIn: true, isModified: false },
            { id: "summary", title: qsTr("Quick Summary & Timeline"), subtitle: qsTr("1-page overview + timestamped topic map"), isBuiltIn: true, isModified: false },
            { id: "exam", title: qsTr("Exam Hints & Practice Questions"), subtitle: qsTr("Emphasized traps + conceptual & problem Q&A"), isBuiltIn: true, isModified: false },
            { id: "formulas", title: qsTr("Formula Sheet & Glossary"), subtitle: qsTr("Equations, units & bilingual terminology"), isBuiltIn: true, isModified: false },
            { id: "anki", title: qsTr("Anki Flashcards (TSV)"), subtitle: qsTr("Ready-to-import active recall cards"), isBuiltIn: true, isModified: false },
            { id: "quarto", title: qsTr("Quarto / XeLaTeX Booklet (.qmd)"), subtitle: qsTr("Ready-to-compile .qmd with YAML, callouts & LaTeX"), isBuiltIn: true, isModified: false },
            { id: "bilingual", title: qsTr("Bilingual Study & Terminology"), subtitle: qsTr("Academic adaptation preserving exact technical terms"), isBuiltIn: true, isModified: false }
        ]
    }

    function formatCompactTokens(tokens) {
        if (tokens >= 1000) {
            return (tokens / 1000.0).toFixed(1) + "k"
        }
        return String(tokens)
    }

    function runAiPrompt(promptId, forceClipboard) {
        const res = root.transcriptEngine.model.dispatchAiPrompt(
            promptId,
            root.timelineEngine,
            root.promptStore,
            root.includeTimestampsInExport,
            root.includeChatInExport && root.availableChatCount > 0,
            root.appSettings ? root.appSettings.uiLanguage : "fa",
            root.appSettings,
            root.deckPdfExporter,
            root.groupBySlidesInExport && root.availableSlideCount > 0,
            Boolean(forceClipboard)
        )
        if (!res || !res.ok) {
            return
        }
        root.lastDispatchedPromptId = promptId
        const tokStr = root.formatCompactTokens(Number(res.estimatedTokens || 0))
        if (res.mode === "file") {
            root.autoSavedFilePath = res.savedFilePath || ""
            root.autoSavedFileName = res.savedFileName || ""
            root.autoSavedTokens = Number(res.estimatedTokens || 0)
            root.showToast(qsTr("Saved study pack (~%1 tokens) & copied prompt.").arg(tokStr))
        } else {
            root.autoSavedFilePath = ""
            root.autoSavedFileName = ""
            root.autoSavedTokens = 0
            root.showToast(qsTr("Copied (%1 words · ~%2 tokens).").arg(Number(res.wordCount || 0)).arg(tokStr))
        }
    }
    property bool autoScroll: true
    property string toastText: ""
    property bool includeTimestampsInExport: true
    property bool includeChatInExport: true
    property bool groupBySlidesInExport: true
    property int slideAlignmentRevision: 0
    readonly property int availableChatCount: (root.timelineEngine && root.timelineEngine.chatModel)
                                              ? root.timelineEngine.chatModel.totalCount
                                              : 0
    readonly property int availableSlideCount: {
        const _rev = root.slideAlignmentRevision
        const _arch = root.timelineEngine ? root.timelineEngine.archivePath : ""
        if (!root.transcriptEngine || !root.timelineEngine || !root.timelineEngine.loaded) {
            return 0
        }
        return root.transcriptEngine.model.countAlignmentSlides(
            root.timelineEngine,
            root.appSettings,
            root.deckPdfExporter
        )
    }

    signal seekToRecordingTime(double recordingSec)
    signal managePromptsRequested()

    color: "#0f131d"

    Timer {
        id: toastTimer
        interval: 2600
        onTriggered: root.toastText = ""
    }

    function showToast(msg) {
        root.toastText = msg
        toastTimer.restart()
    }

    Connections {
        target: root.promptStore
        enabled: root.promptStore !== null
        function onPromptsChanged() {
            root.promptListRevision += 1
        }
        function onSettingsChanged() {
            root.promptListRevision += 1
        }
    }

    Connections {
        target: root.deckPdfExporter
        enabled: root.deckPdfExporter !== null
        function onStudySlidesChanged() {
            root.slideAlignmentRevision += 1
        }
    }

    Connections {
        target: root.transcriptEngine.model
        function onSearchQueryChanged() {
            if (searchField.text.trim() !== root.transcriptEngine.model.searchQuery) {
                searchField.text = root.transcriptEngine.model.searchQuery
            }
        }
    }

    FileDialog {
        id: srtSaveDialog
        title: qsTr("Export Speech Subtitles (.srt)")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "srt"
        nameFilters: [qsTr("SubRip Subtitles (*.srt)")]
        onAccepted: {
            const ok = root.transcriptEngine.model.exportSrt(
                selectedFile.toString(),
                root.timelineEngine ? root.timelineEngine.totalDuration : 0.0
            )
            root.showToast(ok ? qsTr("SRT subtitles saved.") : qsTr("Failed to save SRT file."))
        }
    }

    FileDialog {
        id: txtSaveDialog
        title: qsTr("Export Transcript Text (.txt)")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "txt"
        nameFilters: [qsTr("Plain Text (*.txt)")]
        onAccepted: {
            const ok = root.transcriptEngine.model.exportPlainText(selectedFile.toString())
            root.showToast(ok ? qsTr("Transcript text saved.") : qsTr("Failed to save text file."))
        }
    }

    FileDialog {
        id: mdSaveDialog
        title: qsTr("Export Study Pack (.md)")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "md"
        nameFilters: ["Markdown (*.md)"]
        onAccepted: {
            const ok = root.transcriptEngine.model.exportMarkdown(
                selectedFile.toString(),
                root.timelineEngine,
                root.includeTimestampsInExport,
                root.includeChatInExport && root.availableChatCount > 0,
                root.appSettings ? root.appSettings.uiLanguage : "fa",
                root.appSettings,
                root.deckPdfExporter,
                root.groupBySlidesInExport && root.availableSlideCount > 0
            )
            root.showToast(ok ? qsTr("Markdown study pack saved.") : qsTr("Failed to save Markdown file."))
        }
    }

    Connections {
        target: root.transcriptEngine.model
        function onActiveIndexChanged() {
            if (root.autoScroll && root.transcriptEngine.model.activeIndex >= 0) {
                transcriptList.positionViewAtIndex(root.transcriptEngine.model.activeIndex, ListView.Contain)
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 46
            color: "#131926"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                Label {
                    text: qsTr("Transcript")
                    font.bold: true
                    font.pixelSize: 14
                    color: "#f8fafc"
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    visible: root.transcriptEngine.hasTranscript
                    radius: 10
                    color: "#1b2436"
                    implicitWidth: wordCountLabel.implicitWidth + 14
                    implicitHeight: 22

                    Label {
                        id: wordCountLabel
                        anchors.centerIn: parent
                        text: qsTr("%1 words").arg(root.transcriptEngine.model.wordCount)
                        color: "#93c5fd"
                        font.pixelSize: 11
                    }
                }

                AppButton {
                    compact: true
                    visible: root.transcriptEngine.hasTranscript
                    text: root.appSettings.showSpeechSubtitles ? qsTr("CC On") : qsTr("CC Off")
                    Accessible.name: qsTr("Live speech subtitles")
                    Accessible.checkable: true
                    Accessible.checked: root.appSettings.showSpeechSubtitles
                    primary: root.appSettings.showSpeechSubtitles
                    onClicked: root.appSettings.showSpeechSubtitles = !root.appSettings.showSpeechSubtitles
                }
            }
        }

        // Divider
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: "#1e293b"
        }

        // Search bar (visible when transcript exists)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            visible: root.transcriptEngine.hasTranscript
            color: "#111725"

            Rectangle {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                anchors.topMargin: 6
                anchors.bottomMargin: 6
                radius: 8
                color: "#0b0e14"
                border.width: 1
                border.color: searchField.activeFocus ? "#3b82f6" : "#1e293b"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 4

                    TextInput {
                        id: searchField
                        Layout.fillWidth: true
                        activeFocusOnTab: true
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Search transcript")
                        color: "#e2e8f0"
                        selectionColor: "#2563eb"
                        selectedTextColor: "#ffffff"
                        font.pixelSize: 12
                        clip: true
                        onTextChanged: root.transcriptEngine.model.searchQuery = text

                        Text {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("Search transcript...")
                            color: "#64748b"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            visible: searchField.text === "" && !searchField.activeFocus
                        }
                    }

                    AppButton {
                        compact: true
                        implicitHeight: 22
                        leftPadding: 6
                        rightPadding: 6
                        visible: searchField.text.length > 0
                        text: "✕"
                        Accessible.name: qsTr("Clear")
                        onClicked: {
                            searchField.text = ""
                            searchField.focus = false
                            root.transcriptEngine.model.searchQuery = ""
                        }
                    }
                }
            }
        }

        // Main content area
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // State 1: Unsupported build (compiled without Rust/TinyASR)
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: !root.tinyAsrManager.supported
                spacing: 10

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Offline transcription is not enabled in this build.")
                    color: "#94a3b8"
                    font.pixelSize: 13
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
            }

            // State 2: Supported, model not downloaded yet (or downloading)
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: root.tinyAsrManager.supported && !root.tinyAsrManager.installed && !root.transcriptEngine.hasTranscript
                spacing: 10

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Offline Speech-to-Text (TinyASR)")
                    color: "#f8fafc"
                    font.bold: true
                    font.pixelSize: 14
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    text: root.appSettings.tinyAsrModel === "fa"
                          ? qsTr("Download the ~38 MB on-device Persian-only model once to generate searchable transcripts and SRT subtitles completely offline.")
                          : qsTr("Download the ~33 MB on-device Persian + English model once to generate searchable transcripts and SRT subtitles completely offline.")
                    color: "#94a3b8"
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 8

                    AppButton {
                        compact: true
                        primary: true
                        visible: !root.tinyAsrManager.downloading
                        text: root.appSettings.tinyAsrModel === "fa"
                              ? qsTr("Download Model (~38 MB)")
                              : qsTr("Download Model (~33 MB)")
                        onClicked: root.tinyAsrManager.install(root.appSettings.tinyAsrModel)
                    }

                    AppButton {
                        compact: true
                        visible: root.tinyAsrManager.downloading
                        text: qsTr("Cancel")
                        onClicked: root.tinyAsrManager.cancelInstall()
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    visible: root.tinyAsrManager.downloading
                    spacing: 4

                    Label {
                        Layout.fillWidth: true
                        text: root.tinyAsrManager.statusText
                        color: "#93c5fd"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 6
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: false
                        radius: 3
                        color: "#1e293b"

                        Rectangle {
                            width: parent.width * Math.max(0.02, Math.min(1.0, root.tinyAsrManager.progress))
                            height: parent.height
                            radius: 3
                            color: "#3b82f6"
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: root.tinyAsrManager.errorMessage !== ""
                    text: root.tinyAsrManager.errorMessage
                    color: "#fca5a5"
                    font.pixelSize: 11
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
            }

            // State 3: Model installed, no transcript yet, not transcribing
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: root.tinyAsrManager.supported
                         && root.tinyAsrManager.installed
                         && !root.transcriptEngine.hasTranscript
                         && !root.transcriptEngine.transcribing
                spacing: 10

                Label {
                    Layout.fillWidth: true
                    text: root.timelineEngine.loaded
                          ? qsTr("Generate an offline searchable transcript and live subtitles for this class.")
                          : qsTr("Open a class ZIP archive first to generate a transcript.")
                    color: "#94a3b8"
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                AppButton {
                    Layout.alignment: Qt.AlignHCenter
                    primary: true
                    enabled: root.timelineEngine.loaded && root.timelineEngine.audioSegmentCount > 0
                    text: qsTr("Transcribe Class")
                    onClicked: root.transcriptEngine.startTranscription(
                        root.timelineEngine,
                        root.tinyAsrManager,
                        root.appSettings.tinyAsrModel
                    )
                }

                Label {
                    Layout.fillWidth: true
                    visible: root.transcriptEngine.errorMessage !== ""
                    text: root.transcriptEngine.errorMessage
                    color: "#fca5a5"
                    font.pixelSize: 11
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
            }

            // State 4: Transcript list (also streams live words while transcribing)
            ListView {
                id: transcriptList
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8
                clip: true
                visible: root.transcriptEngine.hasTranscript
                model: root.transcriptEngine.model
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Transcript segments")

                delegate: Rectangle {
                    id: segCard

                    required property int index
                    required property double startSec
                    required property double endSec
                    required property string timestampText
                    required property string text
                    required property bool paragraphStart
                    required property bool isActive

                    readonly property bool consumesSpaceKey: true
                    activeFocusOnTab: true
                    width: ListView.view ? ListView.view.width : 240
                    implicitHeight: segCol.implicitHeight + (segCard.paragraphStart && segCard.index > 0 ? 22 : 16)
                    radius: 8
                    color: segCard.isActive ? "#1d2d4a" : (segMouse.containsMouse ? "#172033" : "#131926")
                    border.width: segCard.activeFocus ? 2 : (segCard.isActive ? 1 : 0)
                    border.color: segCard.activeFocus ? "#93c5fd" : "#3b82f6"

                    Accessible.role: Accessible.ListItem
                    Accessible.name: segCard.timestampText + ", " + segCard.text
                    Accessible.description: qsTr("Press Enter to jump to this segment")
                    Accessible.focusable: true
                    Accessible.focused: segCard.activeFocus

                    Keys.onReturnPressed: (event) => {
                        root.seekToRecordingTime(segCard.startSec)
                        event.accepted = true
                    }
                    Keys.onEnterPressed: (event) => {
                        root.seekToRecordingTime(segCard.startSec)
                        event.accepted = true
                    }
                    Keys.onSpacePressed: (event) => {
                        root.seekToRecordingTime(segCard.startSec)
                        event.accepted = true
                    }

                    MouseArea {
                        id: segMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.seekToRecordingTime(segCard.startSec)
                    }

                    ColumnLayout {
                        id: segCol
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        anchors.bottomMargin: 8
                        anchors.topMargin: (segCard.paragraphStart && segCard.index > 0) ? 14 : 8
                        spacing: 4

                        Label {
                            text: segCard.timestampText
                            color: segCard.isActive ? "#60a5fa" : "#64748b"
                            font.pixelSize: 11
                            font.bold: segCard.isActive
                        }

                        Label {
                            Layout.fillWidth: true
                            text: segCard.text
                            textFormat: Text.PlainText
                            color: segCard.isActive ? "#f8fafc" : "#cbd5e1"
                            font.pixelSize: 13
                            lineHeight: 1.45
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            // Empty search result placeholder
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: root.transcriptEngine.hasTranscript
                         && transcriptList.count === 0
                         && searchField.text.trim().length > 0
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: qsTr("No matches found for \"%1\"").arg(searchField.text.trim())
                    color: "#94a3b8"
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                AppButton {
                    Layout.alignment: Qt.AlignHCenter
                    compact: true
                    text: qsTr("Clear")
                    onClicked: {
                        searchField.text = ""
                        root.transcriptEngine.model.searchQuery = ""
                    }
                }
            }
        }

        // Live transcription progress footer
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: progCol.implicitHeight + 16
            visible: root.transcriptEngine.transcribing
            color: "#131926"

            ColumnLayout {
                id: progCol
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: root.transcriptEngine.realtimeFactor > 0.1
                              ? qsTr("%1 (%2x)").arg(root.transcriptEngine.statusText)
                                                .arg(root.transcriptEngine.realtimeFactor.toFixed(1))
                              : root.transcriptEngine.statusText
                        color: "#93c5fd"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Cancel")
                        onClicked: root.transcriptEngine.cancel()
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 6
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    radius: 3
                    color: "#1e293b"

                    Rectangle {
                        width: parent.width * Math.max(0.02, Math.min(1.0, root.transcriptEngine.progress))
                        height: parent.height
                        radius: 3
                        color: "#3b82f6"
                    }
                }
            }
        }

        // Auto-saved large study pack action banner
        Rectangle {
            Layout.fillWidth: true
            visible: root.autoSavedFilePath !== ""
            implicitHeight: autoSaveCol.implicitHeight + 14
            color: "#12263f"

            Rectangle {
                anchors { left: parent.left; right: parent.right; top: parent.top }
                height: 1
                color: "#2563eb"
            }

            ColumnLayout {
                id: autoSaveCol
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: 10
                    rightMargin: 10
                }
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Long lecture (~%1 tokens): saved %2 and copied prompt instructions.")
                              .arg(root.formatCompactTokens(root.autoSavedTokens))
                              .arg(root.autoSavedFileName)
                        color: "#dbeafe"
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }

                    AppButton {
                        compact: true
                        text: "✕"
                        Accessible.name: qsTr("Dismiss")
                        onClicked: {
                            root.autoSavedFilePath = ""
                            root.autoSavedFileName = ""
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    AppButton {
                        compact: true
                        primary: true
                        text: qsTr("Reveal File")
                        onClicked: root.transcriptEngine.model.revealFileInManager(root.autoSavedFilePath)
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Copy Full Text")
                        onClicked: {
                            if (root.lastDispatchedPromptId !== "") {
                                root.runAiPrompt(root.lastDispatchedPromptId, true)
                            }
                        }
                    }

                    Item { Layout.fillWidth: true }
                }
            }
        }

        // Bottom actions bar (when transcript is ready)
        Rectangle {
            id: bottomBar
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            visible: root.transcriptEngine.hasTranscript && !root.transcriptEngine.transcribing
            color: "#131926"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 6

                AppButton {
                    id: aiMenuBtn
                    compact: true
                    primary: true
                    text: qsTr("Copy for AI ▾")
                    onClicked: {
                        if (aiPromptPopup.opened) {
                            aiPromptPopup.close()
                        } else {
                            exportMenuPopup.close()
                            root.slideAlignmentRevision += 1
                            aiPromptPopup.open()
                        }
                    }

                    Popup {
                        id: aiPromptPopup
                        width: Math.max(220, Math.min(root.width - 16, 290))
                        x: root.isRtl ? (aiMenuBtn.width - width) : 0
                        y: -(implicitHeight + 6)
                        padding: 8
                        modal: false
                        focus: true
                        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                        background: Rectangle {
                            radius: 10
                            color: "#0f172a"
                            border.width: 1
                            border.color: "#334155"
                        }

                        contentItem: ColumnLayout {
                            spacing: 4

                            // Context options
                            CheckBox {
                                Layout.fillWidth: true
                                checked: root.includeTimestampsInExport
                                onToggled: root.includeTimestampsInExport = checked
                                text: qsTr("Include timestamps [MM:SS]")
                                font.pixelSize: 11
                                palette.windowText: "#cbd5e1"
                            }

                            CheckBox {
                                Layout.fillWidth: true
                                enabled: root.availableChatCount > 0
                                checked: root.includeChatInExport && root.availableChatCount > 0
                                onToggled: root.includeChatInExport = checked
                                text: root.availableChatCount > 0
                                      ? qsTr("Include class chat (%1)").arg(root.availableChatCount)
                                      : qsTr("Include class chat (none)")
                                font.pixelSize: 11
                                palette.windowText: enabled ? "#cbd5e1" : "#64748b"
                            }

                            CheckBox {
                                Layout.fillWidth: true
                                enabled: root.availableSlideCount > 0
                                checked: root.groupBySlidesInExport && root.availableSlideCount > 0
                                onToggled: root.groupBySlidesInExport = checked
                                text: root.availableSlideCount > 0
                                      ? qsTr("Align by slides & bookmarks (%1)").arg(root.availableSlideCount)
                                      : qsTr("Align by slides & bookmarks (none)")
                                font.pixelSize: 11
                                palette.windowText: enabled ? "#cbd5e1" : "#64748b"
                            }

                            // Prompt language switcher (independent of UI language)
                            RowLayout {
                                Layout.fillWidth: true
                                visible: root.promptStore !== null
                                spacing: 4

                                Label {
                                    text: qsTr("Prompt lang:")
                                    color: "#94a3b8"
                                    font.pixelSize: 10
                                }

                                Item { Layout.fillWidth: true }

                                Repeater {
                                    model: [
                                        { code: "auto", label: qsTr("Auto") },
                                        { code: "fa", label: "FA" },
                                        { code: "en", label: "EN" }
                                    ]
                                    delegate: AppButton {
                                        id: quickLangBtn
                                        required property var modelData
                                        compact: true
                                        active: root.promptStore && root.promptStore.promptLanguage === quickLangBtn.modelData.code
                                        text: quickLangBtn.modelData.label
                                        onClicked: {
                                            if (root.promptStore) {
                                                root.promptStore.promptLanguage = quickLangBtn.modelData.code
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                                Layout.topMargin: 2
                                Layout.bottomMargin: 2
                                color: "#1e293b"
                            }

                            Flickable {
                                id: presetScroll
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.min(265, presetListCol.implicitHeight)
                                clip: true
                                contentWidth: width
                                contentHeight: presetListCol.implicitHeight
                                boundsBehavior: Flickable.StopAtBounds

                                ColumnLayout {
                                    id: presetListCol
                                    width: presetScroll.width
                                    spacing: 3

                                    Repeater {
                                        model: root.aiPromptEntries

                                        delegate: Rectangle {
                                            id: presetRow
                                            required property var modelData
                                            readonly property bool consumesSpaceKey: true
                                            activeFocusOnTab: true
                                            Layout.fillWidth: true
                                            implicitHeight: presetCol.implicitHeight + 10
                                            radius: 6
                                            color: (presetMouse.containsMouse || presetRow.activeFocus) ? "#1e293b" : "transparent"
                                            border.width: presetRow.activeFocus ? 2 : 0
                                            border.color: "#93c5fd"

                                            Accessible.role: Accessible.MenuItem
                                            Accessible.name: presetRow.modelData.title
                                            Accessible.description: presetRow.modelData.subtitle
                                            Accessible.focusable: true
                                            Accessible.focused: presetRow.activeFocus

                                            function triggerPreset() {
                                                aiPromptPopup.close()
                                                root.runAiPrompt(presetRow.modelData.id, false)
                                            }

                                            Keys.onReturnPressed: (event) => {
                                                presetRow.triggerPreset()
                                                event.accepted = true
                                            }
                                            Keys.onEnterPressed: (event) => {
                                                presetRow.triggerPreset()
                                                event.accepted = true
                                            }
                                            Keys.onSpacePressed: (event) => {
                                                presetRow.triggerPreset()
                                                event.accepted = true
                                            }

                                            MouseArea {
                                                id: presetMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: presetRow.triggerPreset()
                                            }

                                            ColumnLayout {
                                                id: presetCol
                                                anchors.fill: parent
                                                anchors.margins: 5
                                                spacing: 2

                                                RowLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 6

                                                    Label {
                                                        Layout.fillWidth: true
                                                        text: presetRow.modelData.title
                                                        color: "#f8fafc"
                                                        font.pixelSize: 12
                                                        font.bold: true
                                                        elide: Text.ElideRight
                                                    }

                                                    Rectangle {
                                                        visible: !presetRow.modelData.isBuiltIn || presetRow.modelData.isModified
                                                        radius: 4
                                                        color: !presetRow.modelData.isBuiltIn ? "#1d4ed8" : "#854d0e"
                                                        implicitWidth: rowTagLbl.implicitWidth + 6
                                                        implicitHeight: 15

                                                        Label {
                                                            id: rowTagLbl
                                                            anchors.centerIn: parent
                                                            text: !presetRow.modelData.isBuiltIn ? qsTr("Custom") : qsTr("Edited")
                                                            color: "#f8fafc"
                                                            font.pixelSize: 9
                                                        }
                                                    }
                                                }

                                                Label {
                                                    Layout.fillWidth: true
                                                    text: presetRow.modelData.subtitle
                                                    color: "#94a3b8"
                                                    font.pixelSize: 10
                                                    elide: Text.ElideRight
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                                Layout.topMargin: 2
                                Layout.bottomMargin: 2
                                color: "#1e293b"
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                AppButton {
                                    Layout.fillWidth: true
                                    compact: true
                                    text: qsTr("Manage Prompts...")
                                    onClicked: {
                                        aiPromptPopup.close()
                                        root.managePromptsRequested()
                                    }
                                }

                                AppButton {
                                    compact: true
                                    text: qsTr("Plain Text")
                                    Accessible.name: qsTr("Copy plain text only")
                                    onClicked: {
                                        aiPromptPopup.close()
                                        if (root.transcriptEngine.model.copyToClipboard(root.transcriptEngine.model.fullPlainText())) {
                                            root.showToast(qsTr("Transcript copied to clipboard."))
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                AppButton {
                    id: exportMenuBtn
                    compact: true
                    text: qsTr("Export ▾")
                    onClicked: {
                        if (exportMenuPopup.opened) {
                            exportMenuPopup.close()
                        } else {
                            aiPromptPopup.close()
                            exportMenuPopup.open()
                        }
                    }

                    Popup {
                        id: exportMenuPopup
                        width: Math.max(185, Math.min(root.width - 16, 225))
                        x: root.isRtl ? (exportMenuBtn.width - width) : 0
                        y: -(implicitHeight + 6)
                        padding: 6
                        modal: false
                        focus: true
                        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                        background: Rectangle {
                            radius: 10
                            color: "#0f172a"
                            border.width: 1
                            border.color: "#334155"
                        }

                        contentItem: ColumnLayout {
                            spacing: 4

                            AppButton {
                                Layout.fillWidth: true
                                compact: true
                                text: qsTr("Markdown Study Pack (.md)")
                                onClicked: {
                                    exportMenuPopup.close()
                                    root.slideAlignmentRevision += 1
                                    mdSaveDialog.currentFolder = root.transcriptEngine.model.suggestExportFolderUrl(root.timelineEngine)
                                    mdSaveDialog.selectedFile = root.transcriptEngine.model.suggestExportFileUrl(root.timelineEngine, ".md", "_study")
                                    mdSaveDialog.open()
                                }
                            }

                            AppButton {
                                Layout.fillWidth: true
                                compact: true
                                text: qsTr("Subtitles (.srt)")
                                onClicked: {
                                    exportMenuPopup.close()
                                    srtSaveDialog.currentFolder = root.transcriptEngine.model.suggestExportFolderUrl(root.timelineEngine)
                                    srtSaveDialog.selectedFile = root.transcriptEngine.model.suggestExportFileUrl(root.timelineEngine, ".srt", "")
                                    srtSaveDialog.open()
                                }
                            }

                            AppButton {
                                Layout.fillWidth: true
                                compact: true
                                text: qsTr("Plain Text (.txt)")
                                onClicked: {
                                    exportMenuPopup.close()
                                    txtSaveDialog.currentFolder = root.transcriptEngine.model.suggestExportFolderUrl(root.timelineEngine)
                                    txtSaveDialog.selectedFile = root.transcriptEngine.model.suggestExportFileUrl(root.timelineEngine, ".txt", "")
                                    txtSaveDialog.open()
                                }
                            }
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    visible: root.tinyAsrManager.supported && root.tinyAsrManager.installed
                    text: qsTr("Re-run")
                    onClicked: {
                        root.transcriptEngine.clearCacheForSession(root.timelineEngine, root.appSettings.tinyAsrModel)
                        root.transcriptEngine.startTranscription(
                            root.timelineEngine,
                            root.tinyAsrManager,
                            root.appSettings.tinyAsrModel
                        )
                    }
                }
            }
        }

        // Inline toast banner
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            visible: root.toastText !== ""
            color: "#1e3a5f"

            Label {
                anchors.centerIn: parent
                text: root.toastText
                color: "#e0f2fe"
                font.pixelSize: 11
            }
        }
    }
}
