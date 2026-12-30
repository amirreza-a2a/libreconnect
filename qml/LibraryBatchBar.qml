import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    property var batchQueue: null
    property bool isRtl: root.LayoutMirroring.enabled

    readonly property bool isRunning: root.batchQueue !== null && root.batchQueue.running
    readonly property bool hasBatch: root.batchQueue !== null
                                     && (root.batchQueue.running || root.batchQueue.totalCount > 0)

    visible: root.hasBatch
    implicitHeight: root.hasBatch ? (barCol.implicitHeight + 14) : 0
    radius: 8
    color: root.isRunning ? "#111c33" : "#0e1f1b"
    border.width: 1
    border.color: root.isRunning ? "#2563eb" : "#15803d"

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Batch transcription status")

    function localizeDigits(value) {
        const s = String(value)
        if (!root.isRtl) {
            return s
        }
        const map = ["۰", "۱", "۲", "۳", "۴", "۵", "۶", "۷", "۸", "۹"]
        let out = ""
        for (let i = 0; i < s.length; ++i) {
            const code = s.charCodeAt(i)
            out += (code >= 48 && code <= 57) ? map[code - 48] : s.charAt(i)
        }
        return out
    }

    ColumnLayout {
        id: barCol
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 7
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            SpinnerRing {
                visible: root.isRunning
                ringSize: 16
            }

            Label {
                Layout.fillWidth: true
                text: root.batchQueue ? root.batchQueue.statusText : ""
                color: root.isRunning ? "#dbeafe" : "#bbf7d0"
                font.pixelSize: 11
                font.bold: root.isRunning
                elide: Text.ElideRight
            }

            Label {
                visible: root.isRunning && root.batchQueue !== null
                text: {
                    const pct = Math.round((root.batchQueue ? root.batchQueue.overallProgress : 0.0) * 100)
                    return root.isRtl ? (root.localizeDigits(pct) + "٪") : (pct + "%")
                }
                color: "#93c5fd"
                font.pixelSize: 10
                font.bold: true
            }

            AppButton {
                compact: true
                implicitHeight: 22
                leftPadding: 7
                rightPadding: 7
                visible: root.isRunning
                text: qsTr("Cancel")
                Accessible.name: qsTr("Cancel batch transcription")
                onClicked: {
                    if (root.batchQueue) {
                        root.batchQueue.cancel()
                    }
                }
            }

            AppButton {
                compact: true
                implicitHeight: 22
                leftPadding: 6
                rightPadding: 6
                visible: !root.isRunning
                text: "✕"
                Accessible.name: qsTr("Dismiss batch summary")
                onClicked: {
                    if (root.batchQueue) {
                        root.batchQueue.clearFinished()
                    }
                }
            }
        }

        // Overall progress bar (strictly LTR)
        Rectangle {
            Layout.fillWidth: true
            visible: root.isRunning
            implicitHeight: 4
            radius: 2
            color: "#1e293b"
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: false

            Rectangle {
                width: Math.max(4, parent.width * Math.min(1.0, root.batchQueue ? root.batchQueue.overallProgress : 0.0))
                height: parent.height
                radius: 2
                color: "#3b82f6"
            }
        }
    }
}
