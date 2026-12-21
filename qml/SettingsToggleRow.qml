import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id: row

    property string title: ""
    property string subtitle: ""
    property bool checked: false

    signal toggled(bool newValue)

    Layout.fillWidth: true
    spacing: 12

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 2

        Label {
            Layout.fillWidth: true
            text: row.title
            color: "#f1f5f9"
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }

        Label {
            Layout.fillWidth: true
            visible: row.subtitle !== ""
            text: row.subtitle
            color: "#94a3b8"
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }
    }

    Rectangle {
        Layout.preferredWidth: 44
        Layout.preferredHeight: 24
        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: false
        radius: 12
        color: row.checked ? "#2563eb" : "#1e293b"
        border.width: 1
        border.color: row.checked ? "#3b82f6" : "#334155"

        Behavior on color { ColorAnimation { duration: 140 } }

        Rectangle {
            width: 18
            height: 18
            y: 3
            x: row.checked ? 23 : 3
            radius: 9
            color: "#ffffff"

            Behavior on x { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: row.toggled(!row.checked)
        }
    }
}
