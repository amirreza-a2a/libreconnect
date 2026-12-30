import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Item {
    id: root

    property var searchModel: null
    property bool isRtl: root.LayoutMirroring.enabled
    property bool canBatchTranscribe: false
    property string activeScopeLabel: ""

    signal openHitRequested(string filePath, double startSec)
    signal transcribeCourseRequested()

    readonly property bool hasQuery: root.searchModel !== null && root.searchModel.searchQuery !== ""
    readonly property bool isSearching: root.searchModel !== null && root.searchModel.searching
    readonly property int hitCount: root.searchModel ? root.searchModel.count : 0
    readonly property int matchedSessions: root.searchModel ? root.searchModel.matchedSessionCount : 0
    readonly property int indexedSessions: root.searchModel ? root.searchModel.indexedSessionCount : 0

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
        anchors.fill: parent
        spacing: 0

        // Compact status bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: statusRow.implicitHeight + 10
            color: "#0d121c"

            RowLayout {
                id: statusRow
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                anchors.topMargin: 5
                anchors.bottomMargin: 5
                spacing: 6

                SpinnerRing {
                    visible: root.isSearching
                    ringSize: 16
                }

                Label {
                    Layout.fillWidth: true
                    color: "#94a3b8"
                    font.pixelSize: 10
                    elide: Text.ElideRight
                    text: {
                        if (root.isSearching) {
                            return qsTr("Searching cached transcripts...")
                        }
                        if (root.hasQuery) {
                            return qsTr("%1 match(es) in %2 session(s)")
                                .arg(root.localizeDigits(root.hitCount))
                                .arg(root.localizeDigits(root.matchedSessions))
                        }
                        if (root.indexedSessions > 0) {
                            return qsTr("Ready to search %1 transcribed session(s)")
                                .arg(root.localizeDigits(root.indexedSessions))
                        }
                        return qsTr("No cached transcripts in this scope")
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

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: hitList
                anchors.fill: parent
                anchors.margins: 8
                spacing: 7
                clip: true
                model: root.searchModel
                boundsBehavior: Flickable.StopAtBounds
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Transcript search results")

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                }

                delegate: Rectangle {
                    id: hitCard
                    required property string sessionTitle
                    required property string courseName
                    required property string filePath
                    required property double startSec
                    required property string timestampText
                    required property string snippet
                    required property int matchCountInSession

                    readonly property bool consumesSpaceKey: true
                    activeFocusOnTab: true
                    width: hitList.width
                    implicitHeight: hitCol.implicitHeight + 16
                    radius: 9
                    color: hitArea.containsMouse ? "#161e2e" : "#111622"
                    border.width: hitCard.activeFocus ? 2 : 1
                    border.color: hitCard.activeFocus
                                  ? "#93c5fd"
                                  : (hitArea.containsMouse ? "#3b82f6" : "#1e2636")

                    Accessible.role: Accessible.ListItem
                    Accessible.name: qsTr("%1 at %2: %3")
                        .arg(hitCard.sessionTitle)
                        .arg(hitCard.timestampText)
                        .arg(hitCard.snippet)
                    Accessible.description: qsTr("Press Enter to open session at this timestamp")
                    Accessible.focusable: true
                    Accessible.focused: hitCard.activeFocus

                    Keys.onReturnPressed: (event) => {
                        root.openHitRequested(hitCard.filePath, hitCard.startSec)
                        event.accepted = true
                    }
                    Keys.onEnterPressed: (event) => {
                        root.openHitRequested(hitCard.filePath, hitCard.startSec)
                        event.accepted = true
                    }
                    Keys.onSpacePressed: (event) => {
                        root.openHitRequested(hitCard.filePath, hitCard.startSec)
                        event.accepted = true
                    }

                    MouseArea {
                        id: hitArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.openHitRequested(hitCard.filePath, hitCard.startSec)
                    }

                    ColumnLayout {
                        id: hitCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 8
                        spacing: 5

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Rectangle {
                                radius: 4
                                color: "#172554"
                                border.width: 1
                                border.color: "#2563eb"
                                implicitWidth: tsLabel.implicitWidth + 10
                                implicitHeight: 20
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: false

                                Label {
                                    id: tsLabel
                                    anchors.centerIn: parent
                                    text: "[" + hitCard.timestampText + "]"
                                    color: "#93c5fd"
                                    font.pixelSize: 10
                                    font.bold: true
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: hitCard.sessionTitle
                                color: "#f1f5f9"
                                font.pixelSize: 11
                                font.bold: true
                                elide: Text.ElideRight
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: hitCard.snippet
                            color: "#cbd5e1"
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            elide: Text.ElideRight
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Rectangle {
                                radius: 4
                                color: "#172033"
                                border.width: 1
                                border.color: "#23314d"
                                implicitWidth: Math.min(hitCourseLbl.implicitWidth + 10, 130)
                                implicitHeight: 18

                                Label {
                                    id: hitCourseLbl
                                    anchors.centerIn: parent
                                    width: parent.width - 8
                                    text: hitCard.courseName
                                    color: "#60a5fa"
                                    font.pixelSize: 9
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignHCenter
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: hitCard.matchCountInSession > 1
                                text: qsTr("%1 hits in session").arg(root.localizeDigits(hitCard.matchCountInSession))
                                color: "#64748b"
                                font.pixelSize: 9
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }

            // Empty / prompt state
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 28
                spacing: 10
                visible: !root.isSearching && hitList.count === 0

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: "#94a3b8"
                    font.pixelSize: 12
                    text: {
                        if (root.indexedSessions === 0) {
                            return qsTr("No cached transcripts found yet. Transcribe a session or course to search across lectures.")
                        }
                        if (!root.hasQuery) {
                            return qsTr("Type a keyword above to search across %1 transcribed session(s).")
                                .arg(root.localizeDigits(root.indexedSessions))
                        }
                        return qsTr("No matching transcript snippets found.")
                    }
                }

                AppButton {
                    Layout.alignment: Qt.AlignHCenter
                    compact: true
                    primary: true
                    visible: root.indexedSessions === 0 && root.canBatchTranscribe
                    text: root.activeScopeLabel !== ""
                          ? qsTr("Transcribe %1").arg(root.activeScopeLabel)
                          : qsTr("Transcribe Course")
                    onClicked: root.transcribeCourseRequested()
                }
            }
        }
    }
}
