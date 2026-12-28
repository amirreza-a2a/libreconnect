import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Popup {
    id: root

    required property LiveRoomClient liveClient

    anchors.centerIn: parent
    width: Math.max(0, Math.min(parent ? parent.width - 48 : 380, 380))
    modal: true
    padding: 16
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: 12
        color: "#111622"
        border.width: 1
        border.color: "#243045"
    }

    component DeviceCombo: ComboBox {
        id: combo

        property var devices: []
        property string selectedId: ""
        property string emptyText: ""

        signal deviceSelected(string deviceId)

        Layout.fillWidth: true
        Layout.preferredHeight: 34
        model: combo.devices
        textRole: "label"
        enabled: Boolean(combo.devices && combo.devices.length > 0)
        currentIndex: {
            const devs = combo.devices || []
            for (let i = 0; i < devs.length; ++i) {
                if (String(devs[i].id || "") === combo.selectedId) return i
            }
            return devs.length > 0 ? 0 : -1
        }

        background: Rectangle {
            radius: 8
            color: combo.hovered ? "#1e293b" : "#151c2c"
            border.width: combo.activeFocus ? 2 : 1
            border.color: combo.activeFocus ? "#93c5fd" : "#243045"
        }

        contentItem: Label {
            leftPadding: 10
            rightPadding: 24
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            color: "#e2e8f0"
            font.pixelSize: 12
            text: (combo.currentIndex >= 0 && combo.devices && combo.currentIndex < combo.devices.length)
                  ? combo.devices[combo.currentIndex].label
                  : combo.emptyText
        }

        popup: Popup {
            y: combo.height + 4
            width: combo.width
            padding: 4
            background: Rectangle {
                radius: 8
                color: "#111622"
                border.width: 1
                border.color: "#2563eb"
            }
            contentItem: ListView {
                clip: true
                implicitHeight: Math.min(contentHeight, 200)
                model: combo.popup.visible ? combo.delegateModel : null
            }
        }

        delegate: Component {
            ItemDelegate {
                id: itemDelegate
                required property var modelData
                required property int index
                width: ListView.view ? ListView.view.width : 280
                highlighted: combo.highlightedIndex === itemDelegate.index
                contentItem: Label {
                    text: itemDelegate.modelData.label
                    color: "#f1f5f9"
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                background: Rectangle {
                    visible: itemDelegate.highlighted
                    radius: 6
                    color: "#1e293b"
                }
            }
        }

        onActivated: (idx) => {
            if (idx >= 0 && combo.devices && idx < combo.devices.length) {
                combo.deviceSelected(String(combo.devices[idx].id || ""))
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Label {
                Layout.fillWidth: true
                text: qsTr("Microphone & Webcam Settings")
                color: "#f1f5f9"
                font.pixelSize: 13
                font.bold: true
            }

            AppButton {
                compact: true
                text: "↻"
                Accessible.name: qsTr("Refresh device list")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Refresh device list")
                onClicked: root.liveClient.refreshMediaDevices()
            }

            AppButton {
                compact: true
                text: "✕"
                Accessible.name: qsTr("Close device settings")
                onClicked: root.close()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Label {
                text: qsTr("Input Microphone")
                color: "#94a3b8"
                font.pixelSize: 11
            }

            DeviceCombo {
                Accessible.name: qsTr("Input Microphone")
                devices: root.liveClient.audioInputDevices
                selectedId: root.liveClient.selectedAudioDeviceId
                emptyText: qsTr("No microphones found")
                onDeviceSelected: (deviceId) => {
                    root.liveClient.selectedAudioDeviceId = deviceId
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Label {
                text: qsTr("Camera (Webcam)")
                color: "#94a3b8"
                font.pixelSize: 11
            }

            DeviceCombo {
                Accessible.name: qsTr("Camera (Webcam)")
                devices: root.liveClient.videoInputDevices
                selectedId: root.liveClient.selectedVideoDeviceId
                emptyText: qsTr("No webcams found")
                onDeviceSelected: (deviceId) => {
                    root.liveClient.selectedVideoDeviceId = deviceId
                }
            }
        }
    }
}
