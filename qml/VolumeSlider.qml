import QtQuick
import QtQuick.Controls.Basic

Slider {
    id: control

    property bool boosted: control.value > 100
    readonly property bool consumesArrowKeys: true

    implicitHeight: 24
    from: 0
    to: 200
    stepSize: 5
    activeFocusOnTab: true

    Accessible.role: Accessible.Slider
    Accessible.name: qsTr("Volume")
    Accessible.description: control.boosted
                            ? qsTr("%1 percent (boosted)").arg(Math.round(control.value))
                            : qsTr("%1 percent").arg(Math.round(control.value))

    background: Rectangle {
        x: control.leftPadding
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: control.availableWidth
        height: (control.visualFocus || control.activeFocus) ? 6 : 4
        radius: height / 2
        color: "#222a38"
        border.width: (control.visualFocus || control.activeFocus) ? 1 : 0
        border.color: "#93c5fd"

        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: parent.radius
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
            Accessible.ignored: true
        }
    }

    handle: Rectangle {
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: (control.visualFocus || control.activeFocus) ? 14 : 12
        height: width
        radius: width / 2
        color: "#f8fafc"
        border.width: 2
        border.color: (control.visualFocus || control.activeFocus)
                      ? "#93c5fd"
                      : (control.boosted ? "#f59e0b" : "#3b82f6")
    }
}
