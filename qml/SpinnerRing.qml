import QtQuick

Item {
    id: root

    property color accentColor: "#3b82f6"
    property int ringSize: 38

    implicitWidth: ringSize
    implicitHeight: ringSize
    Accessible.ignored: true

    onAccentColorChanged: ringCanvas.requestPaint()

    Canvas {
        id: ringCanvas
        anchors.fill: parent
        Accessible.ignored: true
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const cx = width / 2
            const cy = height / 2
            const r = Math.min(width, height) / 2 - 3
            ctx.lineWidth = 3.2
            ctx.strokeStyle = "#1e293b"
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, Math.PI * 2)
            ctx.stroke()

            ctx.strokeStyle = root.accentColor
            ctx.lineCap = "round"
            ctx.beginPath()
            ctx.arc(cx, cy, r, -Math.PI / 2, Math.PI * 0.45)
            ctx.stroke()
        }

        RotationAnimator on rotation {
            from: 0
            to: 360
            duration: 850
            loops: Animation.Infinite
            running: root.visible
        }
    }
}
