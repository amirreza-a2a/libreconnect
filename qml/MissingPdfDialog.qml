import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property WhiteboardEngine whiteboardEngine
    required property WebSessionManager webSession

    signal manualPickRequested(int targetCtId)
    signal openLiveLoginRequested()
    signal closed()

    function preferredHttpsServerUrl(rawUrl) {
        const s = String(rawUrl || "").trim()
        if (s === "") {
            return ""
        }
        return s.replace(/^http:\/\/(?!(?:localhost|127\.0\.0\.1)(?:[:\/]|$))/i, "https://")
    }

    color: "#cc05080f"
    Accessible.role: Accessible.Dialog
    Accessible.name: root.whiteboardEngine.promptTargetIsPowerPoint
                     ? qsTr("Instructor PowerPoint is missing from this ZIP")
                     : qsTr("Instructor PDF is missing from this ZIP")
    function focusPrimaryControl() { serverInput.forceActiveFocus(Qt.TabFocusReason) }
    Component.onCompleted: if (visible) Qt.callLater(root.focusPrimaryControl)
    onVisibleChanged: if (visible) Qt.callLater(root.focusPrimaryControl)

    // Absorb clicks behind the modal card
    MouseArea {
        anchors.fill: parent
        onClicked: {}
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 540)
        implicitHeight: dialogCol.implicitHeight + 48
        radius: 16
        color: "#111622"
        border.width: 1
        border.color: "#2563eb"

        ColumnLayout {
            id: dialogCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 24
            spacing: 16

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 10
                    Layout.preferredHeight: 10
                    radius: 5
                    color: "#3b82f6"
                }

                Label {
                    Layout.fillWidth: true
                    text: root.whiteboardEngine.promptTargetIsPowerPoint
                          ? qsTr("Instructor PowerPoint is missing from this ZIP")
                          : qsTr("Instructor PDF is missing from this ZIP")
                    font.pixelSize: 16
                    font.bold: true
                    color: "#f8fafc"
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("Adobe Connect does not bundle \"%1\" inside the ZIP file. Choose how to load the slides beneath the instructor's annotations:")
                          .arg(root.whiteboardEngine.promptTargetPdfName)
                color: "#cbd5e1"
                font.pixelSize: 13
            }

            // University server URL input (for authenticated download)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6

                Label {
                    text: qsTr("University server URL (for automatic download):")
                    color: "#94a3b8"
                    font.pixelSize: 12
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: serverInput.activeFocus ? "#3b82f6" : "#243045"

                    TextInput {
                        id: serverInput
                        anchors.fill: parent
                        activeFocusOnTab: true
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("University server URL")
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        verticalAlignment: TextInput.AlignVCenter
                        color: "#e2e8f0"
                        font.family: "monospace"
                        font.pixelSize: 12
                        clip: true
                        text: root.preferredHttpsServerUrl(root.webSession.serverBaseUrl)
                    }
                }
            }

            // Feedback / Error / Search result message box
            Rectangle {
                Layout.fillWidth: true
                visible: feedbackLabel.text !== ""
                implicitHeight: feedbackCol.implicitHeight + 20
                radius: 10
                color: root.webSession.lastError !== "" ? "#2a1215" : "#0f1d35"
                border.width: 1
                border.color: root.webSession.lastError !== "" ? "#7f1d1d" : "#1e3a5f"

                ColumnLayout {
                    id: feedbackCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.margins: 10
                    spacing: 8

                    Label {
                        id: feedbackLabel
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: root.webSession.downloading
                              ? root.webSession.downloadStatusText
                              : (root.webSession.lastError !== ""
                                 ? root.webSession.lastError
                                 : root.whiteboardEngine.systemSearchMessage)
                        color: root.webSession.lastError !== "" ? "#fca5a5" : "#93c5fd"
                        font.pixelSize: 12
                    }

                    AppButton {
                        compact: true
                        primary: true
                        visible: root.webSession.lastError !== ""
                        text: qsTr("Open Live Class tab to sign in")
                        onClicked: {
                            root.webSession.clearLastError()
                            root.openLiveLoginRequested()
                        }
                    }
                }
            }

            // Explicit user-consent action buttons
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8

                AppButton {
                    Layout.fillWidth: true
                    primary: true
                    enabled: !root.webSession.downloading
                             && root.whiteboardEngine.promptTargetPdfCtId > 0
                             && root.whiteboardEngine.promptTargetPdfDownloadUrl !== ""
                    text: root.webSession.downloading
                          ? qsTr("Downloading from university server...")
                          : qsTr("Download Automatically from Server")
                    onClicked: {
                        root.webSession.downloadPdfFromServer(
                            serverInput.text,
                            root.whiteboardEngine.promptTargetPdfDownloadUrl,
                            root.whiteboardEngine.promptTargetPdfName,
                            root.whiteboardEngine.promptTargetPdfCtId
                        )
                    }
                }

                AppButton {
                    Layout.fillWidth: true
                    enabled: !root.webSession.downloading && root.whiteboardEngine.promptTargetPdfCtId > 0
                    text: qsTr("Search system folders (class folder, Downloads, Documents)")
                    onClicked: {
                        root.webSession.clearLastError()
                        const found = root.whiteboardEngine.searchSystemForPdf(root.whiteboardEngine.promptTargetPdfCtId)
                        if (found) {
                            root.closed()
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    AppButton {
                        Layout.fillWidth: true
                        enabled: !root.webSession.downloading
                        text: root.whiteboardEngine.promptTargetIsPowerPoint
                              ? qsTr("Choose PowerPoint or PDF")
                              : qsTr("Choose PDF Manually")
                        onClicked: {
                            const targetId = root.whiteboardEngine.promptTargetPdfCtId
                            root.webSession.clearLastError()
                            root.manualPickRequested(targetId)
                        }
                    }

                    AppButton {
                        Layout.fillWidth: true
                        text: root.webSession.downloading
                              ? qsTr("Cancel Download")
                              : (root.whiteboardEngine.promptTargetIsPowerPoint
                                 ? qsTr("Continue Without Slides")
                                 : qsTr("Continue Without PDF"))
                        onClicked: {
                            if (root.webSession.downloading) {
                                root.webSession.cancelDownload()
                            } else {
                                root.webSession.clearLastError()
                                root.closed()
                            }
                        }
                    }
                }
            }
        }
    }
}
