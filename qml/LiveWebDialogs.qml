import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs as QtDialogs
import QtQuick.Layouts

Item {
    id: root

    property var pendingFeatureRequest: null
    property var pendingJsDialogRequest: null
    property var pendingFileDialogRequest: null
    property bool pendingJsIsPrompt: false
    property bool pendingJsIsAlert: false

    signal mediaPermissionResolved(var origin, int feature, bool allow)

    function urlToLocalPath(fileUrl) {
        let s = String(fileUrl || "")
        if (s.startsWith("file:///")) {
            s = /^file:\/\/\/[A-Za-z]:/.test(s) ? s.slice(8) : s.slice(7)
        }
        try {
            return decodeURIComponent(s)
        } catch (e) {
            return s
        }
    }

    function openMediaPermission(origin, feature, host, label) {
        if (root.pendingFeatureRequest) {
            root.resolvePendingMediaPermission(false)
        }
        root.pendingFeatureRequest = {
            origin: origin,
            feature: feature,
            host: host,
            label: label
        }
        mediaPermissionDialog.open()
    }

    function resolvePendingMediaPermission(allow) {
        const req = root.pendingFeatureRequest
        root.pendingFeatureRequest = null
        if (!req) {
            return
        }
        root.mediaPermissionResolved(req.origin, req.feature, Boolean(allow))
    }

    function openJsDialog(request, isPrompt, isAlert) {
        if (root.pendingJsDialogRequest) {
            root.resolvePendingJsDialog(false)
        }
        root.pendingJsDialogRequest = request
        root.pendingJsIsPrompt = Boolean(isPrompt)
        root.pendingJsIsAlert = Boolean(isAlert)
        jsDialogInput.text = request.defaultText || ""
        jsDialog.open()
    }

    function resolvePendingJsDialog(accepted) {
        const req = root.pendingJsDialogRequest
        const isPrompt = root.pendingJsIsPrompt
        root.pendingJsDialogRequest = null
        root.pendingJsIsPrompt = false
        root.pendingJsIsAlert = false
        if (!req) {
            return
        }
        if (accepted) {
            if (isPrompt) {
                req.dialogAccept(jsDialogInput.text)
            } else {
                req.dialogAccept()
            }
        } else {
            req.dialogReject()
        }
    }

    function openFileDialog(request, mode) {
        if (root.pendingFileDialogRequest) {
            root.pendingFileDialogRequest.dialogReject()
        }
        root.pendingFileDialogRequest = request
        if (mode === "openMultiple") {
            webFileDialog.fileMode = QtDialogs.FileDialog.OpenFiles
        } else if (mode === "save") {
            webFileDialog.fileMode = QtDialogs.FileDialog.SaveFile
        } else {
            webFileDialog.fileMode = QtDialogs.FileDialog.OpenFile
        }
        webFileDialog.open()
    }

    Dialog {
        id: mediaPermissionDialog
        parent: root
        anchors.centerIn: parent
        width: Math.max(0, Math.min(parent ? parent.width - 48 : 420, 420))
        modal: true
        closePolicy: Popup.CloseOnEscape
        padding: 18

        background: Rectangle {
            radius: 12
            color: "#111622"
            border.width: 1
            border.color: "#243045"
        }

        contentItem: ColumnLayout {
            spacing: 12

            Label {
                Layout.fillWidth: true
                text: qsTr("%1 access requested").arg(root.pendingFeatureRequest ? root.pendingFeatureRequest.label : "")
                color: "#f1f5f9"
                font.pixelSize: 14
                font.bold: true
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("\"%1\" is requesting access to %2. Allow?")
                      .arg(root.pendingFeatureRequest ? root.pendingFeatureRequest.host : "")
                      .arg(root.pendingFeatureRequest ? root.pendingFeatureRequest.label : "")
                color: "#cbd5e1"
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    text: qsTr("Deny")
                    onClicked: {
                        root.resolvePendingMediaPermission(false)
                        mediaPermissionDialog.close()
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    text: qsTr("Allow")
                    onClicked: {
                        root.resolvePendingMediaPermission(true)
                        mediaPermissionDialog.close()
                    }
                }
            }
        }

        onClosed: {
            if (root.pendingFeatureRequest) {
                root.resolvePendingMediaPermission(false)
            }
        }
    }

    Dialog {
        id: jsDialog
        parent: root
        anchors.centerIn: parent
        width: Math.max(0, Math.min(parent ? parent.width - 48 : 440, 440))
        modal: true
        closePolicy: Popup.CloseOnEscape
        padding: 18

        background: Rectangle {
            radius: 12
            color: "#111622"
            border.width: 1
            border.color: "#243045"
        }

        contentItem: ColumnLayout {
            spacing: 12

            Label {
                Layout.fillWidth: true
                text: (root.pendingJsDialogRequest && String(root.pendingJsDialogRequest.title || "") !== "")
                      ? String(root.pendingJsDialogRequest.title)
                      : qsTr("Class page message")
                color: "#f1f5f9"
                font.pixelSize: 14
                font.bold: true
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: root.pendingJsDialogRequest ? String(root.pendingJsDialogRequest.message || "") : ""
                color: "#cbd5e1"
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                visible: Boolean(root.pendingJsDialogRequest) && root.pendingJsIsPrompt
                radius: 8
                color: "#0b0e14"
                border.width: 1
                border.color: jsDialogInput.activeFocus ? "#3b82f6" : "#243045"

                TextInput {
                    id: jsDialogInput
                    activeFocusOnTab: true
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Dialog input")
                    anchors {
                        fill: parent
                        leftMargin: 10
                        rightMargin: 10
                    }
                    verticalAlignment: TextInput.AlignVCenter
                    color: "#e2e8f0"
                    font.pixelSize: 12
                    clip: true
                    onAccepted: {
                        root.resolvePendingJsDialog(true)
                        jsDialog.close()
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    visible: Boolean(root.pendingJsDialogRequest) && !root.pendingJsIsAlert
                    text: qsTr("Cancel")
                    onClicked: {
                        root.resolvePendingJsDialog(false)
                        jsDialog.close()
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    text: qsTr("OK")
                    onClicked: {
                        root.resolvePendingJsDialog(true)
                        jsDialog.close()
                    }
                }
            }
        }

        onClosed: {
            if (root.pendingJsDialogRequest) {
                root.resolvePendingJsDialog(false)
            }
        }
    }

    QtDialogs.FileDialog {
        id: webFileDialog
        title: qsTr("Select File")
        onAccepted: {
            const req = root.pendingFileDialogRequest
            root.pendingFileDialogRequest = null
            if (!req) {
                return
            }
            const paths = []
            if (webFileDialog.fileMode === QtDialogs.FileDialog.OpenFiles && webFileDialog.selectedFiles) {
                for (let i = 0; i < webFileDialog.selectedFiles.length; ++i) {
                    paths.push(root.urlToLocalPath(webFileDialog.selectedFiles[i]))
                }
            } else if (webFileDialog.selectedFile) {
                paths.push(root.urlToLocalPath(webFileDialog.selectedFile))
            }
            if (paths.length > 0) {
                req.dialogAccept(paths)
            } else {
                req.dialogReject()
            }
        }
        onRejected: {
            const req = root.pendingFileDialogRequest
            root.pendingFileDialogRequest = null
            if (req) {
                req.dialogReject()
            }
        }
    }
}
