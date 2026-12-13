import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property LibraryModel libraryModel
    readonly property bool searchFocused: searchInput.activeFocus

    signal openSessionRequested(string filePath)
    signal closeRequested()

    color: "#0f141e"

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 50
            color: "#111622"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                Label {
                    text: qsTr("کتابخانهٔ دروس")
                    font.pixelSize: 14
                    font.bold: true
                    color: "#f8fafc"
                }

                Rectangle {
                    radius: 10
                    color: "#1e293b"
                    implicitWidth: countBadge.implicitWidth + 12
                    implicitHeight: 20

                    Label {
                        id: countBadge
                        anchors.centerIn: parent
                        text: root.libraryModel.totalCount
                        color: "#93c5fd"
                        font.pixelSize: 11
                        font.family: "monospace"
                    }
                }

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    text: "↻"
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("به‌روزرسانی فهرست جلسات")
                    onClicked: root.libraryModel.refresh()
                }

                AppButton {
                    compact: true
                    text: "✕"
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("بستن کتابخانه (K)")
                    onClicked: root.closeRequested()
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

        // Search input
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 46

            Rectangle {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                anchors.topMargin: 8
                anchors.bottomMargin: 6
                radius: 8
                color: "#0b0e14"
                border.width: 1
                border.color: searchInput.activeFocus ? "#3b82f6" : "#1e293b"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 8
                    spacing: 6

                    TextInput {
                        id: searchInput
                        Layout.fillWidth: true
                        color: "#e2e8f0"
                        selectionColor: "#2563eb"
                        selectedTextColor: "#ffffff"
                        font.pixelSize: 12
                        clip: true
                        onTextChanged: root.libraryModel.searchQuery = text

                        Text {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("جست‌وجو در جلسات و دروس...")
                            color: "#475569"
                            font.pixelSize: 12
                            visible: searchInput.text === "" && !searchInput.activeFocus
                        }
                    }

                    AppButton {
                        compact: true
                        visible: searchInput.text !== ""
                        text: "✕"
                        onClicked: {
                            searchInput.text = ""
                            searchInput.focus = false
                        }
                    }
                }
            }
        }

        // Course filter pills
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 38
            color: "#0d121c"
            visible: root.libraryModel.courseNames.length > 1

            Flickable {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                contentWidth: courseRow.implicitWidth
                contentHeight: height
                clip: true
                flickableDirection: Flickable.HorizontalFlick

                Row {
                    id: courseRow
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6

                    Repeater {
                        model: root.libraryModel.courseNames

                        AppButton {
                            required property string modelData
                            anchors.verticalCenter: parent.verticalCenter
                            compact: true
                            active: root.libraryModel.selectedCourse === modelData
                            text: modelData
                            onClicked: root.libraryModel.selectedCourse = modelData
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

        // Sessions list
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: sessionList
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6
                clip: true
                model: root.libraryModel
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                }

                delegate: Rectangle {
                    id: card
                    required property string filePath
                    required property string fileName
                    required property string title
                    required property string courseName
                    required property string sizeText
                    required property double resumeProgress
                    required property bool isCurrent

                    width: sessionList.width
                    implicitHeight: cardCol.implicitHeight + (card.resumeProgress > 0.02 ? 22 : 16)
                    radius: 10
                    color: card.isCurrent
                           ? "#172554"
                           : (cardArea.containsMouse ? "#161e2e" : "#111622")
                    border.width: 1
                    border.color: card.isCurrent
                                  ? "#3b82f6"
                                  : (cardArea.containsMouse ? "#334155" : "#1e2636")

                    MouseArea {
                        id: cardArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.openSessionRequested(card.filePath)
                    }

                    ColumnLayout {
                        id: cardCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.topMargin: 8
                        spacing: 4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                Layout.fillWidth: true
                                text: card.title
                                color: card.isCurrent ? "#ffffff" : "#e2e8f0"
                                font.pixelSize: 12
                                font.bold: card.isCurrent
                                elide: Text.ElideRight
                                maximumLineCount: 2
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                visible: card.isCurrent
                                radius: 4
                                color: "#2563eb"
                                implicitWidth: playingLbl.implicitWidth + 8
                                implicitHeight: 18

                                Label {
                                    id: playingLbl
                                    anchors.centerIn: parent
                                    text: qsTr("پخش")
                                    color: "#ffffff"
                                    font.pixelSize: 10
                                    font.bold: true
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                Layout.fillWidth: true
                                text: card.courseName
                                color: "#60a5fa"
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }

                            Label {
                                text: card.sizeText
                                color: "#64748b"
                                font.pixelSize: 10
                                font.family: "monospace"
                            }
                        }
                    }

                    // Thin resume progress bar at card bottom (strictly LTR)
                    Rectangle {
                        visible: card.resumeProgress > 0.02
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.bottomMargin: 6
                        height: 3
                        radius: 1.5
                        color: "#1e293b"
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: false

                        Rectangle {
                            width: Math.max(4, parent.width * Math.min(1.0, card.resumeProgress))
                            height: parent.height
                            radius: 1.5
                            color: card.resumeProgress >= 0.95 ? "#22c55e" : "#3b82f6"
                        }
                    }
                }
            }

            // Empty state
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 28
                spacing: 10
                visible: sessionList.count === 0

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: root.libraryModel.totalCount === 0
                          ? qsTr("هنوز جلسه‌ای در پوشهٔ دانلودها ذخیره نشده است")
                          : qsTr("جلسه‌ای با این فیلتر پیدا نشد")
                    color: "#94a3b8"
                    font.pixelSize: 12
                }

                AppButton {
                    Layout.alignment: Qt.AlignHCenter
                    compact: true
                    visible: root.libraryModel.totalCount === 0
                    text: qsTr("باز کردن پوشهٔ دانلودها")
                    onClicked: root.libraryModel.openDownloadsFolder()
                }
            }
        }
    }
}
