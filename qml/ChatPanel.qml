import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property ChatModel chatModel
    property bool showCloseButton: true

    signal seekToRecordingTime(double recordingSec)
    signal closeRequested()

    color: "#0f131d"

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 46
            color: "#131926"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                spacing: 8

                Label {
                    text: qsTr("Class Chat")
                    font.bold: true
                    font.pixelSize: 14
                    color: "#f8fafc"
                }

                Item {
                    Layout.fillWidth: true
                }

                Rectangle {
                    radius: 10
                    color: "#1b2436"
                    implicitWidth: countLabel.implicitWidth + 14
                    implicitHeight: 22

                    Label {
                        id: countLabel
                        anchors.centerIn: parent
                        text: qsTr("%1 messages").arg(root.chatModel.totalCount)
                        color: "#93c5fd"
                        font.pixelSize: 11
                    }
                }

                AppButton {
                    visible: root.showCloseButton
                    compact: true
                    text: qsTr("Close")
                    onClicked: root.closeRequested()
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

        ListView {
            id: chatList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 7
            topMargin: 10
            bottomMargin: 10
            leftMargin: 12
            rightMargin: 12
            model: root.chatModel
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Class chat messages")

            Connections {
                target: root.chatModel
                function onActiveIndexChanged() {
                    if (root.chatModel.activeIndex >= 0 && !chatList.moving) {
                        chatList.positionViewAtIndex(root.chatModel.activeIndex, ListView.Contain)
                    }
                }
            }

            delegate: Rectangle {
                id: msgCard

                required property int index
                required property double timeSec
                required property string formattedTime
                required property string sender
                required property string text
                required property bool isPast

                readonly property bool isActive: index === root.chatModel.activeIndex
                readonly property bool consumesSpaceKey: true

                activeFocusOnTab: true
                width: chatList.width - 24
                implicitHeight: contentCol.implicitHeight + 18
                radius: 10
                color: isActive
                       ? "#182842"
                       : (hoverArea.containsMouse ? "#1a2233" : (isPast ? "#151b28" : "#111520"))
                border.width: msgCard.activeFocus ? 2 : 1
                border.color: msgCard.activeFocus ? "#93c5fd" : (isActive ? "#3b82f6" : "#1e2636")

                Accessible.role: Accessible.ListItem
                Accessible.name: qsTr("%1 at %2: %3").arg(msgCard.sender).arg(msgCard.formattedTime).arg(msgCard.text)
                Accessible.description: qsTr("Press Enter to jump to this timestamp")
                Accessible.focusable: true
                Accessible.focused: msgCard.activeFocus

                Keys.onReturnPressed: (event) => {
                    root.seekToRecordingTime(msgCard.timeSec)
                    event.accepted = true
                }
                Keys.onEnterPressed: (event) => {
                    root.seekToRecordingTime(msgCard.timeSec)
                    event.accepted = true
                }
                Keys.onSpacePressed: (event) => {
                    root.seekToRecordingTime(msgCard.timeSec)
                    event.accepted = true
                }

                ColumnLayout {
                    id: contentCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 9
                    spacing: 4

                    RowLayout {
                        Layout.fillWidth: true

                        Label {
                            text: msgCard.sender
                            font.bold: true
                            font.pixelSize: 12
                            color: msgCard.isActive ? "#93c5fd" : "#60a5fa"
                        }

                        Item {
                            Layout.fillWidth: true
                        }

                        Label {
                            text: msgCard.formattedTime
                            font.family: "monospace"
                            font.pixelSize: 11
                            color: "#64748b"
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: msgCard.text
                        wrapMode: Text.Wrap
                        color: msgCard.isPast ? "#e2e8f0" : "#64748b"
                        font.pixelSize: 13
                    }
                }

                MouseArea {
                    id: hoverArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.seekToRecordingTime(msgCard.timeSec)
                }
            }
        }
    }
}
