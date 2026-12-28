import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property WebSessionManager webSession
    property bool canGoBack: false
    property bool canGoForward: false
    property bool loading: false
    property int loadProgress: 0
    property string currentWebUrl: ""
    property string currentRecordingUrl: ""
    property bool nativeLiveMode: false
    readonly property string urlInputText: urlInput.text

    signal goBackRequested()
    signal goForwardRequested()
    signal reloadOrStopRequested()
    signal navigateRequested(string url)
    signal downloadCurrentRecordingRequested()
    signal openBatchDialogRequested()
    signal nativeLiveModeRequested(bool enabled)

    function extractOrigin(rawUrl) {
        const m = String(rawUrl || "").trim().match(/^(https?:\/\/[^\/?#]+)/i)
        return m ? m[1].toLowerCase() : ""
    }

    function setUrlTextIfUnfocused(urlStr) {
        if (!urlInput.activeFocus) {
            urlInput.text = urlStr
        }
    }

    Layout.fillWidth: true
    Layout.preferredHeight: 50
    color: "#111622"

    RowLayout {
        anchors {
            fill: parent
            leftMargin: 14
            rightMargin: 14
        }
        spacing: 8

        AppButton {
            compact: true
            text: root.LayoutMirroring.enabled ? "▶" : "◀"
            Accessible.name: qsTr("Back")
            enabled: root.canGoBack
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Back")
            onClicked: root.goBackRequested()
        }

        AppButton {
            compact: true
            text: root.LayoutMirroring.enabled ? "◀" : "▶"
            Accessible.name: qsTr("Forward")
            enabled: root.canGoForward
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Forward")
            onClicked: root.goForwardRequested()
        }

        AppButton {
            compact: true
            text: root.loading ? "✕" : "↻"
            Accessible.name: root.loading ? qsTr("Stop loading") : qsTr("Reload page")
            ToolTip.visible: hovered
            ToolTip.text: root.loading ? qsTr("Stop loading") : qsTr("Reload page")
            onClicked: root.reloadOrStopRequested()
        }

        ComboBox {
            id: serverCombo
            Accessible.name: qsTr("University server")
            Layout.preferredWidth: 165
            Layout.preferredHeight: 34
            visible: root.webSession.serverProfiles.length > 0
            model: root.webSession.serverProfiles
            textRole: "name"
            font.pixelSize: 12
            currentIndex: {
                const profiles = root.webSession.serverProfiles
                const viewUrl = root.currentWebUrl
                const viewOrigin = (viewUrl !== "" && viewUrl !== "about:blank")
                                   ? root.extractOrigin(viewUrl)
                                   : ""
                const cur = viewOrigin !== "" ? viewOrigin : String(root.webSession.serverBaseUrl || "").toLowerCase()
                for (let i = 0; i < profiles.length; ++i) {
                    if (String(profiles[i].url || "").toLowerCase() === cur) return i
                }
                return -1
            }

            background: Rectangle {
                radius: 8
                color: serverCombo.hovered ? "#1e293b" : "#151c2c"
                border.width: serverCombo.activeFocus ? 2 : 1
                border.color: serverCombo.activeFocus ? "#93c5fd" : "#243045"
            }

            contentItem: Label {
                leftPadding: 10
                rightPadding: 24
                verticalAlignment: Text.AlignVCenter
                text: serverCombo.currentIndex >= 0 && serverCombo.currentIndex < root.webSession.serverProfiles.length
                      ? root.webSession.serverProfiles[serverCombo.currentIndex].name
                      : qsTr("Select Server")
                color: "#e2e8f0"
                font.pixelSize: 12
                elide: Text.ElideRight
            }

            popup: Popup {
                y: serverCombo.height + 4
                width: Math.max(serverCombo.width, 220)
                padding: 4
                background: Rectangle {
                    radius: 8
                    color: "#111622"
                    border.width: 1
                    border.color: "#2563eb"
                }
                contentItem: ListView {
                    clip: true
                    implicitHeight: Math.min(contentHeight, 240)
                    model: serverCombo.popup.visible ? serverCombo.delegateModel : null
                }
            }

            delegate: ItemDelegate {
                id: serverItemDelegate
                required property var modelData
                required property int index
                width: ListView.view ? ListView.view.width : 200
                highlighted: serverCombo.highlightedIndex === serverItemDelegate.index
                contentItem: ColumnLayout {
                    spacing: 1
                    Label {
                        Layout.fillWidth: true
                        text: serverItemDelegate.modelData.name
                        color: "#f1f5f9"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        text: serverItemDelegate.modelData.url
                        color: "#64748b"
                        font.family: "monospace"
                        font.pixelSize: 10
                        elide: Text.ElideRight
                    }
                }
                background: Rectangle {
                    visible: serverItemDelegate.highlighted
                    radius: 6
                    color: "#1e293b"
                }
            }

            onActivated: (idx) => {
                if (idx >= 0 && idx < root.webSession.serverProfiles.length) {
                    const chosenUrl = root.webSession.serverProfiles[idx].url
                    root.webSession.selectServerProfile(idx)
                    root.navigateRequested(chosenUrl)
                }
            }
        }

        // URL bar (strictly LTR)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: false
            radius: 8
            color: "#0b0e14"
            border.width: 1
            border.color: urlInput.activeFocus ? "#3b82f6" : "#243045"

            TextInput {
                id: urlInput
                activeFocusOnTab: true
                Accessible.role: Accessible.EditableText
                Accessible.name: qsTr("Class or portal URL")
                anchors {
                    fill: parent
                    leftMargin: 12
                    rightMargin: 12
                }
                verticalAlignment: TextInput.AlignVCenter
                color: "#e2e8f0"
                selectionColor: "#2563eb"
                selectedTextColor: "#ffffff"
                font.family: "monospace"
                font.pixelSize: 12
                clip: true
                text: root.webSession.serverBaseUrl

                onAccepted: {
                    root.navigateRequested(text)
                    urlInput.focus = false
                }

                Text {
                    anchors.fill: parent
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("Class URL, server, or connectpro:// link...")
                    color: "#64748b"
                    font.pixelSize: 11
                    visible: !urlInput.text && !urlInput.activeFocus
                }
            }
        }

        AppButton {
            compact: true
            primary: true
            text: qsTr("Go")
            onClicked: {
                root.navigateRequested(urlInput.text)
                urlInput.focus = false
            }
        }

        // Contextual Single-Recording ZIP Download button (syncs session cookies & supports 404 fallback + error reporting)
        AppButton {
            compact: true
            primary: true
            visible: root.currentRecordingUrl !== ""
            enabled: !root.webSession.downloading
            text: qsTr("Download Session ZIP")
            onClicked: root.downloadCurrentRecordingRequested()
        }

        // Contextual Batch Recording Downloader button (lights up on SESS #edList or LMS pages)
        AppButton {
            compact: true
            primary: true
            visible: root.webSession.recordingQueue.totalCount > 0
            text: root.webSession.recordingQueue.running
                  ? qsTr("Download Queue (%1/%2)")
                        .arg(root.webSession.recordingQueue.completedCount)
                        .arg(root.webSession.recordingQueue.totalCount)
                  : qsTr("Batch Download (%1)").arg(root.webSession.recordingQueue.totalCount)
            onClicked: root.openBatchDialogRequested()
        }

        // Dual-Mode switch: Web view | Native Live (Beta)
        Rectangle {
            implicitWidth: modeSwitchRow.implicitWidth + 6
            implicitHeight: 32
            radius: 8
            color: "#0b0e14"
            border.width: 1
            border.color: "#243045"

            RowLayout {
                id: modeSwitchRow
                anchors.centerIn: parent
                spacing: 3

                AppButton {
                    compact: true
                    primary: !root.nativeLiveMode
                    text: qsTr("Web View")
                    onClicked: root.nativeLiveModeRequested(false)
                }

                AppButton {
                    compact: true
                    primary: root.nativeLiveMode
                    text: qsTr("Native View (Beta)")
                    onClicked: root.nativeLiveModeRequested(true)
                }
            }
        }

        // Session status pill
        Rectangle {
            implicitWidth: sessionLabel.implicitWidth + 16
            implicitHeight: 28
            radius: 6
            color: root.webSession.cookieCount > 0 ? "#052e16" : "#1e293b"
            border.width: 1
            border.color: root.webSession.cookieCount > 0 ? "#15803d" : "#334155"

            Label {
                id: sessionLabel
                anchors.centerIn: parent
                text: root.webSession.cookieCount > 0
                      ? qsTr("Signed in")
                      : qsTr("Not signed in")
                color: root.webSession.cookieCount > 0 ? "#4ade80" : "#94a3b8"
                font.pixelSize: 11
            }
        }
    }

    // Slim web page load progress bar
    Rectangle {
        anchors {
            left: parent.left
            bottom: parent.bottom
        }
        height: 3
        width: root.loading ? parent.width * (root.loadProgress / 100.0) : 0
        color: "#3b82f6"
        visible: root.loading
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
