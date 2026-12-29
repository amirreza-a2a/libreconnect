import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property DeckPdfExporter deckPdfExporter
    required property TimelineEngine timelineEngine

    signal cropApplied(rect cropRect)
    signal closed()

    property real cropX: 0.0
    property real cropY: 0.0
    property real cropW: 1.0
    property real cropH: 1.0
    property double previewTimeSec: 0.0
    property bool syncingSlider: false

    readonly property real minCropSize: 0.10
    readonly property bool hasCrop: root.cropX > 0.001 || root.cropY > 0.001
                                    || root.cropW < 0.999 || root.cropH < 0.999

    function formatTime(sec) {
        const total = Math.max(0, Math.floor(sec))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (v) => (v < 10 ? "0" + v : "" + v)
        return h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
    }

    function setNormalizedCrop(x, y, w, h) {
        const clampedX = Math.max(0.0, Math.min(1.0 - root.minCropSize, x))
        const clampedY = Math.max(0.0, Math.min(1.0 - root.minCropSize, y))
        const clampedW = Math.max(root.minCropSize, Math.min(1.0 - clampedX, w))
        const clampedH = Math.max(root.minCropSize, Math.min(1.0 - clampedY, h))
        if (clampedX <= 0.001 && clampedY <= 0.001 && clampedW >= 0.999 && clampedH >= 0.999) {
            root.cropX = 0.0
            root.cropY = 0.0
            root.cropW = 1.0
            root.cropH = 1.0
        } else {
            root.cropX = clampedX
            root.cropY = clampedY
            root.cropW = clampedW
            root.cropH = clampedH
        }
    }

    function openWithCrop(initialRect) {
        if (initialRect && initialRect.width > 0 && initialRect.height > 0) {
            root.setNormalizedCrop(initialRect.x, initialRect.y, initialRect.width, initialRect.height)
        } else {
            root.setNormalizedCrop(0.0, 0.0, 1.0, 1.0)
        }
        const totalDur = Math.max(1.0, root.timelineEngine.totalDuration)
        const initialSec = Math.min(totalDur * 0.25, 120.0)
        root.syncingSlider = true
        root.previewTimeSec = Math.max(0.0, Math.min(totalDur, initialSec))
        root.syncingSlider = false
        root.visible = true
        root.deckPdfExporter.loadCropPreviewFrame(root.timelineEngine, root.previewTimeSec)
        Qt.callLater(() => {
            if (root.visible) {
                applyBtn.forceActiveFocus()
            }
        })
    }

    function closeDialog() {
        previewDebounceTimer.stop()
        root.visible = false
        root.closed()
    }

    anchors.fill: parent
    z: 20
    visible: false
    color: "#cc020617"
    focus: true

    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Select slide crop area")

    onVisibleChanged: {
        if (visible) {
            Qt.callLater(() => {
                if (root.visible) {
                    applyBtn.forceActiveFocus()
                }
            })
        }
    }

    Keys.onEscapePressed: (event) => {
        root.closeDialog()
        event.accepted = true
    }

    Keys.onReturnPressed: (event) => {
        root.cropApplied(Qt.rect(root.cropX, root.cropY, root.cropW, root.cropH))
        root.closeDialog()
        event.accepted = true
    }

    Keys.onEnterPressed: (event) => {
        root.cropApplied(Qt.rect(root.cropX, root.cropY, root.cropW, root.cropH))
        root.closeDialog()
        event.accepted = true
    }

    // Block clicks from reaching the underlying ExportDialog
    MouseArea {
        anchors.fill: parent
        onClicked: {}
    }

    Timer {
        id: previewDebounceTimer
        interval: 220
        repeat: false
        onTriggered: {
            if (root.visible && root.timelineEngine.loaded) {
                root.deckPdfExporter.loadCropPreviewFrame(root.timelineEngine, root.previewTimeSec)
            }
        }
    }

    Rectangle {
        id: panel
        anchors.centerIn: parent
        width: Math.min(root.width - 32, 920)
        height: Math.min(root.height - 32, 680)
        radius: 16
        color: "#0f1522"
        border.width: 1
        border.color: "#253147"

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 62
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 16
                    color: "#131926"
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: "#1e2636"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Select Slide Crop Area")
                            color: "#f8fafc"
                            font.pixelSize: 15
                            font.bold: true
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Drag on the frame or edges to keep only the slide content; excluded toolbars and taskbars are removed from both detection and PDF.")
                            color: "#94a3b8"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }

                    AppButton {
                        id: closeBtn
                        compact: true
                        text: qsTr("Close")
                        onClicked: root.closeDialog()
                    }
                }
            }

            // Interactive Frame Preview Canvas
            Item {
                id: previewStage
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 14
                LayoutMirroring.enabled: false
                LayoutMirroring.childrenInherit: false

                Rectangle {
                    anchors.fill: parent
                    radius: 10
                    color: "#050811"
                    border.width: 1
                    border.color: "#1e293b"
                    clip: true

                    Image {
                        id: previewImg
                        anchors.fill: parent
                        anchors.margins: 8
                        source: root.deckPdfExporter.cropPreviewUrl
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                        sourceSize: Qt.size(1280, 720)
                        Accessible.ignored: true
                    }

                    // Overlay anchored to exact painted image bounds
                    Item {
                        id: imageBounds
                        readonly property real paintedW: previewImg.paintedWidth
                        readonly property real paintedH: previewImg.paintedHeight
                        visible: paintedW > 8 && paintedH > 8 && previewImg.status === Image.Ready
                        x: previewImg.x + (previewImg.width - paintedW) * 0.5
                        y: previewImg.y + (previewImg.height - paintedH) * 0.5
                        width: paintedW
                        height: paintedH

                        readonly property real selX: root.cropX * width
                        readonly property real selY: root.cropY * height
                        readonly property real selW: root.cropW * width
                        readonly property real selH: root.cropH * height

                        // Dimmed outside scrim (4 rectangles around selection)
                        Rectangle {
                            x: 0
                            y: 0
                            width: imageBounds.width
                            height: Math.max(0, imageBounds.selY)
                            color: "#a6020617"
                        }
                        Rectangle {
                            x: 0
                            y: imageBounds.selY + imageBounds.selH
                            width: imageBounds.width
                            height: Math.max(0, imageBounds.height - (imageBounds.selY + imageBounds.selH))
                            color: "#a6020617"
                        }
                        Rectangle {
                            x: 0
                            y: imageBounds.selY
                            width: Math.max(0, imageBounds.selX)
                            height: imageBounds.selH
                            color: "#a6020617"
                        }
                        Rectangle {
                            x: imageBounds.selX + imageBounds.selW
                            y: imageBounds.selY
                            width: Math.max(0, imageBounds.width - (imageBounds.selX + imageBounds.selW))
                            height: imageBounds.selH
                            color: "#a6020617"
                        }

                        // Crisp selection frame
                        Rectangle {
                            id: selectionBox
                            x: imageBounds.selX
                            y: imageBounds.selY
                            width: imageBounds.selW
                            height: imageBounds.selH
                            color: "transparent"
                            border.width: 2
                            border.color: "#38bdf8"

                            // Subtle rule-of-thirds guides while dragging
                            Rectangle {
                                visible: cropDragArea.dragMode !== ""
                                x: parent.width / 3
                                y: 0
                                width: 1
                                height: parent.height
                                color: "#4d38bdf8"
                            }
                            Rectangle {
                                visible: cropDragArea.dragMode !== ""
                                x: (parent.width * 2) / 3
                                y: 0
                                width: 1
                                height: parent.height
                                color: "#4d38bdf8"
                            }
                            Rectangle {
                                visible: cropDragArea.dragMode !== ""
                                x: 0
                                y: parent.height / 3
                                width: parent.width
                                height: 1
                                color: "#4d38bdf8"
                            }
                            Rectangle {
                                visible: cropDragArea.dragMode !== ""
                                x: 0
                                y: (parent.height * 2) / 3
                                width: parent.width
                                height: 1
                                color: "#4d38bdf8"
                            }

                            // 8 resize handles (4 corners + 4 edge midpoints)
                            Repeater {
                                model: [
                                    { rx: 0.0, ry: 0.0 },
                                    { rx: 0.5, ry: 0.0 },
                                    { rx: 1.0, ry: 0.0 },
                                    { rx: 1.0, ry: 0.5 },
                                    { rx: 1.0, ry: 1.0 },
                                    { rx: 0.5, ry: 1.0 },
                                    { rx: 0.0, ry: 1.0 },
                                    { rx: 0.0, ry: 0.5 }
                                ]

                                Rectangle {
                                    required property var modelData
                                    width: 10
                                    height: 10
                                    radius: 2
                                    x: selectionBox.width * modelData.rx - 5
                                    y: selectionBox.height * modelData.ry - 5
                                    color: "#f8fafc"
                                    border.width: 1.5
                                    border.color: "#0284c7"
                                }
                            }
                        }

                        MouseArea {
                            id: cropDragArea
                            anchors.fill: parent
                            hoverEnabled: true

                            property string dragMode: ""
                            property real startMouseX: 0
                            property real startMouseY: 0
                            property real startCropX: 0
                            property real startCropY: 0
                            property real startCropW: 1
                            property real startCropH: 1

                            function hitTest(mx, my) {
                                const tol = 11
                                const left = imageBounds.selX
                                const right = imageBounds.selX + imageBounds.selW
                                const top = imageBounds.selY
                                const bottom = imageBounds.selY + imageBounds.selH

                                const nearL = Math.abs(mx - left) <= tol && my >= top - tol && my <= bottom + tol
                                const nearR = Math.abs(mx - right) <= tol && my >= top - tol && my <= bottom + tol
                                const nearT = Math.abs(my - top) <= tol && mx >= left - tol && mx <= right + tol
                                const nearB = Math.abs(my - bottom) <= tol && mx >= left - tol && mx <= right + tol

                                if (nearL && nearT) return "nw"
                                if (nearR && nearT) return "ne"
                                if (nearL && nearB) return "sw"
                                if (nearR && nearB) return "se"
                                if (nearT) return "n"
                                if (nearB) return "s"
                                if (nearL) return "w"
                                if (nearR) return "e"

                                if (mx >= left && mx <= right && my >= top && my <= bottom) {
                                    return "move"
                                }
                                return "new"
                            }

                            function cursorForMode(mode) {
                                if (mode === "nw" || mode === "se") return Qt.SizeFDiagCursor
                                if (mode === "ne" || mode === "sw") return Qt.SizeBDiagCursor
                                if (mode === "n" || mode === "s") return Qt.SizeVerCursor
                                if (mode === "e" || mode === "w") return Qt.SizeHorCursor
                                if (mode === "move") return Qt.SizeAllCursor
                                return Qt.CrossCursor
                            }

                            cursorShape: cropDragArea.dragMode !== ""
                                         ? cropDragArea.cursorForMode(cropDragArea.dragMode)
                                         : cropDragArea.cursorForMode(cropDragArea.hitTest(mouseX, mouseY))

                            onPressed: (mouse) => {
                                cropDragArea.dragMode = cropDragArea.hitTest(mouse.x, mouse.y)
                                cropDragArea.startMouseX = mouse.x
                                cropDragArea.startMouseY = mouse.y
                                cropDragArea.startCropX = root.cropX
                                cropDragArea.startCropY = root.cropY
                                cropDragArea.startCropW = root.cropW
                                cropDragArea.startCropH = root.cropH
                            }

                            onPositionChanged: (mouse) => {
                                if (!pressed || cropDragArea.dragMode === "" || imageBounds.width <= 0 || imageBounds.height <= 0) {
                                    return
                                }
                                const dx = (mouse.x - cropDragArea.startMouseX) / imageBounds.width
                                const dy = (mouse.y - cropDragArea.startMouseY) / imageBounds.height
                                const minS = root.minCropSize
                                const sx = cropDragArea.startCropX
                                const sy = cropDragArea.startCropY
                                const sr = sx + cropDragArea.startCropW
                                const sb = sy + cropDragArea.startCropH

                                if (cropDragArea.dragMode === "move") {
                                    const nx = Math.max(0.0, Math.min(1.0 - cropDragArea.startCropW, sx + dx))
                                    const ny = Math.max(0.0, Math.min(1.0 - cropDragArea.startCropH, sy + dy))
                                    root.setNormalizedCrop(nx, ny, cropDragArea.startCropW, cropDragArea.startCropH)
                                } else if (cropDragArea.dragMode === "new") {
                                    const x0 = Math.max(0.0, Math.min(1.0, cropDragArea.startMouseX / imageBounds.width))
                                    const y0 = Math.max(0.0, Math.min(1.0, cropDragArea.startMouseY / imageBounds.height))
                                    const x1 = Math.max(0.0, Math.min(1.0, mouse.x / imageBounds.width))
                                    const y1 = Math.max(0.0, Math.min(1.0, mouse.y / imageBounds.height))
                                    const nx = Math.min(x0, x1)
                                    const ny = Math.min(y0, y1)
                                    const nw = Math.max(minS, Math.abs(x1 - x0))
                                    const nh = Math.max(minS, Math.abs(y1 - y0))
                                    root.setNormalizedCrop(nx, ny, nw, nh)
                                } else {
                                    let nl = sx
                                    let nt = sy
                                    let nr = sr
                                    let nb = sb
                                    if (cropDragArea.dragMode.indexOf("w") !== -1) {
                                        nl = Math.max(0.0, Math.min(sr - minS, sx + dx))
                                    }
                                    if (cropDragArea.dragMode.indexOf("e") !== -1) {
                                        nr = Math.min(1.0, Math.max(sx + minS, sr + dx))
                                    }
                                    if (cropDragArea.dragMode.indexOf("n") !== -1) {
                                        nt = Math.max(0.0, Math.min(sb - minS, sy + dy))
                                    }
                                    if (cropDragArea.dragMode.indexOf("s") !== -1) {
                                        nb = Math.min(1.0, Math.max(sy + minS, sb + dy))
                                    }
                                    root.setNormalizedCrop(nl, nt, nr - nl, nb - nt)
                                }
                            }

                            onReleased: {
                                cropDragArea.dragMode = ""
                            }

                            onCanceled: {
                                cropDragArea.dragMode = ""
                            }
                        }
                    }

                    // Loading overlay
                    Rectangle {
                        anchors.fill: parent
                        visible: root.deckPdfExporter.cropPreviewLoading
                        color: "#80020617"

                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 8

                            SpinnerRing {
                                Layout.alignment: Qt.AlignHCenter
                            }

                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: qsTr("Loading sample frame...")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                            }
                        }
                    }

                    // Error overlay
                    Label {
                        anchors.centerIn: parent
                        width: Math.min(parent.width - 40, 480)
                        visible: !root.deckPdfExporter.cropPreviewLoading && root.deckPdfExporter.cropPreviewError !== ""
                        text: root.deckPdfExporter.cropPreviewError
                        color: "#fca5a5"
                        font.pixelSize: 12
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                }
            }

            // Presets & Frame Timestamp Scrubber Bar
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 10
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Label {
                        text: qsTr("Quick presets:")
                        color: "#94a3b8"
                        font.pixelSize: 11
                    }

                    AppButton {
                        compact: true
                        active: !root.hasCrop
                        text: qsTr("Full Frame")
                        onClicked: root.setNormalizedCrop(0.0, 0.0, 1.0, 1.0)
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Hide Taskbar")
                        onClicked: root.setNormalizedCrop(0.0, 0.0, 1.0, 0.94)
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Hide Top & Bottom")
                        onClicked: root.setNormalizedCrop(0.0, 0.12, 1.0, 0.82)
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Center Document")
                        onClicked: root.setNormalizedCrop(0.18, 0.12, 0.64, 0.82)
                    }

                    Item { Layout.fillWidth: true }

                    Label {
                        text: "\u2066" + Math.round(root.cropW * 100) + "% × " + Math.round(root.cropH * 100) + "%\u2069"
                        color: root.hasCrop ? "#38bdf8" : "#94a3b8"
                        font.family: "monospace"
                        font.pixelSize: 11
                        font.bold: true
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Label {
                        text: qsTr("Preview frame time:")
                        color: "#94a3b8"
                        font.pixelSize: 11
                    }

                    Label {
                        Layout.preferredWidth: 58
                        text: "\u2066" + root.formatTime(root.previewTimeSec) + "\u2069"
                        color: "#e2e8f0"
                        font.family: "monospace"
                        font.pixelSize: 11
                    }

                    Slider {
                        id: timeSlider
                        Layout.fillWidth: true
                        from: 0.0
                        to: Math.max(1.0, root.timelineEngine.totalDuration)
                        value: root.previewTimeSec
                        Accessible.name: qsTr("Preview frame timestamp")
                        onMoved: {
                            if (!root.syncingSlider) {
                                root.previewTimeSec = value
                                previewDebounceTimer.restart()
                            }
                        }
                    }

                    Label {
                        Layout.preferredWidth: 58
                        horizontalAlignment: Text.AlignRight
                        text: "\u2066" + root.formatTime(root.timelineEngine.totalDuration) + "\u2069"
                        color: "#94a3b8"
                        font.family: "monospace"
                        font.pixelSize: 11
                    }
                }
            }

            // Footer
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 54
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 16
                    color: "#131926"
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 1
                    color: "#1e2636"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 10

                    AppButton {
                        compact: true
                        enabled: root.hasCrop
                        text: qsTr("Reset Crop")
                        onClicked: root.setNormalizedCrop(0.0, 0.0, 1.0, 1.0)
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        compact: true
                        text: qsTr("Cancel")
                        onClicked: root.closeDialog()
                    }

                    AppButton {
                        id: applyBtn
                        primary: true
                        compact: true
                        text: qsTr("Apply Crop")
                        onClicked: {
                            root.cropApplied(Qt.rect(root.cropX, root.cropY, root.cropW, root.cropH))
                            root.closeDialog()
                        }
                    }
                }
            }
        }
    }
}
