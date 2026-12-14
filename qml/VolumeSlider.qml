import QtQuick
import QtQuick.Controls.Basic

Slider {
    id: control

    property bool boosted: control.value > 100

    implicitHeight: 24
    from: 0
    to: 200
    stepSize: 5

    background: Rectangle {
        x: control.leftPadding
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: control.availableWidth
        height: 4
        radius: 2
        color: "#222a38"

        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: 2
            color: control.boosted ? "#f59e0b" : "#3b82f6"
        }

        // 100% unity gain tick divider
        Rectangle {
            x: parent.width * 0.5 - 1
            y: -2
            width: 2
            height: parent.height + 4
            radius: 1
            color: "#64748b"
        }
    }

    handle: Rectangle {
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: 12
        height: 12
        radius: 6
        color: "#f8fafc"
        border.width: 2
        border.color: control.boosted ? "#f59e0b" : "#3b82f6"
    }
}
