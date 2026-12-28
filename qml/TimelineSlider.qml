import QtQuick
import QtQuick.Controls.Basic

// Pro Timeline Slider inspired by KDE Haruna's HProgressBar.qml:
// - Strictly LTR regardless of RTL Persian app layout
// - Floating hover timestamp + section/bookmark title preview clamped to bounds
// - Visual section ticks (blue) & bookmark markers (amber)
// - Mouse wheel fine seeking, keyboard seeking & scrubStarted/scrubFinished signals
Slider {
    id: control

    property var sectionMarkers: []
    property var bookmarkMarkers: []
    property bool hoveredTrack: false
    property real hoverRatio: 0.0
    property int keyboardStepSeconds: 5
    readonly property bool consumesArrowKeys: true

    signal scrubStarted()
    signal scrubFinished(double targetValue)
    signal wheelSeek(int direction)

    // Timeline always progresses Left-to-Right regardless of RTL app layout
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: false

    implicitHeight: 26
    hoverEnabled: true
    activeFocusOnTab: true

    Accessible.role: Accessible.Slider
    Accessible.name: qsTr("Playback timeline")
    Accessible.description: {
        const cur = control.formatPreviewTime(control.value)
        const total = control.formatPreviewTime(control.to)
        const title = control.previewTitleForTime(Math.floor(control.value))
        return title !== ""
               ? qsTr("%1 of %2, %3").arg(cur).arg(total).arg(title)
               : qsTr("%1 of %2").arg(cur).arg(total)
    }

    Keys.onLeftPressed: (event) => {
        if (!control.enabled) return
        const step = (event.modifiers & Qt.ShiftModifier) ? 30 : control.keyboardStepSeconds
        const target = Math.max(control.from, control.value - step)
        control.value = target
        control.scrubFinished(target)
        event.accepted = true
    }
    Keys.onRightPressed: (event) => {
        if (!control.enabled) return
        const step = (event.modifiers & Qt.ShiftModifier) ? 30 : control.keyboardStepSeconds
        const target = Math.min(control.to, control.value + step)
        control.value = target
        control.scrubFinished(target)
        event.accepted = true
    }
    Keys.onPressed: (event) => {
        if (!control.enabled) return
        if (event.key === Qt.Key_PageUp) {
            const target = Math.min(control.to, control.value + 60)
            control.value = target
            control.scrubFinished(target)
            event.accepted = true
        } else if (event.key === Qt.Key_PageDown) {
            const target = Math.max(control.from, control.value - 60)
            control.value = target
            control.scrubFinished(target)
            event.accepted = true
        } else if (event.key === Qt.Key_Home) {
            control.value = control.from
            control.scrubFinished(control.from)
            event.accepted = true
        } else if (event.key === Qt.Key_End) {
            control.value = control.to
            control.scrubFinished(control.to)
            event.accepted = true
        }
    }

    function formatPreviewTime(sec) {
        const total = Math.max(0, Math.floor(sec))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (n) => n < 10 ? "0" + n : "" + n
        return h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
    }

    function previewTitleForTime(sec) {
        const span = Math.max(1.0, control.to - control.from)
        const snapWindow = Math.max(8.0, span * 0.018)

        // Prioritize nearby bookmark label if hovering close to one
        if (control.bookmarkMarkers && control.bookmarkMarkers.length > 0) {
            let bestBm = ""
            let bestDist = snapWindow
            for (let i = 0; i < control.bookmarkMarkers.length; i++) {
                const bm = control.bookmarkMarkers[i]
                const d = Math.abs(bm.timeSec - sec)
                if (d <= bestDist) {
                    bestDist = d
                    bestBm = "★ " + bm.label
                }
            }
            if (bestBm !== "") {
                return bestBm
            }
        }

        // Otherwise show the active PDF/Whiteboard section at this timestamp
        if (control.sectionMarkers && control.sectionMarkers.length > 0) {
            let activeLabel = ""
            for (let j = 0; j < control.sectionMarkers.length; j++) {
                const s = control.sectionMarkers[j]
                if (s.timeSec <= sec + 0.5) {
                    activeLabel = s.label
                }
            }
            return activeLabel
        }
        return ""
    }

    onPressedChanged: {
        if (!control.enabled) {
            return
        }
        if (pressed) {
            control.scrubStarted()
        } else {
            control.scrubFinished(control.value)
        }
    }

    // Track hover & wheel capture layer (passes left-button press/drag through to Slider)
    MouseArea {
        id: hoverCapture
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.NoButton
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor

        onEntered: control.hoveredTrack = true
        onExited: control.hoveredTrack = false
        onPositionChanged: (mouse) => {
            const avail = Math.max(1, control.availableWidth)
            const relX = mouse.x - control.leftPadding
            control.hoverRatio = Math.max(0.0, Math.min(1.0, relX / avail))
        }
        onWheel: (wheel) => {
            if (!control.enabled) {
                return
            }
            if (wheel.angleDelta.y > 0) {
                control.wheelSeek(1)
                wheel.accepted = true
            } else if (wheel.angleDelta.y < 0) {
                control.wheelSeek(-1)
                wheel.accepted = true
            }
        }
    }

    // Floating hover timestamp + section/bookmark tooltip
    Rectangle {
        id: hoverPill
        visible: control.enabled && (control.hoveredTrack || control.pressed)
        Accessible.ignored: true
        z: 40
        readonly property real activeRatio: control.pressed ? control.visualPosition : control.hoverRatio
        readonly property double previewSec: control.from + activeRatio * Math.max(0, control.to - control.from)
        readonly property int previewWholeSec: Math.floor(previewSec)
        readonly property string previewSubtitle: control.previewTitleForTime(previewWholeSec)

        width: Math.min(260, Math.max(66, previewCol.implicitWidth + 20))
        height: previewCol.implicitHeight + 12
        radius: 8
        color: "#f20f172a"
        border.width: 1
        border.color: "#3b82f6"

        x: {
            const rawX = control.leftPadding + activeRatio * control.availableWidth - width / 2
            return Math.max(0, Math.min(control.width - width, rawX))
        }
        y: -height - 8

        Column {
            id: previewCol
            anchors.centerIn: parent
            spacing: 2

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: control.formatPreviewTime(hoverPill.previewWholeSec)
                color: "#f8fafc"
                font.family: "monospace"
                font.pixelSize: 12
                font.bold: true
            }

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: hoverPill.previewSubtitle !== ""
                text: hoverPill.previewSubtitle
                color: "#93c5fd"
                font.pixelSize: 11
                elide: Text.ElideRight
                width: Math.min(implicitWidth, 236)
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }

    background: Rectangle {
        id: trackBg
        x: control.leftPadding
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: control.availableWidth
        height: (control.hoveredTrack || control.pressed || control.activeFocus) ? 8 : 6
        radius: height / 2
        color: "#222a38"
        border.width: (control.visualFocus || control.activeFocus) ? 1 : 0
        border.color: "#93c5fd"

        Behavior on height {
            NumberAnimation { duration: 100 }
        }

        // Subtle hover preview ghost fill
        Rectangle {
            visible: control.enabled && control.hoveredTrack && !control.pressed
            width: control.hoverRatio * parent.width
            height: parent.height
            radius: parent.radius
            color: "#334155"
        }

        // Played progress fill
        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: parent.radius
            color: control.enabled ? "#3b82f6" : "#334155"
        }

        // PDF / Whiteboard section ticks (light blue)
        Repeater {
            model: control.sectionMarkers

            Rectangle {
                required property var modelData
                readonly property real ratio: control.to > 0 ? Math.max(0, Math.min(1, modelData.timeSec / control.to)) : 0
                x: ratio * trackBg.width - 1
                y: -2
                width: 2
                height: trackBg.height + 4
                radius: 1
                color: "#93c5fd"
                opacity: 0.85
                visible: control.enabled && modelData.timeSec > 0.5
                Accessible.ignored: true
            }
        }

        // User bookmark ticks (amber gold)
        Repeater {
            model: control.bookmarkMarkers

            Rectangle {
                required property var modelData
                readonly property real ratio: control.to > 0 ? Math.max(0, Math.min(1, modelData.timeSec / control.to)) : 0
                x: ratio * trackBg.width - 2
                y: -3
                width: 4
                height: trackBg.height + 6
                radius: 2
                color: "#f59e0b"
                border.width: 1
                border.color: "#0f172a"
                visible: control.enabled
                Accessible.ignored: true
            }
        }
    }

    handle: Rectangle {
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: (control.pressed || control.hoveredTrack || control.activeFocus) ? 16 : 13
        height: width
        radius: width / 2
        color: (control.pressed || control.activeFocus) ? "#93c5fd" : "#f8fafc"
        border.width: 2
        border.color: (control.visualFocus || control.activeFocus) ? "#ffffff" : "#3b82f6"
        visible: control.enabled

        Behavior on width {
            NumberAnimation { duration: 90 }
        }
    }
}
