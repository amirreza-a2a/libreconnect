import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

ColumnLayout {
    id: root

    required property AppSettings appSettings
    required property WebSessionManager webSession

    signal feedbackRequested(string message, bool isError)

    Layout.fillWidth: true
    spacing: 14

    Component.onCompleted: protocolRegistrar.refreshStatus()

    ProtocolRegistrar {
        id: protocolRegistrar
    }

    // Live Class Recording
    SettingsSectionCard {
        heading: qsTr("Live Class & Auto-Recording")

        SettingsToggleRow {
            title: qsTr("Auto-record live classes (Native View)")
            subtitle: qsTr("Saves live sessions losslessly as offline .zip packages (with noise reduction and chat support) in the library downloads folder.")
            checked: root.appSettings.autoRecordLiveSessions
            onToggled: (v) => root.appSettings.autoRecordLiveSessions = v
        }
    }

    // Privacy & Storage
    SettingsSectionCard {
        heading: qsTr("Privacy & App Storage")

        SettingsToggleRow {
            title: qsTr("Prompt when a PDF is missing from a ZIP")
            subtitle: qsTr("LibreConnect never searches system folders without your permission")
            checked: root.appSettings.promptMissingPdf
            onToggled: (v) => root.appSettings.promptMissingPdf = v
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: qsTr("Remembered PDF paths: %1").arg(root.appSettings.rememberedPdfCount)
                color: "#cbd5e1"
                font.pixelSize: 12
            }

            AppButton {
                compact: true
                enabled: root.appSettings.rememberedPdfCount > 0
                text: qsTr("Clear PDF Paths")
                onClicked: {
                    root.appSettings.clearRememberedPdfs()
                    root.feedbackRequested(qsTr("Saved PDF paths cleared."), false)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: root.webSession.cookieCount > 0
                      ? qsTr("Web sessions: %1 total cookies (%2 on %3)")
                            .arg(root.webSession.cookieCount)
                            .arg(root.webSession.activeHostCookieCount)
                            .arg(root.webSession.activeHost)
                      : qsTr("No active sessions saved in the Live Class tab")
                color: "#cbd5e1"
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            AppButton {
                compact: true
                enabled: root.webSession.activeHostCookieCount > 0
                text: qsTr("Clear This Server")
                onClicked: {
                    root.webSession.clearCookiesForHost(root.webSession.activeHost)
                    root.feedbackRequested(qsTr("Cleared cookies for %1.").arg(root.webSession.activeHost), false)
                }
            }

            AppButton {
                compact: true
                enabled: root.webSession.cookieCount > 0
                text: qsTr("Clear All")
                onClicked: {
                    root.webSession.clearSessionCookies()
                    root.feedbackRequested(qsTr("Cleared cookies for all servers."), false)
                }
            }
        }
    }

    // OS Protocol Handler (connectpro:// & adobeconnect://)
    SettingsSectionCard {
        heading: qsTr("Class Link Protocol (connectpro://)")

        Label {
            Layout.fillWidth: true
            text: protocolRegistrar.statusText
            color: protocolRegistrar.registered ? "#86efac" : "#cbd5e1"
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            AppButton {
                compact: true
                primary: !protocolRegistrar.registered
                enabled: protocolRegistrar.supported
                text: protocolRegistrar.registered
                      ? qsTr("Re-register Protocol")
                      : qsTr("Register as Default connectpro:// App")
                onClicked: {
                    if (protocolRegistrar.registerHandler()) {
                        root.feedbackRequested(qsTr("Registered connectpro:// and adobeconnect:// protocols."), false)
                    } else {
                        root.feedbackRequested(protocolRegistrar.lastError !== "" ? protocolRegistrar.lastError : qsTr("Failed to register protocol."), true)
                    }
                }
            }

            AppButton {
                compact: true
                enabled: protocolRegistrar.supported && protocolRegistrar.registered
                text: qsTr("Unregister")
                onClicked: {
                    if (protocolRegistrar.unregisterHandler()) {
                        root.feedbackRequested(qsTr("Unregistered connectpro:// protocol."), false)
                    } else {
                        root.feedbackRequested(qsTr("Failed to completely unregister protocol."), true)
                    }
                }
            }
        }
    }
}
