import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LibreConnect

ColumnLayout {
    id: root

    required property AppSettings appSettings
    property var deepFilterManager: null

    signal feedbackRequested(string message, bool isError)

    Layout.fillWidth: true
    spacing: 14

    // 1. Player & Display
    SettingsSectionCard {
        heading: qsTr("Playback & Display")

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: qsTr("Default playback speed")
                color: "#f1f5f9"
                font.pixelSize: 13
            }

            Repeater {
                model: [1.0, 1.25, 1.5, 2.0]

                delegate: AppButton {
                    id: speedBtn
                    required property double modelData
                    compact: true
                    active: Math.abs(root.appSettings.defaultPlaybackSpeed - speedBtn.modelData) < 0.05
                    text: speedBtn.modelData + "x"
                    onClicked: {
                        root.appSettings.defaultPlaybackSpeed = speedBtn.modelData
                        root.feedbackRequested(qsTr("Default playback speed set to %1x.").arg(speedBtn.modelData), false)
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: qsTr("Seek step")
                color: "#f1f5f9"
                font.pixelSize: 13
            }

            Repeater {
                model: [5, 10, 15, 30]

                delegate: AppButton {
                    id: seekBtn
                    required property int modelData
                    compact: true
                    active: root.appSettings.seekStepSeconds === seekBtn.modelData
                    text: qsTr("%1 s").arg(seekBtn.modelData)
                    onClicked: {
                        root.appSettings.seekStepSeconds = seekBtn.modelData
                        root.feedbackRequested(qsTr("Seek step set to %1 s.").arg(seekBtn.modelData), false)
                    }
                }
            }
        }

        SettingsToggleRow {
            title: qsTr("Show course library panel")
            subtitle: qsTr("Shortcut K in the player also toggles this panel")
            checked: root.appSettings.libraryPanelVisible
            onToggled: (v) => root.appSettings.libraryPanelVisible = v
        }

        SettingsToggleRow {
            title: qsTr("Show class chat side panel")
            subtitle: qsTr("Shortcut C in the player also toggles this panel")
            checked: root.appSettings.chatPanelVisible
            onToggled: (v) => root.appSettings.chatPanelVisible = v
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Default instructor voice enhancement")
                    color: "#f1f5f9"
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Shortcut V in the player cycles: Off → Clear (low-cut & clarity) → Studio (neural denoising)")
                    color: "#94a3b8"
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }

            Repeater {
                model: [
                    { mode: 0, label: qsTr("Off") },
                    { mode: 1, label: qsTr("Clear") },
                    { mode: 2, label: qsTr("Studio") }
                ]

                delegate: AppButton {
                    id: voiceBtn
                    required property var modelData
                    compact: true
                    active: root.appSettings.defaultVoiceEnhanceMode === voiceBtn.modelData.mode
                    text: voiceBtn.modelData.label
                    onClicked: {
                        root.appSettings.defaultVoiceEnhanceMode = voiceBtn.modelData.mode
                        root.feedbackRequested(qsTr("Default voice mode set to \"%1\".").arg(voiceBtn.modelData.label), false)
                    }
                }
            }
        }

        SettingsToggleRow {
            title: qsTr("Follow instructor's PDF zoom and pan automatically")
            subtitle: qsTr("Shows the exact region of the page the instructor zoomed into")
            checked: root.appSettings.defaultFollowPdfZoom
            onToggled: (v) => root.appSettings.defaultFollowPdfZoom = v
        }

        SettingsToggleRow {
            title: qsTr("Dark whiteboard theme (chalkboard)")
            subtitle: qsTr("Whiteboard strokes adjust automatically for dark backgrounds")
            checked: root.appSettings.defaultDarkBoard
            onToggled: (v) => root.appSettings.defaultDarkBoard = v
        }
    }

    // 2. Optional Studio Neural Engine (DeepFilterNet3)
    SettingsSectionCard {
        visible: Boolean(root.deepFilterManager)
        heading: qsTr("Advanced Studio Engine (DeepFilterNet3)")

        Label {
            Layout.fillWidth: true
            visible: Boolean(root.deepFilterManager) && !root.deepFilterManager.supported
            text: qsTr("Prebuilt DeepFilterNet3 binaries are currently supported only on Linux and Windows x86_64. Studio mode still uses the built-in neural model.")
            color: "#94a3b8"
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: Boolean(root.deepFilterManager) && root.deepFilterManager.supported
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        text: root.deepFilterManager && root.deepFilterManager.installed
                              ? qsTr("Status: installed and ready (size: %1)").arg(root.deepFilterManager.installedSizeText)
                              : qsTr("Status: not installed (built-in ~300 KB neural model is active)")
                        color: root.deepFilterManager && root.deepFilterManager.installed ? "#86efac" : "#f1f5f9"
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }

                    Label {
                        Layout.fillWidth: true
                        text: root.deepFilterManager && root.deepFilterManager.ladspaPlaybackSupported
                              ? qsTr("On Linux, DeepFilterNet3 runs in both live playback (LADSPA) and video/audio export (~89 MB download, SHA-256 verified).")
                              : qsTr("On Windows, DeepFilterNet3 runs for MP4/M4A export studio denoising, while live playback uses the built-in neural model (~27 MB, SHA-256 verified).")
                        color: "#94a3b8"
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                }

                AppButton {
                    compact: true
                    primary: !(root.deepFilterManager && root.deepFilterManager.installed)
                    visible: !(root.deepFilterManager && root.deepFilterManager.downloading)
                             && !(root.deepFilterManager && root.deepFilterManager.installed)
                    text: qsTr("Download & Install")
                    onClicked: root.deepFilterManager.install()
                }

                AppButton {
                    compact: true
                    visible: !(root.deepFilterManager && root.deepFilterManager.downloading)
                             && Boolean(root.deepFilterManager && root.deepFilterManager.installed)
                    text: qsTr("Uninstall Engine")
                    onClicked: {
                        root.deepFilterManager.uninstall()
                        root.feedbackRequested(qsTr("DeepFilterNet3 engine removed."), false)
                    }
                }

                AppButton {
                    compact: true
                    visible: Boolean(root.deepFilterManager && root.deepFilterManager.downloading)
                    text: qsTr("Cancel")
                    onClicked: root.deepFilterManager.cancelInstall()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: Boolean(root.deepFilterManager && root.deepFilterManager.downloading)
                spacing: 4

                Label {
                    Layout.fillWidth: true
                    text: root.deepFilterManager ? root.deepFilterManager.statusText : ""
                    color: "#93c5fd"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 6
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    radius: 3
                    color: "#1e293b"

                    Rectangle {
                        width: parent.width * Math.max(0.02, Math.min(1.0, root.deepFilterManager ? root.deepFilterManager.progress : 0.0))
                        height: parent.height
                        radius: 3
                        color: "#3b82f6"
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: Boolean(root.deepFilterManager) && root.deepFilterManager.errorMessage !== ""
                text: root.deepFilterManager ? root.deepFilterManager.errorMessage : ""
                color: "#fca5a5"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            SettingsToggleRow {
                visible: Boolean(root.deepFilterManager && root.deepFilterManager.installed)
                title: qsTr("Use DeepFilterNet3 in Studio mode")
                subtitle: qsTr("When disabled, Studio mode uses the lightweight built-in neural model")
                checked: root.appSettings.deepFilterEnabled
                onToggled: (v) => root.appSettings.deepFilterEnabled = v
            }
        }
    }
}
