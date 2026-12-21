import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Item {
    id: root

    property bool compactHeader: false
    property int currentTab: 0
    property bool showSettings: false
    required property TimelineEngine timelineEngine
    required property WebSessionManager webSession
    required property VideoExporter exporter
    required property LibraryModel libraryModel
    required property AppSettings appSettings
    property bool hasActiveExport: exporter.exporting

    signal requestOpenZip()
    signal requestOpenSettings()
    signal requestOpenExport()
    signal requestToggleLibrary()
    signal requestToggleChat()
    signal requestSwitchTab(int tab)
    signal requestOpenDownloadedZip(string zipPath)

    implicitHeight: visible ? headerCol.implicitHeight : 0

    ColumnLayout {
        id: headerCol
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 54
            color: "#111622"
            clip: true

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: root.compactHeader ? 10 : 16
                anchors.rightMargin: root.compactHeader ? 10 : 16
                spacing: root.compactHeader ? 6 : 10

                RowLayout {
                    spacing: 7

                    Image {
                        source: "qrc:/icons/libreconnect-128.png"
                        sourceSize: Qt.size(56, 56)
                        Layout.preferredWidth: root.compactHeader ? 24 : 28
                        Layout.preferredHeight: root.compactHeader ? 24 : 28
                        fillMode: Image.PreserveAspectFit
                        smooth: true
                        mipmap: true
                    }

                    Rectangle {
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        radius: 4
                        color: root.timelineEngine.errorMessage !== ""
                               ? "#ef4444"
                               : (root.timelineEngine.loaded ? "#22c55e" : "#3b82f6")
                    }

                    Label {
                        text: qsTr("LibreConnect")
                        font.pixelSize: root.compactHeader ? 14 : 16
                        font.bold: true
                        color: "#f8fafc"
                    }

                    Rectangle {
                        visible: !root.compactHeader
                        radius: 5
                        color: "#1b2335"
                        border.width: 1
                        border.color: "#28354f"
                        implicitWidth: badgeText.implicitWidth + 12
                        implicitHeight: 22

                        Label {
                            id: badgeText
                            anchors.centerIn: parent
                            text: "v" + Qt.application.version
                            font.pixelSize: 11
                            font.family: "monospace"
                            color: "#93c5fd"
                        }
                    }
                }

                // Mode switcher tabs
                RowLayout {
                    spacing: 4

                    AppButton {
                        compact: true
                        active: root.currentTab === 0
                        text: root.compactHeader ? qsTr("Offline") : qsTr("Offline Player")
                        onClicked: root.requestSwitchTab(0)
                    }

                    AppButton {
                        compact: true
                        active: root.currentTab === 1
                        text: root.compactHeader ? qsTr("Live") : qsTr("Live Class & Portal")
                        onClicked: root.requestSwitchTab(1)
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: !root.compactHeader || root.timelineEngine.errorMessage !== ""
                    text: root.timelineEngine.errorMessage !== ""
                          ? root.timelineEngine.errorMessage
                          : (root.timelineEngine.statusMessage !== ""
                             ? root.timelineEngine.statusMessage
                             : qsTr("Instant playback of recorded classes and direct live class access"))
                    color: root.timelineEngine.errorMessage !== "" ? "#f87171" : "#94a3b8"
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }

                Item {
                    Layout.fillWidth: true
                    visible: root.compactHeader && root.timelineEngine.errorMessage === ""
                }

                // Live Export Progress Pill (clickable to reopen ExportDialog while exporting in background)
                AppButton {
                    compact: true
                    primary: true
                    visible: root.hasActiveExport
                    text: qsTr("🎬 Export %1%").arg(Math.round(root.exporter.progress * 100))
                    onClicked: root.requestOpenExport()
                }

                // Toggle Course Library drawer button
                AppButton {
                    compact: true
                    visible: root.currentTab === 0
                    active: root.appSettings.libraryPanelVisible
                    text: root.libraryModel.totalCount > 0
                          ? (root.compactHeader
                             ? qsTr("Courses (%1)").arg(root.libraryModel.totalCount)
                             : qsTr("Library (%1)").arg(root.libraryModel.totalCount))
                          : qsTr("Library")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Toggle course library (K)")
                    onClicked: root.requestToggleLibrary()
                }

                // Toggle side chat panel button
                AppButton {
                    compact: true
                    visible: root.currentTab === 0
                    active: root.appSettings.chatPanelVisible
                    text: root.timelineEngine.chatModel.totalCount > 0
                          ? qsTr("Chat (%1)").arg(root.timelineEngine.chatModel.totalCount)
                          : (root.compactHeader ? qsTr("Chat") : qsTr("Class Chat"))
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Toggle chat panel (C)")
                    onClicked: root.requestToggleChat()
                }

                AppButton {
                    compact: true
                    active: root.showSettings
                    text: root.compactHeader ? "⚙" : qsTr("Settings")
                    ToolTip.visible: hovered && root.compactHeader
                    ToolTip.text: qsTr("Settings")
                    onClicked: root.requestOpenSettings()
                }

                AppButton {
                    primary: true
                    compact: true
                    text: root.compactHeader ? qsTr("📂 ZIP") : qsTr("Open ZIP")
                    ToolTip.visible: hovered && root.compactHeader
                    ToolTip.text: qsTr("Open class ZIP file")
                    enabled: !root.timelineEngine.loading
                    onClicked: root.requestOpenZip()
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

        DownloadBanner {
            Layout.fillWidth: true
            webSession: root.webSession
            onOpenDownloadedZipRequested: (zipPath) => root.requestOpenDownloadedZip(zipPath)
        }
    }
}
