import QtQuick
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property ChatModel chatModel
    required property TranscriptEngine transcriptEngine
    required property TinyAsrManager tinyAsrManager
    required property TimelineEngine timelineEngine
    required property AppSettings appSettings
    property DeckPdfExporter deckPdfExporter: null
    property AiPromptStore promptStore: null

    property int activeTab: 0 // 0 = Chat, 1 = Transcript

    signal seekToRecordingTime(double recordingSec)
    signal closeRequested()
    signal managePromptsRequested()

    color: "#0f131d"
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Class chat and transcript")

    function focusPrimaryControl() {
        chatTabBtn.forceActiveFocus(Qt.TabFocusReason)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top tab switcher bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            color: "#111725"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 6
                Accessible.role: Accessible.PageTabList
                Accessible.name: qsTr("Sidebar tabs")

                AppButton {
                    id: chatTabBtn
                    compact: true
                    Layout.fillWidth: true
                    primary: root.activeTab === 0
                    text: qsTr("Chat")
                    Accessible.role: Accessible.PageTab
                    Accessible.name: qsTr("Chat")
                    Accessible.checked: root.activeTab === 0
                    onClicked: root.activeTab = 0
                }

                AppButton {
                    id: transcriptTabBtn
                    compact: true
                    Layout.fillWidth: true
                    primary: root.activeTab === 1
                    text: root.transcriptEngine.transcribing
                          ? qsTr("Transcript (%1%)").arg(Math.round(root.transcriptEngine.progress * 100))
                          : qsTr("Transcript")
                    Accessible.role: Accessible.PageTab
                    Accessible.name: qsTr("Transcript")
                    Accessible.checked: root.activeTab === 1
                    onClicked: root.activeTab = 1
                }

                AppButton {
                    compact: true
                    text: "✕"
                    Accessible.name: qsTr("Close sidebar")
                    onClicked: root.closeRequested()
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: "#1e293b"
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: root.activeTab

            ChatPanel {
                chatModel: root.chatModel
                showCloseButton: false
                onSeekToRecordingTime: (recordingSec) => root.seekToRecordingTime(recordingSec)
                onCloseRequested: root.closeRequested()
            }

            TranscriptPanel {
                transcriptEngine: root.transcriptEngine
                tinyAsrManager: root.tinyAsrManager
                timelineEngine: root.timelineEngine
                appSettings: root.appSettings
                deckPdfExporter: root.deckPdfExporter
                promptStore: root.promptStore
                onSeekToRecordingTime: (recordingSec) => root.seekToRecordingTime(recordingSec)
                onManagePromptsRequested: root.managePromptsRequested()
            }
        }
    }
}
