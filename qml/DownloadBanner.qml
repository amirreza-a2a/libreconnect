import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property WebSessionManager webSession

    signal openDownloadedZipRequested(string zipPath)

    property bool zipBannerDismissed: false

    readonly property bool showingError: !webSession.downloading && webSession.lastError !== ""
    readonly property bool showingCompleted: !webSession.downloading && webSession.lastError === "" && webSession.lastDownloadedZipPath !== "" && !zipBannerDismissed
    readonly property bool hasContent: webSession.downloading || showingError || showingCompleted

    visible: hasContent
    implicitHeight: hasContent ? 44 : 0
    color: showingError ? "#261218" : "#111b2e"
    Accessible.role: showingError ? Accessible.AlertMessage : Accessible.StatusBar
    Accessible.name: statusLbl.text

    Connections {
        target: root.webSession
        function onZipDownloadCompleted(filePath) {
            root.zipBannerDismissed = false
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 18
        anchors.rightMargin: 18
        spacing: 12

        Label {
            id: statusLbl
            text: {
                if (root.webSession.downloading) {
                    return root.webSession.downloadStatusText
                }
                if (root.showingError) {
                    return root.webSession.lastError
                }
                return qsTr("Class downloaded: %1").arg(root.webSession.lastDownloadedZipName)
            }
            color: {
                if (root.webSession.downloading) return "#93c5fd"
                if (root.showingError) return "#fca5a5"
                return "#4ade80"
            }
            font.pixelSize: 12
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        // Determinate / indeterminate progress bar (strictly LTR)
        Rectangle {
            visible: root.webSession.downloading
            Layout.preferredWidth: 200
            Layout.preferredHeight: 7
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: false
            radius: 4
            color: "#0b0e14"
            border.width: 1
            border.color: "#1e3a5f"
            clip: true
            Accessible.role: Accessible.ProgressBar
            Accessible.name: qsTr("Download progress")
            Accessible.description: root.webSession.downloadProgress >= 0
                                    ? qsTr("%1 percent").arg(Math.round(root.webSession.downloadProgress * 100))
                                    : qsTr("Downloading")

            Rectangle {
                id: indeterminateBar
                height: parent.height
                radius: 4
                color: "#3b82f6"
                width: root.webSession.downloadProgress >= 0
                       ? parent.width * Math.max(0.04, Math.min(1.0, root.webSession.downloadProgress))
                       : parent.width * 0.35
                x: root.webSession.downloadProgress >= 0 ? 0 : indeterminateOffset
                Accessible.ignored: true

                property real indeterminateOffset: 0
                NumberAnimation {
                    target: indeterminateBar
                    property: "indeterminateOffset"
                    running: root.visible && root.webSession.downloading && root.webSession.downloadProgress < 0
                    loops: Animation.Infinite
                    from: -70
                    to: 200
                    duration: 1100
                }
            }
        }

        AppButton {
            compact: true
            visible: root.webSession.downloading
            text: qsTr("Cancel")
            Accessible.name: qsTr("Cancel download")
            onClicked: root.webSession.cancelDownload()
        }

        AppButton {
            compact: true
            primary: true
            visible: root.showingCompleted
            text: qsTr("Open in Offline Player")
            onClicked: {
                root.zipBannerDismissed = true
                root.openDownloadedZipRequested(root.webSession.lastDownloadedZipPath)
            }
        }

        AppButton {
            compact: true
            visible: !root.webSession.downloading
            text: qsTr("Close")
            Accessible.name: qsTr("Dismiss download banner")
            onClicked: {
                if (root.showingError) {
                    root.webSession.clearLastError()
                } else {
                    root.zipBannerDismissed = true
                }
            }
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: root.showingError ? "#7f1d1d" : "#1e3a5f"
        Accessible.ignored: true
    }
}
