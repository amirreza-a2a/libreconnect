import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

ColumnLayout {
    id: root

    required property LiveRoomClient liveClient
    property bool recordingBannerDismissed: false

    signal connectRequested()
    signal disconnectRequested()
    signal switchToWebModeRequested()
    signal openRecordedZipRequested(string zipPath)
    signal dismissRecordingBannerRequested()

    function formatBytes(bytes) {
        const b = Number(bytes || 0)
        let raw = ""
        if (b < 1024) raw = b + " B"
        else if (b < 1024 * 1024) raw = (b / 1024).toFixed(1) + " KB"
        else raw = (b / (1024 * 1024)).toFixed(2) + " MB"
        return "\u2066" + raw + "\u2069"
    }

    function formatRecordingDuration(sec) {
        const total = Math.max(0, Math.floor(sec || 0))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (n) => n < 10 ? "0" + n : "" + n
        const raw = h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
        return "\u2066" + raw + "\u2069"
    }

    function recordingFileNameOnly(pathStr) {
        const clean = String(pathStr || "").replace(/\\/g, "/")
        const idx = clean.lastIndexOf("/")
        return idx >= 0 ? clean.slice(idx + 1) : clean
    }

    Layout.fillWidth: true
    spacing: 0

    // Native live control bar (single row when wide, wraps cleanly on narrow split-screen windows)
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: Math.max(54, liveHeaderGrid.implicitHeight + 16)
        color: "#111622"
        clip: true

        GridLayout {
            id: liveHeaderGrid
            anchors {
                fill: parent
                leftMargin: 16
                rightMargin: 16
                topMargin: 8
                bottomMargin: 8
            }
            columns: root.width < 980 ? 1 : 2
            columnSpacing: 10
            rowSpacing: 8

            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 180
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 10
                    Layout.preferredHeight: 10
                    radius: 5
                    color: root.liveClient.connected ? "#22c55e" : (root.liveClient.connecting ? "#f59e0b" : "#64748b")
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Label {
                        Layout.fillWidth: true
                        text: root.liveClient.roomName !== "" ? root.liveClient.roomName : qsTr("Native Live Class Client (Beta)")
                        color: "#f1f5f9"
                        font.pixelSize: 13
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Label {
                        Layout.fillWidth: true
                        text: root.liveClient.statusText + (root.liveClient.userName !== "" ? ("  •  " + root.liveClient.userName) : "")
                        color: "#94a3b8"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
            }

            Flow {
                Layout.fillWidth: root.width < 980
                Layout.alignment: Qt.AlignVCenter | (root.LayoutMirroring.enabled ? Qt.AlignLeft : Qt.AlignRight)
                spacing: 8

                // Recording Status Light
                Rectangle {
                    id: recStatusPill
                    width: Math.min(240, recStatusRow.implicitWidth + 16)
                    height: 30
                    radius: 8
                    color: {
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingActive) return "#2a1215"
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#271b08"
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#052e16"
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingError) return "#3f1419"
                        return "#161b26"
                    }
                    border.width: 1
                    border.color: {
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingActive) return "#ef4444"
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#f59e0b"
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#15803d"
                        if (root.liveClient.recordingState === LiveRoomClient.RecordingError) return "#dc2626"
                        return "#243045"
                    }
                    ToolTip.visible: recPillHover.containsMouse
                                     && root.liveClient.recordingState === LiveRoomClient.RecordingError
                                     && root.liveClient.recordingError !== ""
                    ToolTip.text: root.liveClient.recordingError

                    MouseArea {
                        id: recPillHover
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                    }

                    RowLayout {
                        id: recStatusRow
                        anchors.centerIn: parent
                        spacing: 7

                        Rectangle {
                            id: recLightDot
                            Layout.preferredWidth: 9
                            Layout.preferredHeight: 9
                            radius: 5
                            color: {
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingActive) return "#ef4444"
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#f59e0b"
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#22c55e"
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingError) return "#ef4444"
                                return "#64748b"
                            }
                            opacity: 1.0

                            onVisibleChanged: if (!visible || !root.liveClient.isRecording) recLightDot.opacity = 1.0

                            Connections {
                                target: root.liveClient
                                function onRecordingStateChanged() {
                                    if (!root.liveClient.isRecording) {
                                        recLightDot.opacity = 1.0
                                    }
                                }
                            }

                            SequentialAnimation {
                                running: recLightDot.visible && root.liveClient.isRecording
                                loops: Animation.Infinite
                                onStopped: recLightDot.opacity = 1.0

                                OpacityAnimator {
                                    target: recLightDot
                                    from: 1.0
                                    to: 0.28
                                    duration: 750
                                    easing.type: Easing.InOutSine
                                }
                                OpacityAnimator {
                                    target: recLightDot
                                    from: 0.28
                                    to: 1.0
                                    duration: 750
                                    easing.type: Easing.InOutSine
                                }
                            }
                        }

                        Label {
                            Layout.maximumWidth: 204
                            elide: Text.ElideRight
                            font.pixelSize: 11
                            color: {
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingActive) return "#fecaca"
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#fde68a"
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#86efac"
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingError) return "#fca5a5"
                                return "#94a3b8"
                            }
                            text: {
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingActive) {
                                    return qsTr("Recording · %1 · %2")
                                        .arg(root.formatRecordingDuration(root.liveClient.recordingDurationSec))
                                        .arg(root.formatBytes(root.liveClient.recordingBytesWritten))
                                }
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingFinalizing) {
                                    return qsTr("Saving...")
                                }
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingSaved) {
                                    return qsTr("Saved to library")
                                }
                                if (root.liveClient.recordingState === LiveRoomClient.RecordingError) {
                                    return qsTr("Recording error")
                                }
                                return qsTr("Ready to record")
                            }
                        }
                    }
                }

                AppButton {
                    compact: true
                    danger: root.liveClient.isRecording
                    enabled: root.liveClient.connected && root.liveClient.recordingState !== LiveRoomClient.RecordingFinalizing
                    text: root.liveClient.isRecording ? qsTr("Stop Recording") : qsTr("Record Class")
                    ToolTip.visible: hovered
                    ToolTip.text: root.liveClient.isRecording
                                  ? qsTr("Stop recording and save offline .zip package to library")
                                  : qsTr("Start recording class directly as an offline .zip package")
                    onClicked: {
                        if (root.liveClient.isRecording) {
                            root.liveClient.stopRecording()
                        } else {
                            root.liveClient.startRecording()
                        }
                    }
                }

                AppButton {
                    compact: true
                    primary: !root.liveClient.connected && !root.liveClient.connecting
                    enabled: root.liveClient.webSocketsSupported
                    text: (root.liveClient.connected || root.liveClient.connecting)
                          ? qsTr("Disconnect")
                          : qsTr("Connect to Live Class")
                    onClicked: {
                        if (root.liveClient.connected || root.liveClient.connecting) {
                            root.disconnectRequested()
                        } else {
                            root.connectRequested()
                        }
                    }
                }

                AppButton {
                    compact: true
                    primary: root.liveClient.handRaised
                    visible: root.liveClient.connected
                    text: root.liveClient.handRaised ? qsTr("Lower Hand") : qsTr("Raise Hand")
                    onClicked: root.liveClient.toggleRaiseHand()
                }

                AppButton {
                    compact: true
                    text: qsTr("Back to Web View")
                    onClicked: {
                        root.disconnectRequested()
                        root.switchToWebModeRequested()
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

    // Error or missing WebSockets banner
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: errorLabel.implicitHeight + 18
        visible: root.liveClient.lastError !== "" || root.liveClient.publishError !== "" || !root.liveClient.webSocketsSupported
        color: "#3f1419"

        Label {
            id: errorLabel
            anchors {
                fill: parent
                leftMargin: 16
                rightMargin: 16
            }
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.WordWrap
            color: "#fecaca"
            font.pixelSize: 12
            text: !root.liveClient.webSocketsSupported
                  ? qsTr("Qt6::WebSockets was not installed at build time. To enable Native View, install qt6-websockets-dev and rebuild.")
                  : (root.liveClient.lastError !== "" ? root.liveClient.lastError : root.liveClient.publishError)
        }
    }

    // Recording Saved / Error non-intrusive banner
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: Math.max(42, recBannerRow.implicitHeight + 12)
        visible: !root.recordingBannerDismissed
                 && (root.liveClient.recordingState === LiveRoomClient.RecordingSaved
                     || root.liveClient.recordingState === LiveRoomClient.RecordingError)
        color: root.liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#052e16" : "#3f1419"

        RowLayout {
            id: recBannerRow
            anchors {
                fill: parent
                leftMargin: 16
                rightMargin: 16
            }
            spacing: 10

            Rectangle {
                Layout.preferredWidth: 8
                Layout.preferredHeight: 8
                radius: 4
                color: root.liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#22c55e" : "#ef4444"
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: root.liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#bbf7d0" : "#fecaca"
                text: root.liveClient.recordingState === LiveRoomClient.RecordingSaved
                      ? qsTr("Saved to library: %1")
                            .arg(root.recordingFileNameOnly(root.liveClient.lastRecordedZipPath))
                      : (root.liveClient.recordingError !== ""
                         ? root.liveClient.recordingError
                         : qsTr("Failed to save class recording."))
            }

            AppButton {
                compact: true
                primary: true
                visible: root.liveClient.recordingState === LiveRoomClient.RecordingSaved
                         && root.liveClient.lastRecordedZipPath !== ""
                text: qsTr("Open in Player")
                onClicked: {
                    const zipPath = root.liveClient.lastRecordedZipPath
                    root.dismissRecordingBannerRequested()
                    root.disconnectRequested()
                    root.openRecordedZipRequested(zipPath)
                }
            }

            AppButton {
                compact: true
                text: "✕"
                Accessible.name: qsTr("Dismiss recording banner")
                onClicked: root.dismissRecordingBannerRequested()
            }
        }

        Rectangle {
            anchors {
                left: parent.left
                right: parent.right
                bottom: parent.bottom
            }
            height: 1
            color: root.liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#15803d" : "#7f1d1d"
        }
    }
}
