import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: card

    property string heading: ""
    default property alias bodyData: innerCol.data

    Layout.fillWidth: true
    implicitHeight: cardCol.implicitHeight + 28
    radius: 12
    color: "#0d121c"
    border.width: 1
    border.color: "#1e293b"

    ColumnLayout {
        id: cardCol
        anchors {
            left: parent.left
            right: parent.right
            top: parent.top
            margins: 14
        }
        spacing: 12

        Label {
            text: card.heading
            Accessible.role: Accessible.Heading
            color: "#93c5fd"
            font.pixelSize: 13
            font.bold: true
        }

        ColumnLayout {
            id: innerCol
            Layout.fillWidth: true
            spacing: 12
        }
    }
}
