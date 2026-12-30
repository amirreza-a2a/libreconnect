import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property AiPromptStore promptStore
    required property AppSettings appSettings
    property TranscriptEngine transcriptEngine: null
    property TimelineEngine timelineEngine: null
    property DeckPdfExporter deckPdfExporter: null

    property string selectedId: "notes"
    property bool selectedIsBuiltIn: true
    property bool selectedIsModified: false
    property bool previewMode: false
    property bool dirty: false
    property string feedbackText: ""
    property bool feedbackIsError: false
    property int listRevision: 0

    property string previewText: ""
    property int previewWords: 0
    property int previewTokens: 0
    property int previewChars: 0
    property bool previewAppendedFallback: false
    property bool previewUsingSample: false

    readonly property string effectiveLang: root.promptStore
        ? root.promptStore.resolveEffectiveLanguage(root.appSettings ? root.appSettings.uiLanguage : "fa")
        : (root.appSettings ? root.appSettings.uiLanguage : "fa")

    readonly property var promptList: {
        const _rev = root.listRevision
        const _lang = root.effectiveLang
        return root.promptStore ? root.promptStore.promptsForLanguage(_lang) : []
    }

    signal closed()

    color: "#cc05080f"

    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("AI Study Prompts")

    function showFeedback(msg, isError) {
        root.feedbackText = msg
        root.feedbackIsError = Boolean(isError)
    }

    function selectPromptById(targetId) {
        const items = root.promptList
        if (!items || items.length === 0) {
            return
        }
        let found = null
        for (let i = 0; i < items.length; ++i) {
            if (items[i].id === targetId) {
                found = items[i]
                break
            }
        }
        if (!found) {
            found = items[0]
        }
        root.selectedId = found.id
        root.selectedIsBuiltIn = Boolean(found.isBuiltIn)
        root.selectedIsModified = Boolean(found.isModified)
        titleInput.text = found.title || ""
        subtitleInput.text = found.subtitle || ""
        bodyArea.text = found.body || ""
        root.dirty = false
        if (root.previewMode) {
            root.refreshPreview()
        }
    }

    function refreshPreview() {
        if (!root.transcriptEngine || !root.transcriptEngine.model) {
            root.previewText = bodyArea.text
            root.previewChars = bodyArea.text.length
            root.previewWords = 0
            root.previewTokens = Math.ceil(bodyArea.text.length / 3.0)
            root.previewAppendedFallback = false
            root.previewUsingSample = false
            return
        }
        const res = root.transcriptEngine.model.previewAiPrompt(
            bodyArea.text,
            root.timelineEngine,
            true,
            true,
            root.effectiveLang,
            root.appSettings,
            root.deckPdfExporter,
            true
        )
        root.previewText = res.text || ""
        root.previewChars = Number(res.charCount || 0)
        root.previewWords = Number(res.wordCount || 0)
        root.previewTokens = Number(res.estimatedTokens || 0)
        root.previewAppendedFallback = Boolean(res.appendedFallback)
        root.previewUsingSample = Boolean(res.usingSampleData)
    }

    function insertPlaceholder(token) {
        if (root.previewMode) {
            root.previewMode = false
        }
        const pos = bodyArea.cursorPosition
        bodyArea.insert(pos, token)
        bodyArea.forceActiveFocus()
        root.dirty = true
    }

    function saveCurrent() {
        if (!root.promptStore) {
            return
        }
        const ok = root.promptStore.updatePrompt(
            root.selectedId,
            titleInput.text,
            subtitleInput.text,
            bodyArea.text,
            root.effectiveLang
        )
        if (ok) {
            root.dirty = false
            root.listRevision += 1
            root.selectPromptById(root.selectedId)
            root.showFeedback(qsTr("Prompt saved."), false)
        } else {
            root.showFeedback(qsTr("Title and prompt body cannot be empty."), true)
        }
    }

    function focusPrimaryControl() {
        closeDialogBtn.forceActiveFocus(Qt.TabFocusReason)
    }

    Component.onCompleted: {
        root.selectPromptById(root.selectedId)
        if (visible) {
            Qt.callLater(root.focusPrimaryControl)
        }
    }
    onVisibleChanged: {
        if (visible) {
            root.listRevision += 1
            root.selectPromptById(root.selectedId)
            Qt.callLater(root.focusPrimaryControl)
        }
    }

    Connections {
        target: root.promptStore
        function onPromptsChanged() {
            root.listRevision += 1
        }
        function onSettingsChanged() {
            root.listRevision += 1
            if (!root.dirty) {
                root.selectPromptById(root.selectedId)
            }
        }
    }

    FileDialog {
        id: exportJsonDialog
        title: qsTr("Export AI Prompts (.json)")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["JSON (*.json)"]
        onAccepted: {
            const ok = root.promptStore.exportJson(selectedFile.toString())
            root.showFeedback(
                ok ? qsTr("Prompts exported to JSON.") : qsTr("Failed to export prompts."),
                !ok
            )
        }
    }

    FileDialog {
        id: importJsonDialog
        title: qsTr("Import AI Prompts (.json)")
        fileMode: FileDialog.OpenFile
        nameFilters: ["JSON (*.json)"]
        onAccepted: {
            const count = root.promptStore.importJson(selectedFile.toString())
            if (count > 0) {
                root.listRevision += 1
                root.selectPromptById(root.selectedId)
                root.showFeedback(qsTr("Imported %1 prompt(s).").arg(count), false)
            } else if (count === 0) {
                root.showFeedback(qsTr("No valid prompts found in file."), true)
            } else {
                root.showFeedback(qsTr("Failed to read JSON file."), true)
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        onClicked: root.closed()
    }

    Rectangle {
        id: modalCard
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 880)
        height: Math.min(parent.height - 40, 660)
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
                Layout.preferredHeight: 56
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: 16
                    color: "#131926"
                }

                RowLayout {
                    anchors {
                        fill: parent
                        leftMargin: 18
                        rightMargin: 18
                    }
                    spacing: 10

                    Label {
                        text: qsTr("AI Study Prompts")
                        font.pixelSize: 16
                        font.bold: true
                        color: "#f8fafc"
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        id: closeDialogBtn
                        compact: true
                        text: qsTr("Close")
                        onClicked: root.closed()
                    }
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: 1
                    color: "#1e2636"
                }
            }

            // Global AI Prompt Preferences bar (Language + Auto-File Threshold)
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: prefsFlow.implicitHeight + 16
                color: "#0f1523"

                RowLayout {
                    id: prefsFlow
                    anchors {
                        left: parent.left
                        right: parent.right
                        verticalCenter: parent.verticalCenter
                        leftMargin: 16
                        rightMargin: 16
                    }
                    spacing: 14

                    RowLayout {
                        spacing: 6
                        Label {
                            text: qsTr("Prompt language:")
                            color: "#94a3b8"
                            font.pixelSize: 11
                        }
                        Repeater {
                            model: [
                                { code: "auto", label: qsTr("Auto") },
                                { code: "fa", label: "فارسی" },
                                { code: "en", label: "English" }
                            ]
                            delegate: AppButton {
                                id: langOptBtn
                                required property var modelData
                                compact: true
                                active: root.promptStore.promptLanguage === langOptBtn.modelData.code
                                text: langOptBtn.modelData.label
                                onClicked: root.promptStore.promptLanguage = langOptBtn.modelData.code
                            }
                        }
                    }

                    Item { Layout.fillWidth: true }

                    RowLayout {
                        spacing: 6
                        Label {
                            text: qsTr("Auto-save file above:")
                            color: "#94a3b8"
                            font.pixelSize: 11
                        }
                        Repeater {
                            model: [
                                { chars: 0, label: qsTr("Off") },
                                { chars: 30000, label: "30k" },
                                { chars: 50000, label: "50k" },
                                { chars: 100000, label: "100k" }
                            ]
                            delegate: AppButton {
                                id: threshBtn
                                required property var modelData
                                compact: true
                                active: root.promptStore.autoFileThresholdChars === threshBtn.modelData.chars
                                text: threshBtn.modelData.label
                                onClicked: root.promptStore.autoFileThresholdChars = threshBtn.modelData.chars
                            }
                        }
                    }
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: 1
                    color: "#1e2636"
                }
            }

            // Two-pane body
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Left pane: Prompt List
                Rectangle {
                    Layout.preferredWidth: 240
                    Layout.fillHeight: true
                    color: "#0d121d"

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            AppButton {
                                Layout.fillWidth: true
                                compact: true
                                primary: true
                                text: qsTr("+ New Prompt")
                                onClicked: {
                                    const isEn = root.effectiveLang === "en"
                                    const newId = root.promptStore.createCustomPrompt(
                                        isEn ? "My Custom Prompt" : "پرامپت دلخواه من",
                                        isEn ? "Custom study instructions" : "دستورالعمل مطالعهٔ دلخواه",
                                        isEn
                                            ? "Summarize \"{{TITLE}}\" into clear bullet points and highlight key takeaways.\n\n<lecture_material>\n{{STUDY_PACK}}\n</lecture_material>"
                                            : "بر اساس محتوای جلسهٔ «{{TITLE}}»، نکات کلیدی را در بولت‌های شفاف و منظم خلاصه کن.\n\n<lecture_material>\n{{STUDY_PACK}}\n</lecture_material>"
                                    )
                                    if (newId !== "") {
                                        root.listRevision += 1
                                        root.selectPromptById(newId)
                                        root.previewMode = false
                                        titleInput.forceActiveFocus()
                                        root.showFeedback(qsTr("Custom prompt created."), false)
                                    }
                                }
                            }

                            AppButton {
                                compact: true
                                text: qsTr("Copy")
                                Accessible.name: qsTr("Duplicate selected prompt")
                                onClicked: {
                                    const newId = root.promptStore.duplicatePrompt(root.selectedId, root.effectiveLang)
                                    if (newId !== "") {
                                        root.listRevision += 1
                                        root.selectPromptById(newId)
                                        root.showFeedback(qsTr("Prompt duplicated."), false)
                                    }
                                }
                            }
                        }

                        ListView {
                            id: promptListView
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            spacing: 4
                            model: root.promptList

                            delegate: Rectangle {
                                id: itemRow
                                required property var modelData
                                readonly property bool isSelected: itemRow.modelData.id === root.selectedId
                                readonly property bool consumesSpaceKey: true
                                activeFocusOnTab: true
                                width: promptListView.width
                                implicitHeight: rowCol.implicitHeight + 12
                                radius: 8
                                color: itemRow.isSelected
                                       ? "#1e3a5f"
                                       : ((rowMouse.containsMouse || itemRow.activeFocus) ? "#162033" : "transparent")
                                border.width: itemRow.activeFocus ? 2 : (itemRow.isSelected ? 1 : 0)
                                border.color: itemRow.activeFocus ? "#93c5fd" : "#3b82f6"

                                Accessible.role: Accessible.ListItem
                                Accessible.name: itemRow.modelData.title
                                Accessible.description: itemRow.modelData.subtitle
                                Accessible.focusable: true
                                Accessible.focused: itemRow.activeFocus

                                function activateItem() {
                                    root.selectPromptById(itemRow.modelData.id)
                                }

                                Keys.onReturnPressed: (event) => {
                                    itemRow.activateItem()
                                    event.accepted = true
                                }
                                Keys.onEnterPressed: (event) => {
                                    itemRow.activateItem()
                                    event.accepted = true
                                }
                                Keys.onSpacePressed: (event) => {
                                    itemRow.activateItem()
                                    event.accepted = true
                                }

                                MouseArea {
                                    id: rowMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: itemRow.activateItem()
                                }

                                ColumnLayout {
                                    id: rowCol
                                    anchors.fill: parent
                                    anchors.margins: 6
                                    spacing: 2

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        Label {
                                            Layout.fillWidth: true
                                            text: itemRow.modelData.title
                                            color: "#f8fafc"
                                            font.pixelSize: 12
                                            font.bold: true
                                            elide: Text.ElideRight
                                        }

                                        Rectangle {
                                            visible: !itemRow.modelData.isBuiltIn || itemRow.modelData.isModified
                                            radius: 4
                                            color: !itemRow.modelData.isBuiltIn ? "#1d4ed8" : "#854d0e"
                                            implicitWidth: badgeLbl.implicitWidth + 8
                                            implicitHeight: 16

                                            Label {
                                                id: badgeLbl
                                                anchors.centerIn: parent
                                                text: !itemRow.modelData.isBuiltIn ? qsTr("Custom") : qsTr("Edited")
                                                color: "#f8fafc"
                                                font.pixelSize: 9
                                            }
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: itemRow.modelData.subtitle
                                        color: "#94a3b8"
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            AppButton {
                                Layout.fillWidth: true
                                compact: true
                                visible: !root.selectedIsBuiltIn
                                text: qsTr("Delete Prompt")
                                onClicked: {
                                    if (root.promptStore.deleteCustomPrompt(root.selectedId)) {
                                        root.listRevision += 1
                                        root.selectPromptById("notes")
                                        root.showFeedback(qsTr("Custom prompt deleted."), false)
                                    }
                                }
                            }

                            AppButton {
                                Layout.fillWidth: true
                                compact: true
                                visible: root.selectedIsBuiltIn
                                enabled: root.selectedIsModified
                                text: qsTr("Reset to Default")
                                onClicked: {
                                    if (root.promptStore.resetBuiltInPrompt(root.selectedId, root.effectiveLang)) {
                                        root.listRevision += 1
                                        root.selectPromptById(root.selectedId)
                                        root.showFeedback(qsTr("Preset restored to factory default."), false)
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    color: "#1e2636"
                }

                // Right pane: Editor & Preview
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: 14
                    spacing: 10

                    // Title & Subtitle row
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                text: qsTr("Title")
                                color: "#94a3b8"
                                font.pixelSize: 11
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 32
                                radius: 8
                                color: "#0b0e14"
                                border.width: 1
                                border.color: titleInput.activeFocus ? "#3b82f6" : "#1e293b"

                                TextInput {
                                    id: titleInput
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    verticalAlignment: TextInput.AlignVCenter
                                    activeFocusOnTab: true
                                    selectByMouse: true
                                    color: "#f8fafc"
                                    selectionColor: "#2563eb"
                                    selectedTextColor: "#ffffff"
                                    font.pixelSize: 12
                                    clip: true
                                    Accessible.role: Accessible.EditableText
                                    Accessible.name: qsTr("Prompt title")
                                    onTextEdited: root.dirty = true
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                text: qsTr("Short Description")
                                color: "#94a3b8"
                                font.pixelSize: 11
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 32
                                radius: 8
                                color: "#0b0e14"
                                border.width: 1
                                border.color: subtitleInput.activeFocus ? "#3b82f6" : "#1e293b"

                                TextInput {
                                    id: subtitleInput
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    verticalAlignment: TextInput.AlignVCenter
                                    activeFocusOnTab: true
                                    selectByMouse: true
                                    color: "#e2e8f0"
                                    selectionColor: "#2563eb"
                                    selectedTextColor: "#ffffff"
                                    font.pixelSize: 12
                                    clip: true
                                    Accessible.role: Accessible.EditableText
                                    Accessible.name: qsTr("Prompt short description")
                                    onTextEdited: root.dirty = true
                                }
                            }
                        }
                    }

                    // Placeholder chips + Edit/Preview toggle
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Flow {
                            Layout.fillWidth: true
                            spacing: 5

                            Repeater {
                                model: [
                                    "{{STUDY_PACK}}",
                                    "{{TRANSCRIPT}}",
                                    "{{CHAT}}",
                                    "{{SLIDES_INDEX}}",
                                    "{{TITLE}}",
                                    "{{DURATION}}",
                                    "{{COMPANION_PDF}}"
                                ]
                                delegate: AppButton {
                                    id: varChipBtn
                                    required property string modelData
                                    compact: true
                                    text: "+ " + varChipBtn.modelData
                                    Accessible.name: qsTr("Insert %1").arg(varChipBtn.modelData)
                                    onClicked: root.insertPlaceholder(varChipBtn.modelData)
                                }
                            }
                        }

                        AppButton {
                            compact: true
                            active: root.previewMode
                            text: root.previewMode ? qsTr("Edit") : qsTr("Preview")
                            onClicked: {
                                root.previewMode = !root.previewMode
                                if (root.previewMode) {
                                    root.refreshPreview()
                                }
                            }
                        }
                    }

                    // Preview stats bar
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.previewMode
                        implicitHeight: statsLbl.implicitHeight + 10
                        radius: 6
                        color: "#132036"
                        border.width: 1
                        border.color: "#1e3a5f"

                        Label {
                            id: statsLbl
                            anchors.fill: parent
                            anchors.margins: 5
                            color: "#93c5fd"
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            text: {
                                let msg = qsTr("%1 chars · %2 words · ~%3 tokens")
                                    .arg(root.previewChars)
                                    .arg(root.previewWords)
                                    .arg(root.previewTokens)
                                if (root.previewUsingSample) {
                                    msg += " — " + qsTr("sample lecture data")
                                }
                                if (root.previewAppendedFallback) {
                                    msg += " · " + qsTr("auto-appended study pack")
                                }
                                return msg
                            }
                        }
                    }

                    // Multiline prompt template editor / preview
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: 8
                        color: "#0b0e14"
                        border.width: 1
                        border.color: bodyArea.activeFocus ? "#3b82f6" : "#1e293b"

                        ScrollView {
                            anchors.fill: parent
                            anchors.margins: 6
                            visible: !root.previewMode
                            clip: true

                            TextArea {
                                id: bodyArea
                                activeFocusOnTab: true
                                wrapMode: TextArea.Wrap
                                selectByMouse: true
                                color: "#e2e8f0"
                                selectionColor: "#2563eb"
                                selectedTextColor: "#ffffff"
                                font.pixelSize: 12
                                background: null
                                Accessible.role: Accessible.EditableText
                                Accessible.name: qsTr("Prompt template body")
                                onTextChanged: {
                                    if (activeFocus) {
                                        root.dirty = true
                                    }
                                }
                            }
                        }

                        ScrollView {
                            anchors.fill: parent
                            anchors.margins: 6
                            visible: root.previewMode
                            clip: true

                            TextArea {
                                id: previewArea
                                readOnly: true
                                activeFocusOnTab: true
                                wrapMode: TextArea.Wrap
                                selectByMouse: true
                                text: root.previewText
                                color: "#cbd5e1"
                                selectionColor: "#2563eb"
                                selectedTextColor: "#ffffff"
                                font.pixelSize: 12
                                background: null
                                Accessible.role: Accessible.EditableText
                                Accessible.name: qsTr("Rendered prompt preview")
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        color: "#64748b"
                        font.pixelSize: 10
                        wrapMode: Text.Wrap
                        text: qsTr("Tip: If you omit {{STUDY_PACK}} and {{TRANSCRIPT}}, LibreConnect automatically appends the full class material at the end.")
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
                    anchors {
                        left: parent.left
                        right: parent.right
                        top: parent.top
                    }
                    height: 16
                    color: "#131926"
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        top: parent.top
                    }
                    height: 1
                    color: "#1e2636"
                }

                RowLayout {
                    anchors {
                        fill: parent
                        leftMargin: 16
                        rightMargin: 16
                    }
                    spacing: 8

                    AppButton {
                        compact: true
                        text: qsTr("Import JSON...")
                        onClicked: importJsonDialog.open()
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Export JSON...")
                        onClicked: exportJsonDialog.open()
                    }

                    Label {
                        Layout.fillWidth: true
                        text: root.feedbackText
                        color: root.feedbackIsError ? "#fca5a5" : "#86efac"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }

                    AppButton {
                        compact: true
                        primary: true
                        enabled: root.dirty
                        text: qsTr("Save Changes")
                        onClicked: root.saveCurrent()
                    }
                }
            }
        }
    }
}
