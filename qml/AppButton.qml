import QtQuick
import QtQuick.Controls.Basic

Button {
    id: control

    property bool primary: false
    property bool active: false
    property bool danger: false
    property bool compact: false
    readonly property bool consumesSpaceKey: true

    implicitHeight: compact ? 30 : 36
    leftPadding: compact ? 10 : 14
    rightPadding: compact ? 10 : 14
    topPadding: 0
    bottomPadding: 0
    hoverEnabled: true
    activeFocusOnTab: true
    focusPolicy: Qt.StrongFocus

    Accessible.role: Accessible.Button
    Accessible.name: control.text
    Accessible.checkable: control.checkable
    Accessible.checked: control.checkable ? control.checked : control.active

    Keys.onReturnPressed: (event) => {
        if (control.enabled) {
            control.clicked()
            event.accepted = true
        }
    }
    Keys.onEnterPressed: (event) => {
        if (control.enabled) {
            control.clicked()
            event.accepted = true
        }
    }

    contentItem: Text {
        text: control.text
        font.pixelSize: control.compact ? 12 : 13
        font.weight: (control.primary || control.active || control.danger) ? Font.DemiBold : Font.Normal
        color: !control.enabled
               ? "#5a6375"
               : ((control.primary || control.active || control.danger) ? "#ffffff" : "#e2e8f0")
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        radius: control.compact ? 6 : 8
        color: {
            if (!control.enabled) return "#161b24"
            if (control.danger) {
                if (control.down) return "#991b1b"
                if (control.hovered) return "#dc2626"
                return "#b91c1c"
            }
            if (control.primary) {
                if (control.down) return "#1d4ed8"
                if (control.hovered) return "#3b82f6"
                return "#2563eb"
            }
            if (control.active) {
                if (control.down) return "#1e40af"
                if (control.hovered) return "#2563eb"
                return "#1d4ed8"
            }
            if (control.down) return "#273142"
            if (control.hovered) return "#242d3d"
            return "#1b2230"
        }
        border.width: (control.visualFocus || control.activeFocus) ? 2 : 1
        border.color: (control.visualFocus || control.activeFocus)
                      ? "#93c5fd"
                      : (control.danger
                         ? "#ef4444"
                         : ((control.primary || control.active)
                            ? "#3b82f6"
                            : (control.hovered && control.enabled ? "#3b475e" : "#283244")))
    }
}
