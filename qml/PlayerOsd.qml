import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Floating translucent OSD pill inspired by KDE Haruna's Osd.qml.
// Never steals keyboard focus or mouse events.
// Screen reader announcements are routed through AccessibilityAnnouncer to avoid duplicate chatter.
Rectangle {
    id: osd

    property string iconText: ""
    property string messageText: ""
    property int displayDurationMs: 1400

    function show(icon, message) {
        osd.iconText = icon || ""
        osd.messageText = message || ""
        osd.opacity = 1.0
        hideTimer.restart()
    }

    function hideNow() {
        hideTimer.stop()
        osd.opacity = 0.0
    }

    visible: opacity > 0.01
    opacity: 0.0
    enabled: false
    z: 35
    Accessible.ignored: true

    implicitWidth: Math.min(parent ? parent.width - 32 : 420, contentRow.implicitWidth + 32)
    implicitHeight: contentRow.implicitHeight + 18
    radius: 12
    color: "#e00f172a"
    border.width: 1
    border.color: "#334155"

    Behavior on opacity {
        NumberAnimation {
            duration: 180
            easing.type: Easing.OutCubic
        }
    }

    Timer {
        id: hideTimer
        interval: osd.displayDurationMs
        repeat: false
        onTriggered: osd.opacity = 0.0
    }

    RowLayout {
        id: contentRow
        anchors.centerIn: parent
        spacing: 8

        Label {
            visible: osd.iconText !== ""
            text: osd.iconText
            color: "#60a5fa"
            font.pixelSize: 15
            font.bold: true
            Accessible.ignored: true
        }

        Label {
            text: osd.messageText
            color: "#f8fafc"
            font.pixelSize: 13
            font.bold: true
            elide: Text.ElideRight
            Layout.maximumWidth: 340
            Accessible.ignored: true
        }
    }
}
