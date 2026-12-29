import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Item {
    id: root

    required property TimelineEngine timelineEngine
    property bool webcamVisible: true
    property bool expanded: false
    property bool hasPrimaryStageContent: false
    property bool fullscreenMode: false
    property double masterPosition: 0.0
    property bool masterPlaying: false
    property double masterSpeed: 1.0

    readonly property bool webcamStreamActive: webcamMpv.videoActive
    readonly property bool inMainStage: root.webcamVisible
                                        && root.webcamStreamActive
                                        && (!root.hasPrimaryStageContent || root.expanded)
    readonly property bool inPip: root.webcamVisible
                                  && root.webcamStreamActive
                                  && root.hasPrimaryStageContent
                                  && !root.expanded
    readonly property bool shown: root.inMainStage || root.inPip

    signal toggleExpandRequested()
    signal hideRequested()

    function reloadFromTimeline() {
        webcamMpv.loadWebcamFromTimeline(root.timelineEngine)
        if (root.webcamVisible) {
            webcamMpv.syncExternalClock(root.masterPosition, root.masterPlaying, root.masterSpeed, true)
        }
    }

    function syncClock(positionSec, playing, speed, forceSeek) {
        if (!root.webcamVisible) {
            webcamMpv.pause()
            return
        }
        webcamMpv.syncExternalClock(positionSec, playing, speed, forceSeek)
    }

    function stopWebcam() {
        webcamMpv.stop()
    }

    onWebcamVisibleChanged: {
        if (root.webcamVisible) {
            webcamMpv.syncExternalClock(root.masterPosition, root.masterPlaying, root.masterSpeed, true)
        } else {
            webcamMpv.pause()
        }
    }

    Component.onCompleted: {
        if (root.timelineEngine && root.timelineEngine.loaded && root.timelineEngine.hasWebcam) {
            root.reloadFromTimeline()
        }
    }

    z: root.inPip ? 14 : (root.expanded ? 12 : 5)

    readonly property real pipWidth: Math.max(192, Math.min(340, Math.round(root.width * 0.24)))
    readonly property real pipHeight: Math.round(root.pipWidth * 9 / 16)

    Rectangle {
        id: frameContainer
        visible: root.shown
        color: "#0b0e14"
        radius: root.inPip ? 10 : 0
        border.width: root.inPip ? 1 : 0
        border.color: "#334155"
        clip: root.inPip

        x: root.inPip ? Math.max(16, root.width - width - 16) : 0
        y: root.inPip ? (root.fullscreenMode ? 16 : 56) : 0
        width: root.inPip ? root.pipWidth : root.width
        height: root.inPip ? root.pipHeight : root.height

        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("Instructor webcam")

        MpvItem {
            id: webcamMpv
            anchors.fill: parent
            anchors.margins: root.inPip ? 1 : 0
            videoOnlyFollower: true
        }

        HoverHandler {
            id: cardHover
        }

        // Top overlay bar with badge and PiP/expand/hide controls
        Item {
            id: overlayBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: root.inPip ? 8 : 14
            height: 30
            z: 2
            visible: cardHover.hovered
                     || root.expanded
                     || expandBtn.activeFocus
                     || hideBtn.activeFocus

            Rectangle {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                height: 24
                width: badgeLabel.implicitWidth + 16
                radius: 6
                color: "#cc0b0e14"
                border.width: 1
                border.color: "#334155"

                Label {
                    id: badgeLabel
                    anchors.centerIn: parent
                    text: qsTr("Instructor Webcam")
                    color: "#e2e8f0"
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }
            }

            RowLayout {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6

                AppButton {
                    id: expandBtn
                    compact: true
                    visible: root.hasPrimaryStageContent
                    text: root.expanded ? "⤡" : "⤢"
                    Accessible.name: root.expanded
                                     ? qsTr("Restore webcam to picture-in-picture")
                                     : qsTr("Expand webcam to main stage")
                    Accessible.checkable: true
                    Accessible.checked: root.expanded
                    ToolTip.visible: hovered
                    ToolTip.text: root.expanded
                                  ? qsTr("Restore webcam to picture-in-picture")
                                  : qsTr("Expand webcam to main stage")
                    onClicked: root.toggleExpandRequested()
                }

                AppButton {
                    id: hideBtn
                    compact: true
                    text: "✕"
                    Accessible.name: qsTr("Hide instructor webcam")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Hide instructor webcam")
                    onClicked: root.hideRequested()
                }
            }
        }
    }
}
