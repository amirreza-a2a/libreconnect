import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property LiveRoomClient liveClient
    property int sidebarTab: 0 // 0 = chat, 1 = attendees

    function roleLabel(role) {
        const r = String(role || "").toLowerCase()
        if (r === "host" || r === "owner") return qsTr("Host")
        if (r === "presenter") return qsTr("Presenter")
        return qsTr("Participant")
    }

    Layout.preferredWidth: 310
    Layout.fillHeight: true
    color: "#111622"

    Rectangle {
        anchors {
            top: parent.top
            bottom: parent.bottom
            right: parent.right
        }
        width: 1
        color: "#1e2636"
    }

    ColumnLayout {
        anchors {
            fill: parent
            margins: 12
        }
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            AppButton {
                Layout.fillWidth: true
                compact: true
                primary: root.sidebarTab === 0
                text: qsTr("Chat (%1)").arg(root.liveClient.liveChatMessages.length)
                Accessible.role: Accessible.PageTab
                Accessible.checked: root.sidebarTab === 0
                onClicked: root.sidebarTab = 0
            }

            AppButton {
                Layout.fillWidth: true
                compact: true
                primary: root.sidebarTab === 1
                text: qsTr("Attendees (%1)").arg(root.liveClient.attendees.length)
                Accessible.role: Accessible.PageTab
                Accessible.checked: root.sidebarTab === 1
                onClicked: root.sidebarTab = 1
            }
        }

        // Live Chat tab
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.sidebarTab === 0
            spacing: 8

            ListView {
                id: liveChatList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                model: root.liveClient.liveChatMessages

                onCountChanged: {
                    if (count > 0) {
                        Qt.callLater(() => liveChatList.positionViewAtEnd())
                    }
                }

                delegate: Rectangle {
                    id: chatDelegate
                    required property var modelData
                    width: ListView.view ? ListView.view.width : 260
                    height: chatCol.implicitHeight + 14
                    radius: 8
                    color: "#151c2c"

                    ColumnLayout {
                        id: chatCol
                        anchors {
                            fill: parent
                            margins: 7
                        }
                        spacing: 2

                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                Layout.fillWidth: true
                                text: chatDelegate.modelData.sender
                                color: "#60a5fa"
                                font.pixelSize: 11
                                font.bold: true
                                elide: Text.ElideRight
                            }
                            Label {
                                text: chatDelegate.modelData.time
                                color: "#64748b"
                                font.pixelSize: 10
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: chatDelegate.modelData.text
                            color: "#e2e8f0"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: root.liveClient.liveChatMessages.length === 0
                    color: "#64748b"
                    font.pixelSize: 12
                    text: qsTr("No messages yet.")
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: chatInput.activeFocus ? "#3b82f6" : "#243045"

                    TextInput {
                        id: chatInput
                        activeFocusOnTab: true
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Live chat message")
                        anchors {
                            fill: parent
                            leftMargin: 10
                            rightMargin: 10
                        }
                        verticalAlignment: TextInput.AlignVCenter
                        color: "#e2e8f0"
                        font.pixelSize: 12
                        clip: true
                        enabled: root.liveClient.connected
                        onAccepted: {
                            if (text.trim() !== "") {
                                root.liveClient.sendChatMessage(text)
                                text = ""
                            }
                        }

                        Text {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: root.liveClient.connected ? qsTr("Type a message...") : qsTr("Connect first")
                            color: "#64748b"
                            font.pixelSize: 11
                            visible: !chatInput.text && !chatInput.activeFocus
                        }
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    enabled: root.liveClient.connected && chatInput.text.trim() !== ""
                    text: qsTr("Send")
                    onClicked: {
                        root.liveClient.sendChatMessage(chatInput.text)
                        chatInput.text = ""
                    }
                }
            }
        }

        // Attendees tab
        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.sidebarTab === 1
            clip: true
            spacing: 6
            model: root.liveClient.attendees

            delegate: Rectangle {
                id: attendeeDelegate
                required property var modelData
                width: ListView.view ? ListView.view.width : 260
                height: 40
                radius: 8
                color: "#151c2c"

                RowLayout {
                    anchors {
                        fill: parent
                        leftMargin: 10
                        rightMargin: 10
                    }
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: attendeeDelegate.modelData.name
                        color: "#f1f5f9"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        implicitWidth: roleLbl.implicitWidth + 10
                        implicitHeight: 20
                        radius: 5
                        color: attendeeDelegate.modelData.role === "host" ? "#7c2d12" : "#1e293b"

                        Label {
                            id: roleLbl
                            anchors.centerIn: parent
                            text: root.roleLabel(attendeeDelegate.modelData.role)
                            color: "#cbd5e1"
                            font.pixelSize: 10
                        }
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                visible: root.liveClient.attendees.length === 0
                color: "#64748b"
                font.pixelSize: 12
                text: qsTr("Attendee list is empty.")
            }
        }
    }
}
