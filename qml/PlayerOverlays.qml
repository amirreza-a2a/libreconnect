import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Item {
    id: root

    required property TimelineEngine timelineEngine
    property bool videoActive: false
    property string activeTracksText: ""

    signal openZipRequested()

    readonly property bool showEmptyState: !root.timelineEngine.loaded && !root.timelineEngine.loading
    readonly property bool showAudioFallback: root.timelineEngine.loaded
                                              && !root.timelineEngine.loading
                                              && !root.videoActive
                                              && !root.timelineEngine.whiteboardEngine.hasContent
    readonly property bool showZipLoading: root.timelineEngine.loading

    z: root.showZipLoading ? 20 : 0

    // Empty state card
    Loader {
        anchors.fill: parent
        active: root.showEmptyState
        sourceComponent: Component {
            Item {
                Rectangle {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 480)
                    implicitHeight: emptyCol.implicitHeight + 48
                    radius: 16
                    color: "#111622"
                    border.width: 1
                    border.color: "#1e2636"

                    ColumnLayout {
                        id: emptyCol
                        anchors.centerIn: parent
                        width: parent.width - 48
                        spacing: 14

                        Label {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("فایل زیپ کلاس ضبط‌شده را باز کنید")
                            font.pixelSize: 18
                            font.bold: true
                            color: "#f8fafc"
                        }

                        Label {
                            Layout.alignment: Qt.AlignHCenter
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: qsTr("پخش مستقیم و هم‌زمان صدا، وایت‌برد برداری، PDF استاد و چت کلاس بدون نیاز به رندر MP4")
                            color: "#94a3b8"
                            font.pixelSize: 13
                        }

                        AppButton {
                            Layout.alignment: Qt.AlignHCenter
                            primary: true
                            text: qsTr("انتخاب فایل ZIP")
                            onClicked: root.openZipRequested()
                        }
                    }
                }
            }
        }
    }

    // Fallback Audio-Only Studio Card
    Loader {
        anchors.fill: parent
        active: root.showAudioFallback
        sourceComponent: Component {
            Item {
                Rectangle {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 520)
                    implicitHeight: fallbackCol.implicitHeight + 44
                    radius: 16
                    color: "#111622"
                    border.width: 1
                    border.color: "#1f293d"

                    ColumnLayout {
                        id: fallbackCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 22
                        spacing: 14

                        Label {
                            text: root.timelineEngine.hasScreenshare
                                  ? qsTr("اسکرین‌شیر در این لحظه متوقف است")
                                  : qsTr("کلاس صوتی + چت هم‌زمان")
                            font.pixelSize: 18
                            font.bold: true
                            color: "#f8fafc"
                        }

                        Label {
                            text: qsTr("در حال پخش: %1").arg(root.activeTracksText)
                            color: "#93c5fd"
                            font.family: "monospace"
                            font.pixelSize: 12
                        }
                    }
                }
            }
        }
    }

    // Full-Stage Non-Blocking ZIP Loading Overlay (with live 4-stage progress)
    Loader {
        anchors.fill: parent
        active: root.showZipLoading
        sourceComponent: Component {
            Rectangle {
                color: "#e60b0e14"

                Rectangle {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 440)
                    implicitHeight: zipLoadCol.implicitHeight + 48
                    radius: 16
                    color: "#111622"
                    border.width: 1
                    border.color: "#2563eb"

                    ColumnLayout {
                        id: zipLoadCol
                        anchors.centerIn: parent
                        width: parent.width - 48
                        spacing: 16

                        SpinnerRing {
                            Layout.alignment: Qt.AlignHCenter
                            ringSize: 48
                            accentColor: "#3b82f6"
                        }

                        Label {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("در حال بارگذاری کلاس ضبط‌شده")
                            font.pixelSize: 17
                            font.bold: true
                            color: "#f8fafc"
                        }

                        Label {
                            Layout.alignment: Qt.AlignHCenter
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: root.timelineEngine.loadingStage !== ""
                                  ? root.timelineEngine.loadingStage
                                  : qsTr("در حال استخراج و آنالیز فایل زیپ...")
                            font.pixelSize: 13
                            color: "#93c5fd"
                        }
                    }
                }
            }
        }
    }
}
