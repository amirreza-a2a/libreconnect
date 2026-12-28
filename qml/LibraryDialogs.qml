import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Templates as T
import LibreConnect

Item {
    id: root

    required property LibraryModel libraryModel
    property Item overlayHost: null

    readonly property bool anyOpen: folderDialog.opened
                                  || renameSessionDialog.opened
                                  || moveSessionDialog.opened
                                  || confirmDialog.opened

    signal operationFeedback(string message, bool isError)

    function openNewFolder() {
        folderDialog.isRename = false
        folderDialog.oldFolderName = ""
        folderDialog.inlineError = ""
        folderNameInput.text = ""
        folderDialog.open()
        folderNameInput.forceActiveFocus()
    }

    function openRenameFolder(folderName) {
        folderDialog.isRename = true
        folderDialog.oldFolderName = folderName
        folderDialog.inlineError = ""
        folderNameInput.text = folderName
        folderDialog.open()
        folderNameInput.forceActiveFocus()
        folderNameInput.selectAll()
    }

    function openDeleteFolder(folderName) {
        confirmDialog.mode = "deleteFolder"
        confirmDialog.targetPath = ""
        confirmDialog.targetName = folderName
        confirmDialog.titleText = qsTr("Delete Course Folder")
        confirmDialog.bodyText = qsTr("Delete folder \"%1\"? Only empty folders can be deleted.").arg(folderName)
        confirmDialog.confirmLabel = qsTr("Delete Folder")
        confirmDialog.open()
    }

    function openRenameSession(filePath, currentTitle) {
        renameSessionDialog.targetFilePath = filePath
        renameSessionDialog.inlineError = ""
        sessionNameInput.text = currentTitle
        renameSessionDialog.open()
        sessionNameInput.forceActiveFocus()
        sessionNameInput.selectAll()
    }

    function openMoveSession(filePath, title, currentCourse) {
        moveSessionDialog.targetFilePath = filePath
        moveSessionDialog.sessionTitle = title
        moveSessionDialog.currentCourse = currentCourse
        moveSessionDialog.inlineError = ""
        newCourseMoveInput.text = ""
        moveSessionDialog.open()
    }

    function openTrashSession(filePath, title) {
        confirmDialog.mode = "trashSession"
        confirmDialog.targetPath = filePath
        confirmDialog.targetName = title
        confirmDialog.titleText = qsTr("Move to Trash")
        confirmDialog.bodyText = qsTr("Move \"%1\" to the system trash?").arg(title)
        confirmDialog.confirmLabel = qsTr("Move to Trash")
        confirmDialog.open()
    }

    // 1. Create / Rename Course Folder Popup
    Popup {
        id: folderDialog
        property bool isRename: false
        property string oldFolderName: ""
        property string inlineError: ""

        parent: root.T.Overlay.overlay ? root.T.Overlay.overlay : root.overlayHost
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: parent ? Math.min(parent.width - 32, 380) : 360
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 2) : 0
        padding: 18

        T.Overlay.modal: Rectangle { color: "#b305080f" }

        background: Rectangle {
            radius: 14
            color: "#111622"
            border.width: 1
            border.color: "#2563eb"
        }

        function submit() {
            const res = folderDialog.isRename
                ? root.libraryModel.renameCourseFolder(folderDialog.oldFolderName, folderNameInput.text)
                : root.libraryModel.createCourseFolder(folderNameInput.text)
            if (res.ok) {
                folderDialog.close()
                root.operationFeedback(
                    folderDialog.isRename ? qsTr("Folder renamed.") : qsTr("New folder created."),
                    false)
            } else {
                folderDialog.inlineError = res.error || qsTr("Operation failed.")
            }
        }

        contentItem: ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: root.LayoutMirroring.enabled
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: folderDialog.isRename ? qsTr("Rename Course Folder") : qsTr("Create Course Folder")
                color: "#f8fafc"
                font.pixelSize: 15
                font.bold: true
            }

            Label {
                Layout.fillWidth: true
                visible: folderDialog.isRename
                text: qsTr("Current name: %1").arg(folderDialog.oldFolderName)
                color: "#94a3b8"
                font.pixelSize: 11
                elide: Text.ElideRight
            }

            TextField {
                id: folderNameInput
                Layout.fillWidth: true
                Accessible.name: qsTr("Course folder name")
                implicitHeight: 38
                color: "#f1f5f9"
                placeholderText: qsTr("e.g., Signals and Systems")
                placeholderTextColor: "#64748b"
                selectionColor: "#2563eb"
                selectedTextColor: "#ffffff"
                font.pixelSize: 13
                background: Rectangle {
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: folderNameInput.activeFocus ? "#3b82f6" : "#283244"
                }
                Keys.onReturnPressed: folderDialog.submit()
                Keys.onEnterPressed: folderDialog.submit()
            }

            Label {
                Layout.fillWidth: true
                visible: folderDialog.inlineError !== ""
                text: folderDialog.inlineError
                color: "#fca5a5"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    text: qsTr("Cancel")
                    onClicked: folderDialog.close()
                }

                AppButton {
                    compact: true
                    primary: true
                    text: folderDialog.isRename ? qsTr("Save") : qsTr("Create Folder")
                    onClicked: folderDialog.submit()
                }
            }
        }
    }

    // 2. Rename Session Popup
    Popup {
        id: renameSessionDialog
        property string targetFilePath: ""
        property string inlineError: ""

        parent: root.T.Overlay.overlay ? root.T.Overlay.overlay : root.overlayHost
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: parent ? Math.min(parent.width - 32, 410) : 380
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 2) : 0
        padding: 18

        T.Overlay.modal: Rectangle { color: "#b305080f" }

        background: Rectangle {
            radius: 14
            color: "#111622"
            border.width: 1
            border.color: "#2563eb"
        }

        function submit() {
            const res = root.libraryModel.renameSession(renameSessionDialog.targetFilePath, sessionNameInput.text)
            if (res.ok) {
                renameSessionDialog.close()
                root.operationFeedback(qsTr("Session renamed."), false)
            } else {
                renameSessionDialog.inlineError = res.error || qsTr("Failed to rename session.")
            }
        }

        contentItem: ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: root.LayoutMirroring.enabled
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Rename Session")
                color: "#f8fafc"
                font.pixelSize: 15
                font.bold: true
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("The .zip extension is preserved automatically.")
                color: "#94a3b8"
                font.pixelSize: 11
            }

            TextField {
                id: sessionNameInput
                Layout.fillWidth: true
                Accessible.name: qsTr("Session name")
                implicitHeight: 38
                color: "#f1f5f9"
                placeholderText: qsTr("New session name...")
                placeholderTextColor: "#64748b"
                selectionColor: "#2563eb"
                selectedTextColor: "#ffffff"
                font.pixelSize: 13
                background: Rectangle {
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: sessionNameInput.activeFocus ? "#3b82f6" : "#283244"
                }
                Keys.onReturnPressed: renameSessionDialog.submit()
                Keys.onEnterPressed: renameSessionDialog.submit()
            }

            Label {
                Layout.fillWidth: true
                visible: renameSessionDialog.inlineError !== ""
                text: renameSessionDialog.inlineError
                color: "#fca5a5"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    text: qsTr("Cancel")
                    onClicked: renameSessionDialog.close()
                }

                AppButton {
                    compact: true
                    primary: true
                    text: qsTr("Save")
                    onClicked: renameSessionDialog.submit()
                }
            }
        }
    }

    // 3. Move Session to Course Dialog
    Popup {
        id: moveSessionDialog
        property string targetFilePath: ""
        property string sessionTitle: ""
        property string currentCourse: ""
        property string inlineError: ""

        parent: root.T.Overlay.overlay ? root.T.Overlay.overlay : root.overlayHost
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: parent ? Math.min(parent.width - 32, 430) : 400
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 2) : 0
        padding: 18

        T.Overlay.modal: Rectangle { color: "#b305080f" }

        background: Rectangle {
            radius: 14
            color: "#111622"
            border.width: 1
            border.color: "#2563eb"
        }

        function moveTo(targetCourseName) {
            const res = root.libraryModel.moveSessionToCourse(moveSessionDialog.targetFilePath, targetCourseName)
            if (res.ok) {
                moveSessionDialog.close()
                const isGeneral = targetCourseName === "" || targetCourseName === "General" || targetCourseName === qsTr("General")
                const label = isGeneral ? qsTr("General") : targetCourseName
                root.operationFeedback(qsTr("Session moved to \"%1\".").arg(label), false)
            } else {
                moveSessionDialog.inlineError = res.error || qsTr("Failed to move session.")
            }
        }

        contentItem: ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: root.LayoutMirroring.enabled
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Move Session to Folder")
                color: "#f8fafc"
                font.pixelSize: 15
                font.bold: true
            }

            Label {
                Layout.fillWidth: true
                text: moveSessionDialog.sessionTitle
                color: "#93c5fd"
                font.pixelSize: 12
                elide: Text.ElideRight
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(220, Math.max(88, folderCol.implicitHeight + 12))
                radius: 10
                color: "#0b0e14"
                border.width: 1
                border.color: "#1e293b"

                Flickable {
                    anchors.fill: parent
                    anchors.margins: 6
                    contentWidth: width
                    contentHeight: folderCol.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    ColumnLayout {
                        id: folderCol
                        width: parent.width
                        spacing: 4

                        // General (root) option always available
                        Rectangle {
                            id: generalRow
                            readonly property bool consumesSpaceKey: true
                            readonly property bool isCurrentFolder: moveSessionDialog.currentCourse === ""
                                                                    || moveSessionDialog.currentCourse === "General"
                                                                    || moveSessionDialog.currentCourse === qsTr("General")
                            activeFocusOnTab: !isCurrentFolder
                            Layout.fillWidth: true
                            implicitHeight: 34
                            radius: 7
                            color: isCurrentFolder ? "#172554" : (generalArea.containsMouse ? "#161e2e" : "transparent")
                            border.width: generalRow.activeFocus ? 2 : 0
                            border.color: "#93c5fd"

                            Accessible.role: Accessible.ListItem
                            Accessible.name: generalRow.isCurrentFolder
                                             ? qsTr("General (root folder), current")
                                             : qsTr("General (root folder)")
                            Accessible.focusable: !generalRow.isCurrentFolder
                            Accessible.focused: generalRow.activeFocus

                            Keys.onReturnPressed: (event) => {
                                if (!generalRow.isCurrentFolder) {
                                    moveSessionDialog.moveTo("General")
                                    event.accepted = true
                                }
                            }
                            Keys.onSpacePressed: (event) => {
                                if (!generalRow.isCurrentFolder) {
                                    moveSessionDialog.moveTo("General")
                                    event.accepted = true
                                }
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                spacing: 8

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("General (root folder)")
                                    color: generalRow.isCurrentFolder ? "#93c5fd" : "#e2e8f0"
                                    font.pixelSize: 12
                                }

                                Label {
                                    visible: generalRow.isCurrentFolder
                                    text: qsTr("Current")
                                    color: "#60a5fa"
                                    font.pixelSize: 10
                                }
                            }

                            MouseArea {
                                id: generalArea
                                anchors.fill: parent
                                enabled: !generalRow.isCurrentFolder
                                hoverEnabled: true
                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: moveSessionDialog.moveTo("General")
                            }
                        }

                        Repeater {
                            model: root.libraryModel.courseChips

                            delegate: Rectangle {
                                id: courseOption
                                required property var modelData
                                readonly property bool isCustom: !modelData.isAll && !modelData.isGeneral
                                readonly property bool isCurrentFolder: moveSessionDialog.currentCourse === modelData.name

                                readonly property bool consumesSpaceKey: true
                                activeFocusOnTab: isCustom && !isCurrentFolder
                                visible: isCustom
                                Layout.fillWidth: true
                                implicitHeight: visible ? 34 : 0
                                radius: 7
                                color: isCurrentFolder
                                       ? "#172554"
                                       : (courseOptArea.containsMouse ? "#161e2e" : "transparent")
                                border.width: courseOption.activeFocus ? 2 : 0
                                border.color: "#93c5fd"

                                Accessible.role: Accessible.ListItem
                                Accessible.name: courseOption.isCurrentFolder
                                                 ? qsTr("%1, current").arg(courseOption.modelData.name)
                                                 : courseOption.modelData.name
                                Accessible.focusable: courseOption.isCustom && !courseOption.isCurrentFolder
                                Accessible.focused: courseOption.activeFocus

                                Keys.onReturnPressed: (event) => {
                                    if (courseOption.isCustom && !courseOption.isCurrentFolder) {
                                        moveSessionDialog.moveTo(courseOption.modelData.name)
                                        event.accepted = true
                                    }
                                }
                                Keys.onSpacePressed: (event) => {
                                    if (courseOption.isCustom && !courseOption.isCurrentFolder) {
                                        moveSessionDialog.moveTo(courseOption.modelData.name)
                                        event.accepted = true
                                    }
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    spacing: 8

                                    Label {
                                        Layout.fillWidth: true
                                        text: courseOption.modelData.name
                                        color: courseOption.isCurrentFolder ? "#93c5fd" : "#e2e8f0"
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        visible: courseOption.isCurrentFolder
                                        text: qsTr("Current")
                                        color: "#60a5fa"
                                        font.pixelSize: 10
                                    }
                                }

                                MouseArea {
                                    id: courseOptArea
                                    anchors.fill: parent
                                    enabled: courseOption.isCustom && !courseOption.isCurrentFolder
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: moveSessionDialog.moveTo(courseOption.modelData.name)
                                }
                            }
                        }
                    }
                }
            }

            // Inline create & move
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: newCourseMoveInput
                    Layout.fillWidth: true
                    Accessible.name: qsTr("New folder name")
                    implicitHeight: 36
                    color: "#f1f5f9"
                    placeholderText: qsTr("Or new folder name...")
                    placeholderTextColor: "#64748b"
                    selectionColor: "#2563eb"
                    selectedTextColor: "#ffffff"
                    font.pixelSize: 12
                    background: Rectangle {
                        radius: 8
                        color: "#0b0e14"
                        border.width: 1
                        border.color: newCourseMoveInput.activeFocus ? "#3b82f6" : "#283244"
                    }
                    Keys.onReturnPressed: {
                        if (newCourseMoveInput.text.trim() !== "") {
                            moveSessionDialog.moveTo(newCourseMoveInput.text)
                        }
                    }
                    Keys.onEnterPressed: {
                        if (newCourseMoveInput.text.trim() !== "") {
                            moveSessionDialog.moveTo(newCourseMoveInput.text)
                        }
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    enabled: newCourseMoveInput.text.trim() !== ""
                    text: qsTr("Create & Move")
                    onClicked: moveSessionDialog.moveTo(newCourseMoveInput.text)
                }
            }

            Label {
                Layout.fillWidth: true
                visible: moveSessionDialog.inlineError !== ""
                text: moveSessionDialog.inlineError
                color: "#fca5a5"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    compact: true
                    text: qsTr("Close")
                    onClicked: moveSessionDialog.close()
                }
            }
        }
    }

    // 4. Delete Folder / Trash Session Confirmation Dialog
    Popup {
        id: confirmDialog
        property string mode: "" // "deleteFolder" | "trashSession"
        property string targetPath: ""
        property string targetName: ""
        property string titleText: ""
        property string bodyText: ""
        property string confirmLabel: ""

        parent: root.T.Overlay.overlay ? root.T.Overlay.overlay : root.overlayHost
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: parent ? Math.min(parent.width - 32, 390) : 370
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 2) : 0
        padding: 18

        T.Overlay.modal: Rectangle { color: "#b305080f" }

        background: Rectangle {
            radius: 14
            color: "#111622"
            border.width: 1
            border.color: "#dc2626"
        }

        contentItem: ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: root.LayoutMirroring.enabled
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: confirmDialog.titleText
                color: "#f8fafc"
                font.pixelSize: 15
                font.bold: true
            }

            Label {
                Layout.fillWidth: true
                text: confirmDialog.bodyText
                color: "#cbd5e1"
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    text: qsTr("Cancel")
                    onClicked: confirmDialog.close()
                }

                AppButton {
                    compact: true
                    danger: true
                    text: confirmDialog.confirmLabel
                    onClicked: {
                        const res = confirmDialog.mode === "deleteFolder"
                            ? root.libraryModel.deleteCourseFolder(confirmDialog.targetName)
                            : root.libraryModel.trashSession(confirmDialog.targetPath)
                        confirmDialog.close()
                        if (res.ok) {
                            root.operationFeedback(
                                confirmDialog.mode === "deleteFolder"
                                    ? qsTr("Folder deleted.")
                                    : qsTr("File moved to trash."),
                                false)
                        } else {
                            root.operationFeedback(res.error || qsTr("Operation failed."), true)
                        }
                    }
                }
            }
        }
    }
}
