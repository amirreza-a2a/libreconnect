import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property AppSettings appSettings
    required property WebSessionManager webSession
    property var translationManager: null
    property var deepFilterManager: null
    property var tinyAsrManager: null
    property string feedbackText: ""
    property bool feedbackIsError: false

    signal closed()
    signal managePromptsRequested()

    function showFeedback(msg, isError) {
        root.feedbackText = msg
        root.feedbackIsError = isError
    }

    color: "#cc05080f"

    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("LibreConnect Settings")

    function focusPrimaryControl() { closeSettingsBtn.forceActiveFocus(Qt.TabFocusReason) }
    Component.onCompleted: {
        root.appSettings.refreshRememberedPdfCount()
        if (visible) Qt.callLater(root.focusPrimaryControl)
    }
    onVisibleChanged: if (visible) Qt.callLater(root.focusPrimaryControl)

    // Absorb background clicks; clicking dimmed backdrop closes settings
    MouseArea {
        anchors.fill: parent
        onClicked: root.closed()
    }

    Rectangle {
        id: modalCard
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 620)
        height: Math.min(parent.height - 48, 660)
        radius: 16
        color: "#111622"
        border.width: 1
        border.color: "#2563eb"

        // Prevent clicks inside card from reaching the dimmed backdrop
        MouseArea {
            anchors.fill: parent
            onClicked: {}
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Modal header
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: 16
                    color: "#131926"
                }

                RowLayout {
                    anchors {
                        fill: parent
                        leftMargin: 20
                        rightMargin: 20
                    }
                    spacing: 10

                    Label {
                        text: qsTr("LibreConnect Settings")
                        font.pixelSize: 16
                        font.bold: true
                        color: "#f8fafc"
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        id: closeSettingsBtn
                        compact: true
                        text: qsTr("Close")
                        onClicked: root.closed()
                    }
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        bottom: parent.bottom
                    }
                    height: 1
                    color: "#1e2636"
                }
            }

            // Scrollable settings body
            Flickable {
                id: scrollArea
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: bodyCol.implicitHeight + 36
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: bodyCol
                    x: 18
                    y: 18
                    width: scrollArea.width - 36
                    spacing: 14

                    // Feedback banner
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.feedbackText !== ""
                        implicitHeight: fbLabel.implicitHeight + 16
                        radius: 8
                        color: root.feedbackIsError ? "#2a1215" : "#052e16"
                        border.width: 1
                        border.color: root.feedbackIsError ? "#7f1d1d" : "#15803d"

                        Label {
                            id: fbLabel
                            anchors.fill: parent
                            anchors.margins: 8
                            text: root.feedbackText
                            color: root.feedbackIsError ? "#fca5a5" : "#86efac"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }

                    SettingsSectionCard {
                        heading: qsTr("Language")

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Change the interface language and layout direction immediately.")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }

                            RowLayout {
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: false
                                spacing: 8

                                Repeater {
                                    model: [
                                        { code: "en", label: "English" },
                                        { code: "fa", label: "فارسی" }
                                    ]

                                    delegate: AppButton {
                                        id: langBtn
                                        required property var modelData
                                        objectName: "settingsLangBtn_" + langBtn.modelData.code
                                        compact: true
                                        active: (root.translationManager
                                                 ? root.translationManager.currentLanguage
                                                 : root.appSettings.uiLanguage) === langBtn.modelData.code
                                        text: langBtn.modelData.label
                                        onClicked: {
                                            const lang = langBtn.modelData.code
                                            if (root.translationManager) {
                                                if (!root.translationManager.applyLanguage(lang)) {
                                                    root.showFeedback(qsTr("Failed to switch language."), true)
                                                    return
                                                }
                                            }
                                            root.appSettings.uiLanguage = lang
                                            root.showFeedback(qsTr("Language changed to %1.").arg(langBtn.modelData.label), false)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    SettingsPlaybackSection {
                        appSettings: root.appSettings
                        deepFilterManager: root.deepFilterManager
                        tinyAsrManager: root.tinyAsrManager
                        onFeedbackRequested: (msg, isError) => root.showFeedback(msg, isError)
                    }

                    SettingsSectionCard {
                        heading: qsTr("AI Study Prompts")

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Customize built-in study presets, create reusable prompt templates, set output language, and configure auto-file threshold.")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }

                            AppButton {
                                compact: true
                                primary: true
                                text: qsTr("Manage Prompts...")
                                onClicked: root.managePromptsRequested()
                            }
                        }
                    }

                    SettingsServerSection {
                        webSession: root.webSession
                        onFeedbackRequested: (msg, isError) => root.showFeedback(msg, isError)
                    }

                    SettingsPrivacySection {
                        appSettings: root.appSettings
                        webSession: root.webSession
                        onFeedbackRequested: (msg, isError) => root.showFeedback(msg, isError)
                    }
                }
            }

            // Modal footer
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 54
                color: "#131926"
                radius: 16

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        top: parent.top
                    }
                    height: 16
                    color: "#131926"
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        right: parent.right
                        top: parent.top
                    }
                    height: 1
                    color: "#1e2636"
                }

                RowLayout {
                    anchors {
                        fill: parent
                        leftMargin: 20
                        rightMargin: 20
                    }

                    AppButton {
                        compact: true
                        text: qsTr("Reset to Defaults")
                        onClicked: {
                            root.appSettings.resetToDefaults()
                            root.showFeedback(qsTr("Player settings reset to defaults."), false)
                        }
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        primary: true
                        compact: true
                        text: qsTr("Done")
                        onClicked: root.closed()
                    }
                }
            }
        }
    }
}
