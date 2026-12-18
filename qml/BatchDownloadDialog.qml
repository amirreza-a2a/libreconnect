import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property RecordingQueueModel queueModel

    signal playDownloadedZipRequested(string filePath)
    signal closed()

    property string searchQuery: ""

    color: "#cc05080f"

    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (!root.queueModel.running) {
                root.closed()
            }
        }
    }

    Rectangle {
        id: dialogCard
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 780)
        height: Math.min(parent.height - 48, 690)
        radius: 16
        color: "#111622"
        border.width: 1
        border.color: "#2563eb"

        MouseArea {
            anchors.fill: parent
            onClicked: {}
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 74
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 16
                    color: "#131926"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    spacing: 10

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3

                        Label {
                            Layout.fillWidth: true
                            text: root.queueModel.courseName !== ""
                                  ? qsTr("دانلود گروهی جلسات — %1").arg(root.queueModel.courseName)
                                  : qsTr("دانلود گروهی جلسات ضبط‌شده")
                            font.pixelSize: 16
                            font.bold: true
                            color: "#f8fafc"
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: {
                                let parts = []
                                if (root.queueModel.teacherName !== "") parts.push(root.queueModel.teacherName)
                                if (root.queueModel.semester !== "") parts.push(root.queueModel.semester)
                                parts.push(qsTr("مسیر ذخیره: %1").arg(root.queueModel.targetFolder))
                                return parts.join("  •  ")
                            }
                            font.pixelSize: 11
                            color: "#94a3b8"
                            elide: Text.ElideMiddle
                        }
                    }

                    AppButton {
                        compact: true
                        text: qsTr("باز کردن پوشه")
                        onClicked: root.queueModel.openTargetFolder()
                    }

                    AppButton {
                        compact: true
                        text: root.queueModel.running ? qsTr("مخفی کردن") : qsTr("بستن")
                        onClicked: root.closed()
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: "#1e2636"
                }
            }

            // Selection & filter toolbar
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 50
                color: "#0e131d"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 8

                    AppButton {
                        compact: true
                        enabled: !root.queueModel.running
                        text: qsTr("انتخاب همه (%1)").arg(root.queueModel.totalCount)
                        onClicked: root.queueModel.selectAll()
                    }

                    AppButton {
                        compact: true
                        enabled: !root.queueModel.running
                        text: qsTr("فقط دانلودنشده‌ها")
                        onClicked: root.queueModel.selectNotDownloaded()
                    }

                    AppButton {
                        compact: true
                        enabled: !root.queueModel.running
                        text: qsTr("لغو انتخاب")
                        onClicked: root.queueModel.selectNone()
                    }

                    Item { Layout.fillWidth: true }

                    Rectangle {
                        Layout.preferredWidth: 215
                        Layout.preferredHeight: 30
                        radius: 7
                        color: "#0b0e14"
                        border.width: 1
                        border.color: filterInput.activeFocus ? "#3b82f6" : "#243045"

                        TextInput {
                            id: filterInput
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            verticalAlignment: TextInput.AlignVCenter
                            color: "#e2e8f0"
                            font.pixelSize: 12
                            clip: true
                            onTextChanged: root.searchQuery = text.trim().toLowerCase()

                            Label {
                                anchors.fill: parent
                                verticalAlignment: Text.AlignVCenter
                                text: qsTr("جست‌وجو در جلسات...")
                                color: "#64748b"
                                font.pixelSize: 11
                                visible: filterInput.text === "" && !filterInput.activeFocus
                            }
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: "#1e2636"
                }
            }

            // Sessions list (spacing: 0 so filtered-out rows take strictly 0px height)
            ListView {
                id: sessionList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 0
                topMargin: 10
                bottomMargin: 6
                leftMargin: 14
                rightMargin: 14
                model: root.queueModel

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                }

                delegate: Item {
                    id: rowWrapper

                    required property int index
                    required property string rowNumber
                    required property string date
                    required property string time
                    required property string title
                    required property string filePath
                    required property bool selected
                    required property bool existsOnDisk
                    required property string status
                    required property double progress
                    required property string statusText

                    readonly property bool matchesFilter: root.searchQuery === ""
                                                          || title.toLowerCase().indexOf(root.searchQuery) !== -1
                                                          || date.toLowerCase().indexOf(root.searchQuery) !== -1
                                                          || rowNumber.toLowerCase().indexOf(root.searchQuery) !== -1

                    visible: matchesFilter
                    width: sessionList.width - 28
                    height: matchesFilter ? (rowCard.height + 6) : 0

                    Rectangle {
                        id: rowCard
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: Math.max(54, rowLayout.implicitHeight + 16)
                        radius: 10
                        color: rowWrapper.status === "downloading"
                               ? "#15233b"
                               : (rowWrapper.selected ? "#141d2e" : "#0d121c")
                        border.width: 1
                        border.color: {
                            if (rowWrapper.status === "downloading") return "#3b82f6"
                            if (rowWrapper.status === "error") return "#991b1b"
                            if (rowWrapper.status === "done" || rowWrapper.status === "exists") return "#166534"
                            return rowWrapper.selected ? "#2563eb" : "#1e293b"
                        }

                        RowLayout {
                            id: rowLayout
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 10

                            // Checkbox
                            Rectangle {
                                Layout.preferredWidth: 20
                                Layout.preferredHeight: 20
                                radius: 5
                                color: rowWrapper.selected ? "#2563eb" : "#0b0e14"
                                border.width: 1
                                border.color: rowWrapper.selected ? "#3b82f6" : "#475569"
                                opacity: root.queueModel.running ? 0.5 : 1.0

                                Label {
                                    anchors.centerIn: parent
                                    text: "✓"
                                    color: "#ffffff"
                                    font.pixelSize: 12
                                    font.bold: true
                                    visible: rowWrapper.selected
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: root.queueModel.running ? Qt.ArrowCursor : Qt.PointingHandCursor
                                    onClicked: root.queueModel.toggleSelected(rowWrapper.index)
                                }
                            }

                            // Row number pill
                            Rectangle {
                                radius: 6
                                color: "#1b2436"
                                implicitWidth: Math.max(28, numLabel.implicitWidth + 10)
                                implicitHeight: 24

                                Label {
                                    id: numLabel
                                    anchors.centerIn: parent
                                    text: rowWrapper.rowNumber
                                    color: "#93c5fd"
                                    font.pixelSize: 11
                                }
                            }

                            // Title & date/time
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                Label {
                                    Layout.fillWidth: true
                                    text: rowWrapper.title
                                    color: "#f1f5f9"
                                    font.pixelSize: 13
                                    elide: Text.ElideRight

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: root.queueModel.running ? Qt.ArrowCursor : Qt.PointingHandCursor
                                        onClicked: root.queueModel.toggleSelected(rowWrapper.index)
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    visible: rowWrapper.date !== "" || rowWrapper.time !== ""
                                    text: rowWrapper.date + (rowWrapper.time !== "" ? ("  •  " + rowWrapper.time) : "")
                                    color: "#64748b"
                                    font.pixelSize: 11
                                }
                            }

                            // Per-item progress bar (while downloading)
                            Rectangle {
                                visible: rowWrapper.status === "downloading"
                                Layout.preferredWidth: 110
                                Layout.preferredHeight: 6
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: false
                                radius: 3
                                color: "#0b0e14"
                                clip: true

                                Rectangle {
                                    height: parent.height
                                    radius: 3
                                    color: "#3b82f6"
                                    width: rowWrapper.progress >= 0
                                           ? parent.width * Math.max(0.05, Math.min(1.0, rowWrapper.progress))
                                           : parent.width * 0.4
                                }
                            }

                            // Status label
                            Label {
                                visible: rowWrapper.statusText !== ""
                                text: rowWrapper.statusText
                                font.pixelSize: 11
                                color: {
                                    if (rowWrapper.status === "error") return "#fca5a5"
                                    if (rowWrapper.status === "done" || rowWrapper.status === "exists") return "#4ade80"
                                    if (rowWrapper.status === "downloading") return "#93c5fd"
                                    return "#94a3b8"
                                }
                            }

                            // Play button for already downloaded sessions
                            AppButton {
                                compact: true
                                primary: rowWrapper.status === "done"
                                visible: rowWrapper.existsOnDisk && rowWrapper.status !== "downloading"
                                text: qsTr("پخش")
                                onClicked: {
                                    // Emit play before closing; Main.qml closes the Loader via onPlayDownloadedZipRequested
                                    const targetPath = rowWrapper.filePath
                                    if (targetPath !== "") {
                                        root.playDownloadedZipRequested(targetPath)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Footer with overall progress & action buttons
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 74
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

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    anchors.topMargin: 10
                    anchors.bottomMargin: 10
                    spacing: 8

                    // Overall progress bar (LTR)
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 5
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: false
                        visible: root.queueModel.running || root.queueModel.completedCount > 0
                        radius: 3
                        color: "#0b0e14"
                        clip: true

                        Rectangle {
                            height: parent.height
                            radius: 3
                            color: root.queueModel.running ? "#3b82f6" : "#22c55e"
                            width: parent.width * Math.max(0.02, Math.min(1.0, root.queueModel.overallProgress))
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Label {
                            Layout.fillWidth: true
                            text: root.queueModel.summaryText !== ""
                                  ? root.queueModel.summaryText
                                  : qsTr("%1 جلسه از %2 جلسه انتخاب شده است")
                                        .arg(root.queueModel.selectedCount)
                                        .arg(root.queueModel.totalCount)
                            color: "#cbd5e1"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }

                        AppButton {
                            compact: true
                            visible: !root.queueModel.running && root.queueModel.failedCount > 0
                            text: qsTr("تلاش مجدد خطاها (%1)").arg(root.queueModel.failedCount)
                            onClicked: root.queueModel.retryFailed()
                        }

                        AppButton {
                            compact: true
                            visible: root.queueModel.running
                            text: qsTr("توقف صف")
                            onClicked: root.queueModel.cancelAllDownloads()
                        }

                        AppButton {
                            primary: true
                            visible: !root.queueModel.running
                            enabled: root.queueModel.selectedCount > 0
                            text: qsTr("شروع دانلود (%1 جلسه)").arg(root.queueModel.selectedCount)
                            onClicked: root.queueModel.startSelectedDownloads()
                        }
                    }
                }
            }
        }
    }
}
