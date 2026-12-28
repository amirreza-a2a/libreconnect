import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property WebSessionManager webSession
    property var appSettings: null
    property var deepFilterManager: null
    property string currentRoomUrl: ""
    property int sidebarTab: 0 // 0 = chat, 1 = attendees
    property bool webcamCollapsed: false
    property bool webcamPipMode: true
    property bool recordingBannerDismissed: false
    readonly property bool hasWebcamPod: roomClient.liveWebcamUrl !== "" || roomClient.unsupportedWebcamNotice !== ""
    readonly property bool webcamPromoted: root.hasWebcamPod && roomClient.liveVideoUrl === "" && !root.webcamCollapsed
    readonly property bool webcamDocked: root.hasWebcamPod && !root.webcamPipMode && roomClient.liveVideoUrl !== "" && !root.webcamCollapsed
    readonly property string activeWebcamSpeaker: (roomClient.liveWebcamStreams && roomClient.liveWebcamStreams.length > 0 && roomClient.liveWebcamStreams[0].speakerName)
                                                ? String(roomClient.liveWebcamStreams[0].speakerName)
                                                : ""
    readonly property int activeVideoCount: (roomClient.liveVideoUrl !== "" ? 1 : 0)
                                            + (roomClient.liveWebcamStreams ? roomClient.liveWebcamStreams.length : 0)

    signal switchToWebModeRequested()
    signal connectRequested()
    signal freshBootstrapFromWebViewRequested(string roomUrl)
    signal toastRequested(string message, bool isError)
    signal recordingSaved(string zipPath)
    signal openRecordedZipRequested(string zipPath)

    function formatBytes(bytes) {
        const b = Number(bytes || 0)
        let raw = ""
        if (b < 1024) raw = b + " B"
        else if (b < 1024 * 1024) raw = (b / 1024).toFixed(1) + " KB"
        else raw = (b / (1024 * 1024)).toFixed(2) + " MB"
        return "\u2066" + raw + "\u2069"
    }

    function streamKindLabel(kind) {
        if (kind === "screenshare") return qsTr("Screen Share")
        if (kind === "cameraVoip") return qsTr("Audio & Video")
        if (kind === "audio") return qsTr("Audio (VoIP)")
        return qsTr("Video")
    }

    function connectCurrentRoom() {
        const url = String(root.currentRoomUrl || "").trim()
        if (url === "") {
            root.toastRequested(qsTr("Enter a class room URL in the address bar or join a class in Web View first."), true)
            return
        }
        root.connectRequested()
    }

    function connectWithCapturedOrFallback(captured) {
        const url = String(root.currentRoomUrl || "").trim()
        if (captured && roomClient.connectWithBootstrap(captured, url, root.webSession)) {
            return
        }
        if (url !== "") {
            roomClient.connectToRoom(url, root.webSession)
        }
    }

    function completeWebViewBootstrapFallback(htmlBody, finalUrl, roomUrl) {
        return roomClient.connectWithBootstrapHtml(htmlBody, finalUrl, roomUrl)
    }

    function syncWebcamPlayback() {
        if (!root.webcamCollapsed && roomClient.liveWebcamUrl !== "") {
            webcamMpv.loadLiveVideo(roomClient.liveWebcamUrl)
        } else {
            webcamMpv.stopLive()
        }
    }

    function disconnectRoom() {
        if (deviceSettingsPopup.opened) {
            deviceSettingsPopup.close()
        }
        root.webcamCollapsed = false
        roomClient.stopPublishing()
        liveMpv.stopLive()
        webcamMpv.stopLive()
        roomClient.disconnectFromRoom()
    }

    color: "#0b0e14"

    onWebcamCollapsedChanged: root.syncWebcamPlayback()
    onSidebarTabChanged: {
        if (liveSidebar && liveSidebar.sidebarTab !== root.sidebarTab) {
            liveSidebar.sidebarTab = root.sidebarTab
        }
    }
    Component.onDestruction: root.disconnectRoom()

    LiveRoomClient {
        id: roomClient
        autoRecordLiveSessions: root.appSettings ? root.appSettings.autoRecordLiveSessions : false
        recordingOutputDir: root.webSession ? root.webSession.downloadsDir : ""

        onFreshBootstrapFromWebViewRequested: (roomUrl) => root.freshBootstrapFromWebViewRequested(roomUrl)

        onRecordingStateChanged: root.recordingBannerDismissed = false

        onRecordingSaved: (zipPath) => root.recordingSaved(zipPath)

        onLiveMediaUrlsChanged: {
            liveMpv.loadLiveVideo(roomClient.liveVideoUrl)
            liveMpv.syncLiveAudioUrls(roomClient.liveAudioUrls)
            root.syncWebcamPlayback()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        NativeLiveHeaderBar {
            liveClient: roomClient
            recordingBannerDismissed: root.recordingBannerDismissed
            onConnectRequested: root.connectCurrentRoom()
            onDisconnectRequested: root.disconnectRoom()
            onSwitchToWebModeRequested: root.switchToWebModeRequested()
            onOpenRecordedZipRequested: (zipPath) => root.openRecordedZipRequested(zipPath)
            onDismissRecordingBannerRequested: root.recordingBannerDismissed = true
        }

        // Main dual-pane workspace
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Stage, Live Video (screenshare), Audio Controls & Stream Telemetry
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 14
                spacing: 10

                // Telemetry summary row
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Repeater {
                        model: [
                            { title: qsTr("Active Server"), value: roomClient.serverHost !== "" ? roomClient.serverHost : "—" },
                            { title: qsTr("Attendees"), value: String(roomClient.attendees.length) },
                            { title: qsTr("Binary Packets"), value: String(roomClient.binaryPacketsCount) },
                            { title: qsTr("Received Data"), value: root.formatBytes(roomClient.binaryBytesCount) }
                        ]

                        delegate: Rectangle {
                            id: statCard
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.preferredHeight: 54
                            radius: 10
                            color: "#111622"
                            border.width: 1
                            border.color: "#1e2636"

                            ColumnLayout {
                                anchors {
                                    fill: parent
                                    margins: 8
                                }
                                spacing: 2

                                Label {
                                    text: statCard.modelData.title
                                    color: "#94a3b8"
                                    font.pixelSize: 10
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: statCard.modelData.value
                                    color: "#f1f5f9"
                                    font.pixelSize: 13
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }
                }

                // Live Video / Screenshare Stage + Audio Bar
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 12
                    color: "#05070b"
                    border.width: 1
                    border.color: "#1e2636"
                    clip: true

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        Item {
                            id: stageArea
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            MpvItem {
                                id: liveMpv
                                x: 0
                                y: 0
                                width: root.webcamDocked ? Math.max(200, stageArea.width - 270) : stageArea.width
                                height: stageArea.height
                                liveMode: true
                                visible: roomClient.liveVideoUrl !== ""
                                deepFilterLadspaPath: root.deepFilterManager ? root.deepFilterManager.ladspaPluginPath : ""
                                deepFilterEnabled: root.appSettings
                                                   && root.appSettings.deepFilterEnabled
                                                   && (root.deepFilterManager ? root.deepFilterManager.ladspaInstalled : false)
                                Component.onCompleted: {
                                    if (root.appSettings) {
                                        liveMpv.voiceEnhanceMode = root.appSettings.defaultVoiceEnhanceMode
                                    }
                                    if (roomClient.liveVideoUrl !== "") {
                                        liveMpv.loadLiveVideo(roomClient.liveVideoUrl)
                                    }
                                    if (roomClient.liveAudioUrls.length > 0) {
                                        liveMpv.syncLiveAudioUrls(roomClient.liveAudioUrls)
                                    }
                                }
                            }

                            // Stage placeholder when no screenshare or promoted webcam is active
                            ColumnLayout {
                                anchors.centerIn: parent
                                width: Math.min(parent.width - 48, 460)
                                visible: roomClient.liveVideoUrl === "" && !root.webcamPromoted
                                spacing: 8

                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    text: roomClient.liveAudioUrls.length > 0
                                          ? "🔊"
                                          : (roomClient.connected ? "🖥️" : "📡")
                                    font.pixelSize: 32
                                }

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    color: "#e2e8f0"
                                    font.pixelSize: 13
                                    font.bold: true
                                    text: roomClient.liveAudioUrls.length > 0
                                          ? qsTr("Playing live class audio (%1 streams)").arg(roomClient.liveAudioUrls.length)
                                          : (roomClient.connected
                                             ? qsTr("Connected — waiting for screen share or audio")
                                             : qsTr("Ready for native connection"))
                                }

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    color: roomClient.unsupportedVideoNotice !== "" ? "#fbbf24" : "#64748b"
                                    font.pixelSize: 11
                                    text: roomClient.unsupportedVideoNotice !== ""
                                          ? roomClient.unsupportedVideoNotice
                                          : (roomClient.connected
                                             ? qsTr("As soon as the instructor starts screen sharing, it will play here with low latency.")
                                             : qsTr("Join the class in Web View first, then click \"Connect to Live Class\"."))
                                }
                            }

                            // Collapsible Instructor Video Pod (FtStage)
                            Rectangle {
                                id: webcamPod
                                x: root.webcamPromoted
                                   ? 0
                                   : (root.webcamCollapsed
                                      ? Math.max(10, stageArea.width - width - 10)
                                      : (root.webcamPipMode
                                         ? Math.max(12, stageArea.width - width - 12)
                                         : Math.max(0, stageArea.width - width)))
                                y: root.webcamPromoted
                                   ? 0
                                   : (root.webcamCollapsed
                                      ? 10
                                      : (root.webcamPipMode
                                         ? Math.max(12, stageArea.height - height - 12)
                                         : 0))
                                width: root.webcamPromoted
                                       ? stageArea.width
                                       : (root.webcamCollapsed
                                          ? Math.min(250, Math.max(160, stageArea.width - 20))
                                          : (root.webcamPipMode
                                             ? Math.min(280, Math.max(180, stageArea.width * 0.30))
                                             : 262))
                                height: root.webcamPromoted
                                        ? stageArea.height
                                        : (root.webcamCollapsed
                                           ? 34
                                           : (root.webcamPipMode
                                              ? Math.min(Math.max(96, stageArea.height - 24), Math.round(width * 9 / 16) + 34)
                                              : stageArea.height))
                                visible: root.hasWebcamPod
                                z: 5
                                radius: root.webcamPromoted ? 0 : 10
                                color: "#0b0f18"
                                border.width: root.webcamPromoted ? 0 : 1
                                border.color: "#243045"
                                clip: true

                                ColumnLayout {
                                    anchors.fill: parent
                                    spacing: 0

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 34
                                        color: "#111622"

                                        RowLayout {
                                            anchors {
                                                fill: parent
                                                leftMargin: 10
                                                rightMargin: 8
                                            }
                                            spacing: 6

                                            Rectangle {
                                                Layout.preferredWidth: 8
                                                Layout.preferredHeight: 8
                                                radius: 4
                                                color: roomClient.liveWebcamUrl !== "" ? "#22c55e" : "#f59e0b"
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                elide: Text.ElideRight
                                                color: "#f1f5f9"
                                                font.pixelSize: 11
                                                font.bold: true
                                                text: root.activeWebcamSpeaker !== ""
                                                      ? qsTr("Instructor Video • %1").arg(root.activeWebcamSpeaker)
                                                      : qsTr("Instructor Video")
                                            }

                                            AppButton {
                                                compact: true
                                                visible: roomClient.liveVideoUrl !== "" && !root.webcamCollapsed
                                                text: root.webcamPipMode ? "◧" : "❐"
                                                Accessible.name: root.webcamPipMode
                                                                 ? qsTr("Dock to side")
                                                                 : qsTr("Float window (PiP)")
                                                ToolTip.visible: hovered
                                                ToolTip.text: root.webcamPipMode
                                                              ? qsTr("Dock to side")
                                                              : qsTr("Float window (PiP)")
                                                onClicked: root.webcamPipMode = !root.webcamPipMode
                                            }

                                            AppButton {
                                                compact: true
                                                text: root.webcamCollapsed ? "▾" : "▴"
                                                Accessible.name: root.webcamCollapsed
                                                                 ? qsTr("Open instructor video")
                                                                 : qsTr("Minimize instructor video")
                                                ToolTip.visible: hovered
                                                ToolTip.text: root.webcamCollapsed
                                                              ? qsTr("Open instructor video")
                                                              : qsTr("Minimize instructor video")
                                                onClicked: root.webcamCollapsed = !root.webcamCollapsed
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
                                            visible: !root.webcamCollapsed
                                        }
                                    }

                                    Item {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        visible: !root.webcamCollapsed

                                        MpvItem {
                                            id: webcamMpv
                                            anchors.fill: parent
                                            liveMode: true
                                            visible: roomClient.liveWebcamUrl !== ""
                                            Component.onCompleted: root.syncWebcamPlayback()
                                        }

                                        Label {
                                            anchors.centerIn: parent
                                            width: Math.max(120, parent.width - 24)
                                            visible: roomClient.liveWebcamUrl === "" && roomClient.unsupportedWebcamNotice !== ""
                                            horizontalAlignment: Text.AlignHCenter
                                            wrapMode: Text.WordWrap
                                            color: "#fbbf24"
                                            font.pixelSize: 11
                                            text: roomClient.unsupportedWebcamNotice
                                        }
                                    }
                                }
                            }
                        }

                        // Live Audio Control Strip (Mute / Volume / Voice Boost / Mic & Webcam Publish)
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.max(46, audioBarRow.implicitHeight + 14)
                            color: "#111622"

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
                                id: audioBarRow
                                anchors {
                                    fill: parent
                                    leftMargin: 12
                                    rightMargin: 12
                                    topMargin: 7
                                    bottomMargin: 7
                                }
                                spacing: 10

                                Flow {
                                    id: audioControlsFlow
                                    Layout.fillWidth: true
                                    spacing: 8

                                    RowLayout {
                                        spacing: 8
                                        height: 30

                                        AppButton {
                                            compact: true
                                            text: liveMpv.muted ? "🔇" : "🔊"
                                            Accessible.name: liveMpv.muted ? qsTr("Unmute") : qsTr("Mute")
                                            Accessible.checkable: true
                                            Accessible.checked: liveMpv.muted
                                            ToolTip.visible: hovered
                                            ToolTip.text: liveMpv.muted ? qsTr("Unmute") : qsTr("Mute")
                                            onClicked: liveMpv.toggleMute()
                                        }

                                        VolumeSlider {
                                            Layout.preferredWidth: 110
                                            value: liveMpv.volume
                                            boosted: liveMpv.volume > 100
                                            onMoved: {
                                                if (liveMpv.muted && value > 0) {
                                                    liveMpv.muted = false
                                                }
                                                liveMpv.volume = value
                                            }
                                        }

                                        Label {
                                            Layout.preferredWidth: 42
                                            text: liveMpv.muted ? qsTr("Muted") : (Math.round(liveMpv.volume) + "%")
                                            color: liveMpv.volume > 100 ? "#f59e0b" : "#94a3b8"
                                            font.pixelSize: 11
                                        }
                                    }

                                    AppButton {
                                        compact: true
                                        primary: liveMpv.voiceEnhanceMode > 0
                                        text: liveMpv.voiceEnhanceMode === 0
                                              ? qsTr("🎙 Voice Boost")
                                              : (liveMpv.voiceEnhanceMode === 1 ? qsTr("🎙 Clear") : qsTr("🎙 Studio"))
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("Cycle live voice enhancement: Off → Clear → Studio")
                                        onClicked: liveMpv.cycleVoiceEnhanceMode()
                                    }

                                    // Student / Presenter Mic & Webcam publish controls
                                    Rectangle {
                                        width: 1
                                        height: 22
                                        color: "#243045"
                                        visible: roomClient.connected
                                    }

                                    AppButton {
                                        compact: true
                                        primary: roomClient.publishingAudio
                                        visible: roomClient.connected && roomClient.canPublishAudio
                                        text: roomClient.publishingAudio ? qsTr("🎙 Stop Mic") : qsTr("🎙 Mic")
                                        ToolTip.visible: hovered
                                        ToolTip.text: roomClient.publishingAudio
                                                      ? qsTr("Stop sending microphone audio")
                                                      : qsTr("Start sending microphone audio to class")
                                        onClicked: roomClient.togglePublishAudio()
                                    }

                                    AppButton {
                                        compact: true
                                        visible: roomClient.connected && roomClient.publishingAudio
                                        text: roomClient.micMuted ? qsTr("🔇 Muted") : qsTr("🎤 Live")
                                        ToolTip.visible: hovered
                                        ToolTip.text: roomClient.micMuted
                                                      ? qsTr("Unmute microphone")
                                                      : qsTr("Temporarily mute microphone")
                                        onClicked: roomClient.toggleMicMute()
                                    }

                                    AppButton {
                                        compact: true
                                        primary: roomClient.publishingVideo
                                        visible: roomClient.connected && roomClient.canPublishVideo
                                        text: roomClient.publishingVideo ? qsTr("📷 Stop Cam") : qsTr("📷 Webcam")
                                        ToolTip.visible: hovered
                                        ToolTip.text: roomClient.publishingVideo
                                                      ? qsTr("Stop sending webcam video")
                                                      : qsTr("Start sending webcam video to class")
                                        onClicked: roomClient.togglePublishVideo()
                                    }

                                    Label {
                                        visible: roomClient.connected && !roomClient.canPublishAudio && !roomClient.canPublishVideo
                                        height: 30
                                        width: Math.min(implicitWidth, audioControlsFlow.width)
                                        verticalAlignment: Text.AlignVCenter
                                        color: "#64748b"
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                        text: qsTr("Waiting for host mic/webcam permission")
                                    }

                                    AppButton {
                                        compact: true
                                        visible: roomClient.connected && (roomClient.canPublishAudio || roomClient.canPublishVideo)
                                        text: "⚙"
                                        Accessible.name: qsTr("Select microphone and webcam")
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("Select microphone and webcam")
                                        onClicked: {
                                            roomClient.refreshMediaDevices()
                                            if (deviceSettingsPopup.opened) {
                                                deviceSettingsPopup.close()
                                            } else {
                                                deviceSettingsPopup.open()
                                            }
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.alignment: Qt.AlignVCenter
                                    implicitWidth: mediaBadgeLbl.implicitWidth + 14
                                    implicitHeight: 24
                                    radius: 6
                                    color: (roomClient.liveAudioUrls.length > 0 || root.activeVideoCount > 0) ? "#052e16" : "#1e293b"
                                    border.width: 1
                                    border.color: (roomClient.liveAudioUrls.length > 0 || root.activeVideoCount > 0) ? "#15803d" : "#334155"

                                    Label {
                                        id: mediaBadgeLbl
                                        anchors.centerIn: parent
                                        text: qsTr("Audio: %1  •  Video: %2")
                                              .arg(roomClient.liveAudioUrls.length)
                                              .arg(root.activeVideoCount)
                                        color: (roomClient.liveAudioUrls.length > 0 || root.activeVideoCount > 0) ? "#4ade80" : "#94a3b8"
                                        font.pixelSize: 10
                                    }
                                }
                            }
                        }
                    }
                }

                // Compact active binary streams strip
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 96
                    radius: 10
                    color: "#111622"
                    border.width: 1
                    border.color: "#1e2636"

                    ColumnLayout {
                        anchors {
                            fill: parent
                            margins: 10
                        }
                        spacing: 6

                        Label {
                            text: qsTr("Detected Live Streams (wss://:1443)")
                            color: "#cbd5e1"
                            font.pixelSize: 11
                            font.bold: true
                        }

                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            orientation: ListView.Horizontal
                            clip: true
                            spacing: 8
                            model: roomClient.activeStreams

                            delegate: Rectangle {
                                id: streamDelegate
                                required property var modelData
                                width: Math.max(220, streamRow.implicitWidth + 20)
                                height: ListView.view ? ListView.view.height : 46
                                radius: 8
                                color: "#151c2c"
                                border.width: 1
                                border.color: "#243045"

                                RowLayout {
                                    id: streamRow
                                    anchors {
                                        fill: parent
                                        leftMargin: 10
                                        rightMargin: 10
                                    }
                                    spacing: 8

                                    Rectangle {
                                        implicitWidth: kindLbl.implicitWidth + 10
                                        implicitHeight: 22
                                        radius: 5
                                        color: streamDelegate.modelData.kind === "screenshare"
                                               ? "#1e3a8a"
                                               : (streamDelegate.modelData.kind === "cameraVoip" ? "#5b21b6" : "#064e3b")

                                        Label {
                                            id: kindLbl
                                            anchors.centerIn: parent
                                            text: root.streamKindLabel(streamDelegate.modelData.kind)
                                            color: "#f8fafc"
                                            font.pixelSize: 10
                                        }
                                    }

                                    ColumnLayout {
                                        spacing: 1

                                        Label {
                                            text: streamDelegate.modelData.streamName
                                            color: "#f1f5f9"
                                            font.family: "monospace"
                                            font.pixelSize: 11
                                        }
                                        Label {
                                            text: qsTr("%1  •  %2 packets  •  %3")
                                                  .arg(streamDelegate.modelData.nsId)
                                                  .arg(streamDelegate.modelData.packets)
                                                  .arg(root.formatBytes(streamDelegate.modelData.bytes))
                                            color: "#94a3b8"
                                            font.pixelSize: 10
                                        }
                                    }
                                }
                            }

                            Label {
                                anchors.centerIn: parent
                                visible: roomClient.activeStreams.length === 0
                                color: "#64748b"
                                font.pixelSize: 11
                                text: qsTr("No active media streams detected yet.")
                            }
                        }
                    }
                }
            }

            // Right sidebar: Live Chat + Attendees
            NativeLiveSidebar {
                id: liveSidebar
                liveClient: roomClient
                sidebarTab: root.sidebarTab
                onSidebarTabChanged: {
                    if (root.sidebarTab !== liveSidebar.sidebarTab) {
                        root.sidebarTab = liveSidebar.sidebarTab
                    }
                }
            }
        }
    }

    NativeLiveDevicePopup {
        id: deviceSettingsPopup
        parent: root
        liveClient: roomClient
    }
}
