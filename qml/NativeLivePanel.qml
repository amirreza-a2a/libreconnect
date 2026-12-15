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

    signal switchToWebModeRequested()
    signal connectRequested()
    signal freshBootstrapFromWebViewRequested(string roomUrl)
    signal toastRequested(string message, bool isError)
    signal recordingSaved(string zipPath)
    signal openRecordedZipRequested(string zipPath)

    property int sidebarTab: 0 // 0 = chat, 1 = attendees
    property bool webcamCollapsed: false
    property bool webcamPipMode: true
    property bool recordingBannerDismissed: false
    readonly property bool hasWebcamPod: liveClient.liveWebcamUrl !== "" || liveClient.unsupportedWebcamNotice !== ""
    readonly property bool webcamPromoted: root.hasWebcamPod && liveClient.liveVideoUrl === "" && !root.webcamCollapsed
    readonly property bool webcamDocked: root.hasWebcamPod && !root.webcamPipMode && liveClient.liveVideoUrl !== "" && !root.webcamCollapsed
    readonly property string activeWebcamSpeaker: (liveClient.liveWebcamStreams && liveClient.liveWebcamStreams.length > 0 && liveClient.liveWebcamStreams[0].speakerName)
                                                ? String(liveClient.liveWebcamStreams[0].speakerName)
                                                : ""
    readonly property int activeVideoCount: (liveClient.liveVideoUrl !== "" ? 1 : 0)
                                            + (liveClient.liveWebcamStreams ? liveClient.liveWebcamStreams.length : 0)

    color: "#0b0e14"

    function formatBytes(bytes) {
        const b = Number(bytes || 0)
        let raw = ""
        if (b < 1024) raw = b + " B"
        else if (b < 1024 * 1024) raw = (b / 1024).toFixed(1) + " KB"
        else raw = (b / (1024 * 1024)).toFixed(2) + " MB"
        return "\u2066" + raw + "\u2069"
    }

    function formatRecordingDuration(sec) {
        const total = Math.max(0, Math.floor(sec || 0))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (n) => n < 10 ? "0" + n : "" + n
        const raw = h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
        return "\u2066" + raw + "\u2069"
    }

    function recordingFileNameOnly(pathStr) {
        const clean = String(pathStr || "").replace(/\\/g, "/")
        const idx = clean.lastIndexOf("/")
        return idx >= 0 ? clean.slice(idx + 1) : clean
    }

    function roleLabel(role) {
        const r = String(role || "").toLowerCase()
        if (r === "host" || r === "owner") return qsTr("میزبان")
        if (r === "presenter") return qsTr("ارائه‌دهنده")
        return qsTr("شرکت‌کننده")
    }

    function streamKindLabel(kind) {
        if (kind === "screenshare") return qsTr("اشتراک صفحه")
        if (kind === "cameraVoip") return qsTr("صدا و ویدیو")
        if (kind === "audio") return qsTr("صدا (VoIP)")
        return qsTr("ویدیو")
    }

    function connectCurrentRoom() {
        const url = String(root.currentRoomUrl || "").trim()
        if (url === "") {
            root.toastRequested(qsTr("ابتدا آدرس اتاق کلاس را در نوار آدرس وارد کنید یا در نمای وب وارد کلاس شوید."), true)
            return
        }
        root.connectRequested()
    }

    function connectWithCapturedOrFallback(captured) {
        const url = String(root.currentRoomUrl || "").trim()
        if (captured && liveClient.connectWithBootstrap(captured, url, root.webSession)) {
            return
        }
        if (url !== "") {
            liveClient.connectToRoom(url, root.webSession)
        }
    }

    function completeWebViewBootstrapFallback(htmlBody, finalUrl, roomUrl) {
        return liveClient.connectWithBootstrapHtml(htmlBody, finalUrl, roomUrl)
    }

    function syncWebcamPlayback() {
        if (!root.webcamCollapsed && liveClient.liveWebcamUrl !== "") {
            webcamMpv.loadLiveVideo(liveClient.liveWebcamUrl)
        } else {
            webcamMpv.stopLive()
        }
    }

    onWebcamCollapsedChanged: root.syncWebcamPlayback()

    function disconnectRoom() {
        if (deviceSettingsPopup.opened) {
            deviceSettingsPopup.close()
        }
        root.webcamCollapsed = false
        liveClient.stopPublishing()
        liveMpv.stopLive()
        webcamMpv.stopLive()
        liveClient.disconnectFromRoom()
    }

    Component.onDestruction: root.disconnectRoom()

    LiveRoomClient {
        id: liveClient
        autoRecordLiveSessions: root.appSettings ? root.appSettings.autoRecordLiveSessions : false
        recordingOutputDir: root.webSession ? root.webSession.downloadsDir : ""

        onFreshBootstrapFromWebViewRequested: (roomUrl) => root.freshBootstrapFromWebViewRequested(roomUrl)

        onRecordingStateChanged: root.recordingBannerDismissed = false

        onRecordingSaved: (zipPath) => root.recordingSaved(zipPath)

        onLiveMediaUrlsChanged: {
            liveMpv.loadLiveVideo(liveClient.liveVideoUrl)
            liveMpv.syncLiveAudioUrls(liveClient.liveAudioUrls)
            root.syncWebcamPlayback()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Native live control bar (single row when wide, wraps cleanly on narrow split-screen windows)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(54, liveHeaderGrid.implicitHeight + 16)
            color: "#111622"
            clip: true

            GridLayout {
                id: liveHeaderGrid
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                anchors.topMargin: 8
                anchors.bottomMargin: 8
                columns: root.width < 980 ? 1 : 2
                columnSpacing: 10
                rowSpacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 180
                    spacing: 10

                    Rectangle {
                        Layout.preferredWidth: 10
                        Layout.preferredHeight: 10
                        radius: 5
                        color: liveClient.connected ? "#22c55e" : (liveClient.connecting ? "#f59e0b" : "#64748b")
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1

                        Label {
                            text: liveClient.roomName !== "" ? liveClient.roomName : qsTr("کلاینت نیتیو کلاس زنده (بتا)")
                            color: "#f1f5f9"
                            font.pixelSize: 13
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        Label {
                            text: liveClient.statusText + (liveClient.userName !== "" ? ("  •  " + liveClient.userName) : "")
                            color: "#94a3b8"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: root.width < 980
                    Layout.alignment: Qt.AlignVCenter | Qt.AlignRight
                    spacing: 8

                    // Recording Status Light (چراغ وضعیت ضبط)
                    Rectangle {
                        id: recStatusPill
                        radius: 8
                        width: Math.min(240, recStatusRow.implicitWidth + 16)
                        height: 30
                        color: {
                            if (liveClient.recordingState === LiveRoomClient.RecordingActive) return "#2a1215"
                            if (liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#271b08"
                            if (liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#052e16"
                            if (liveClient.recordingState === LiveRoomClient.RecordingError) return "#3f1419"
                            return "#161b26"
                        }
                        border.width: 1
                        border.color: {
                            if (liveClient.recordingState === LiveRoomClient.RecordingActive) return "#ef4444"
                            if (liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#f59e0b"
                            if (liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#15803d"
                            if (liveClient.recordingState === LiveRoomClient.RecordingError) return "#dc2626"
                            return "#243045"
                        }

                        MouseArea {
                            id: recPillHover
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.NoButton
                        }

                        ToolTip.visible: recPillHover.containsMouse
                                         && liveClient.recordingState === LiveRoomClient.RecordingError
                                         && liveClient.recordingError !== ""
                        ToolTip.text: liveClient.recordingError

                        RowLayout {
                            id: recStatusRow
                            anchors.centerIn: parent
                            spacing: 7

                            Rectangle {
                                id: recLightDot
                                Layout.preferredWidth: 9
                                Layout.preferredHeight: 9
                                radius: 5
                                color: {
                                    if (liveClient.recordingState === LiveRoomClient.RecordingActive) return "#ef4444"
                                    if (liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#f59e0b"
                                    if (liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#22c55e"
                                    if (liveClient.recordingState === LiveRoomClient.RecordingError) return "#ef4444"
                                    return "#64748b"
                                }
                                opacity: 1.0

                                onVisibleChanged: if (!visible || !liveClient.isRecording) recLightDot.opacity = 1.0

                                Connections {
                                    target: liveClient
                                    function onRecordingStateChanged() {
                                        if (!liveClient.isRecording) {
                                            recLightDot.opacity = 1.0
                                        }
                                    }
                                }

                                SequentialAnimation {
                                    running: recLightDot.visible && liveClient.isRecording
                                    loops: Animation.Infinite
                                    onStopped: recLightDot.opacity = 1.0

                                    OpacityAnimator {
                                        target: recLightDot
                                        from: 1.0
                                        to: 0.28
                                        duration: 750
                                        easing.type: Easing.InOutSine
                                    }
                                    OpacityAnimator {
                                        target: recLightDot
                                        from: 0.28
                                        to: 1.0
                                        duration: 750
                                        easing.type: Easing.InOutSine
                                    }
                                }
                            }

                            Label {
                                Layout.maximumWidth: 204
                                elide: Text.ElideRight
                                font.pixelSize: 11
                                color: {
                                    if (liveClient.recordingState === LiveRoomClient.RecordingActive) return "#fecaca"
                                    if (liveClient.recordingState === LiveRoomClient.RecordingFinalizing) return "#fde68a"
                                    if (liveClient.recordingState === LiveRoomClient.RecordingSaved) return "#86efac"
                                    if (liveClient.recordingState === LiveRoomClient.RecordingError) return "#fca5a5"
                                    return "#94a3b8"
                                }
                                text: {
                                    if (liveClient.recordingState === LiveRoomClient.RecordingActive) {
                                        return qsTr("در حال ضبط · %1 · %2")
                                            .arg(root.formatRecordingDuration(liveClient.recordingDurationSec))
                                            .arg(root.formatBytes(liveClient.recordingBytesWritten))
                                    }
                                    if (liveClient.recordingState === LiveRoomClient.RecordingFinalizing) {
                                        return qsTr("در حال ذخیره...")
                                    }
                                    if (liveClient.recordingState === LiveRoomClient.RecordingSaved) {
                                        return qsTr("در کتابخانه ذخیره شد")
                                    }
                                    if (liveClient.recordingState === LiveRoomClient.RecordingError) {
                                        return qsTr("خطا در ضبط کلاس")
                                    }
                                    return qsTr("آماده ضبط")
                                }
                            }
                        }
                    }

                    AppButton {
                        compact: true
                        danger: liveClient.isRecording
                        enabled: liveClient.connected && liveClient.recordingState !== LiveRoomClient.RecordingFinalizing
                        text: liveClient.isRecording ? qsTr("توقف ضبط") : qsTr("ضبط کلاس")
                        ToolTip.visible: hovered
                        ToolTip.text: liveClient.isRecording
                                      ? qsTr("توقف ضبط و ذخیرهٔ بستهٔ آفلاین ‎.zip در کتابخانه")
                                      : qsTr("شروع ضبط مستقیم کلاس در قالب ‎.zip آفلاین")
                        onClicked: {
                            if (liveClient.isRecording) {
                                liveClient.stopRecording()
                            } else {
                                liveClient.startRecording()
                            }
                        }
                    }

                    AppButton {
                        compact: true
                        primary: !liveClient.connected && !liveClient.connecting
                        enabled: liveClient.webSocketsSupported
                        text: (liveClient.connected || liveClient.connecting)
                              ? qsTr("قطع اتصال")
                              : qsTr("اتصال زنده به کلاس")
                        onClicked: {
                            if (liveClient.connected || liveClient.connecting) {
                                root.disconnectRoom()
                            } else {
                                root.connectCurrentRoom()
                            }
                        }
                    }

                    AppButton {
                        compact: true
                        primary: liveClient.handRaised
                        visible: liveClient.connected
                        text: liveClient.handRaised ? qsTr("پایین آوردن دست") : qsTr("بالا بردن دست")
                        onClicked: liveClient.toggleRaiseHand()
                    }

                    AppButton {
                        compact: true
                        text: qsTr("بازگشت به نمای وب")
                        onClicked: {
                            root.disconnectRoom()
                            root.switchToWebModeRequested()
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

        // Error or missing WebSockets banner
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: errorLabel.implicitHeight + 18
            visible: liveClient.lastError !== "" || liveClient.publishError !== "" || !liveClient.webSocketsSupported
            color: "#3f1419"

            Label {
                id: errorLabel
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.WordWrap
                color: "#fecaca"
                font.pixelSize: 12
                text: !liveClient.webSocketsSupported
                      ? qsTr("ماژول Qt6::WebSockets هنگام کامپایل نصب نبوده است. برای فعال‌سازی حالت نیتیو، بستهٔ qt6-websockets-dev را نصب کرده و برنامه را دوباره بیلد کنید.")
                      : (liveClient.lastError !== "" ? liveClient.lastError : liveClient.publishError)
            }
        }

        // Recording Saved / Error non-intrusive banner
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(42, recBannerRow.implicitHeight + 12)
            visible: !root.recordingBannerDismissed
                     && (liveClient.recordingState === LiveRoomClient.RecordingSaved
                         || liveClient.recordingState === LiveRoomClient.RecordingError)
            color: liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#052e16" : "#3f1419"

            RowLayout {
                id: recBannerRow
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 8
                    Layout.preferredHeight: 8
                    radius: 4
                    color: liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#22c55e" : "#ef4444"
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                    color: liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#bbf7d0" : "#fecaca"
                    text: liveClient.recordingState === LiveRoomClient.RecordingSaved
                          ? qsTr("در کتابخانه ذخیره شد: \u2066%1\u2069")
                                .arg(root.recordingFileNameOnly(liveClient.lastRecordedZipPath))
                          : (liveClient.recordingError !== ""
                             ? liveClient.recordingError
                             : qsTr("ذخیره‌سازی ضبط کلاس با خطا مواجه شد."))
                }

                AppButton {
                    compact: true
                    primary: true
                    visible: liveClient.recordingState === LiveRoomClient.RecordingSaved
                             && liveClient.lastRecordedZipPath !== ""
                    text: qsTr("پخش در پخش‌کننده")
                    onClicked: {
                        const zipPath = liveClient.lastRecordedZipPath
                        root.recordingBannerDismissed = true
                        root.disconnectRoom()
                        root.openRecordedZipRequested(zipPath)
                    }
                }

                AppButton {
                    compact: true
                    text: "✕"
                    onClicked: root.recordingBannerDismissed = true
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: liveClient.recordingState === LiveRoomClient.RecordingSaved ? "#15803d" : "#7f1d1d"
            }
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
                            { title: qsTr("سرور فعال"), value: liveClient.serverHost !== "" ? liveClient.serverHost : "—" },
                            { title: qsTr("حاضران"), value: String(liveClient.attendees.length) },
                            { title: qsTr("بسته‌های باینری"), value: String(liveClient.binaryPacketsCount) },
                            { title: qsTr("ترافیک دریافتی"), value: root.formatBytes(liveClient.binaryBytesCount) }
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
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 2

                                Label {
                                    text: statCard.modelData.title
                                    color: "#94a3b8"
                                    font.pixelSize: 10
                                }
                                Label {
                                    text: statCard.modelData.value
                                    color: "#f1f5f9"
                                    font.pixelSize: 13
                                    font.bold: true
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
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
                                visible: liveClient.liveVideoUrl !== ""
                                deepFilterLadspaPath: root.deepFilterManager ? root.deepFilterManager.ladspaPluginPath : ""
                                deepFilterEnabled: root.appSettings
                                                   && root.appSettings.deepFilterEnabled
                                                   && (root.deepFilterManager ? root.deepFilterManager.ladspaInstalled : false)
                                Component.onCompleted: {
                                    if (root.appSettings) {
                                        liveMpv.voiceEnhanceMode = root.appSettings.defaultVoiceEnhanceMode
                                    }
                                    if (liveClient.liveVideoUrl !== "") {
                                        liveMpv.loadLiveVideo(liveClient.liveVideoUrl)
                                    }
                                    if (liveClient.liveAudioUrls.length > 0) {
                                        liveMpv.syncLiveAudioUrls(liveClient.liveAudioUrls)
                                    }
                                }
                            }

                            // Stage placeholder when no screenshare or promoted webcam is active
                            ColumnLayout {
                                anchors.centerIn: parent
                                width: Math.min(parent.width - 48, 460)
                                visible: liveClient.liveVideoUrl === "" && !root.webcamPromoted
                                spacing: 8

                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    text: liveClient.liveAudioUrls.length > 0
                                          ? "🔊"
                                          : (liveClient.connected ? "🖥️" : "📡")
                                    font.pixelSize: 32
                                }

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    color: "#e2e8f0"
                                    font.pixelSize: 13
                                    font.bold: true
                                    text: liveClient.liveAudioUrls.length > 0
                                          ? qsTr("صدای زندهٔ کلاس در حال پخش است (%1 جریان)").arg(liveClient.liveAudioUrls.length)
                                          : (liveClient.connected
                                             ? qsTr("اتصال زنده برقرار است — در انتظار اشتراک صفحه یا صدا")
                                             : qsTr("آمادهٔ اتصال نیتیو به کلاس"))
                                }

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    color: liveClient.unsupportedVideoNotice !== "" ? "#fbbf24" : "#64748b"
                                    font.pixelSize: 11
                                    text: liveClient.unsupportedVideoNotice !== ""
                                          ? liveClient.unsupportedVideoNotice
                                          : (liveClient.connected
                                             ? qsTr("به‌محض شروع اشتراک صفحه توسط استاد، تصویر به‌صورت خودکار با تأخیر کم در همین بخش پخش می‌شود.")
                                             : qsTr("ابتدا در «نمای وب» وارد کلاس شوید و سپس روی «اتصال زنده به کلاس» کلیک کنید."))
                                }
                            }

                            // Collapsible Instructor Video Pod (FtStage)
                            Rectangle {
                                id: webcamPod
                                visible: root.hasWebcamPod
                                z: 5
                                radius: root.webcamPromoted ? 0 : 10
                                color: "#0b0f18"
                                border.width: root.webcamPromoted ? 0 : 1
                                border.color: "#243045"
                                clip: true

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

                                ColumnLayout {
                                    anchors.fill: parent
                                    spacing: 0

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 34
                                        color: "#111622"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 8
                                            spacing: 6

                                            Rectangle {
                                                Layout.preferredWidth: 8
                                                Layout.preferredHeight: 8
                                                radius: 4
                                                color: liveClient.liveWebcamUrl !== "" ? "#22c55e" : "#f59e0b"
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                elide: Text.ElideRight
                                                color: "#f1f5f9"
                                                font.pixelSize: 11
                                                font.bold: true
                                                text: root.activeWebcamSpeaker !== ""
                                                      ? qsTr("ویدیوی استاد • %1").arg(root.activeWebcamSpeaker)
                                                      : qsTr("ویدیوی استاد")
                                            }

                                            AppButton {
                                                compact: true
                                                visible: liveClient.liveVideoUrl !== "" && !root.webcamCollapsed
                                                text: root.webcamPipMode ? "◧" : "❐"
                                                ToolTip.visible: hovered
                                                ToolTip.text: root.webcamPipMode
                                                              ? qsTr("چسباندن به کنار صفحه")
                                                              : qsTr("نمایش پنجرهٔ شناور (PiP)")
                                                onClicked: root.webcamPipMode = !root.webcamPipMode
                                            }

                                            AppButton {
                                                compact: true
                                                text: root.webcamCollapsed ? "▾" : "▴"
                                                ToolTip.visible: hovered
                                                ToolTip.text: root.webcamCollapsed
                                                              ? qsTr("باز کردن ویدیوی استاد")
                                                              : qsTr("بستن موقت ویدیوی استاد")
                                                onClicked: root.webcamCollapsed = !root.webcamCollapsed
                                            }
                                        }

                                        Rectangle {
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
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
                                            visible: liveClient.liveWebcamUrl !== ""
                                            Component.onCompleted: root.syncWebcamPlayback()
                                        }

                                        Label {
                                            anchors.centerIn: parent
                                            width: Math.max(120, parent.width - 24)
                                            visible: liveClient.liveWebcamUrl === "" && liveClient.unsupportedWebcamNotice !== ""
                                            horizontalAlignment: Text.AlignHCenter
                                            wrapMode: Text.WordWrap
                                            color: "#fbbf24"
                                            font.pixelSize: 11
                                            text: liveClient.unsupportedWebcamNotice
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
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                height: 1
                                color: "#1e2636"
                            }

                            RowLayout {
                                id: audioBarRow
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                anchors.topMargin: 7
                                anchors.bottomMargin: 7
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
                                            ToolTip.visible: hovered
                                            ToolTip.text: liveMpv.muted ? qsTr("وصل صدا") : qsTr("قطع صدا")
                                            onClicked: liveMpv.toggleMute()
                                        }

                                        VolumeSlider {
                                            id: liveVolSlider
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
                                            text: liveMpv.muted ? qsTr("بی‌صدا") : (Math.round(liveMpv.volume) + "%")
                                            color: liveMpv.volume > 100 ? "#f59e0b" : "#94a3b8"
                                            font.pixelSize: 11
                                            Layout.preferredWidth: 42
                                        }
                                    }

                                    AppButton {
                                        compact: true
                                        primary: liveMpv.voiceEnhanceMode > 0
                                        text: liveMpv.voiceEnhanceMode === 0
                                              ? qsTr("🎙 تقویت صدا")
                                              : (liveMpv.voiceEnhanceMode === 1 ? qsTr("🎙 شفاف") : qsTr("🎙 استودیو"))
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("چرخهٔ بهبود صدای زنده: خاموش ← شفاف ← استودیو")
                                        onClicked: liveMpv.cycleVoiceEnhanceMode()
                                    }

                                    // Student / Presenter Mic & Webcam publish controls
                                    Rectangle {
                                        width: 1
                                        height: 22
                                        color: "#243045"
                                        visible: liveClient.connected
                                    }

                                    AppButton {
                                        compact: true
                                        primary: liveClient.publishingAudio
                                        visible: liveClient.connected && liveClient.canPublishAudio
                                        text: liveClient.publishingAudio ? qsTr("🎙 قطع میکروفون") : qsTr("🎙 میکروفون")
                                        ToolTip.visible: hovered
                                        ToolTip.text: liveClient.publishingAudio
                                                      ? qsTr("توقف ارسال صدای میکروفون")
                                                      : qsTr("شروع ارسال صدای میکروفون به کلاس")
                                        onClicked: liveClient.togglePublishAudio()
                                    }

                                    AppButton {
                                        compact: true
                                        visible: liveClient.connected && liveClient.publishingAudio
                                        text: liveClient.micMuted ? qsTr("🔇 بی‌صدا") : qsTr("🎤 فعال")
                                        ToolTip.visible: hovered
                                        ToolTip.text: liveClient.micMuted
                                                      ? qsTr("وصل مجدد میکروفون")
                                                      : qsTr("بی‌صدا کردن موقت میکروفون")
                                        onClicked: liveClient.toggleMicMute()
                                    }

                                    AppButton {
                                        compact: true
                                        primary: liveClient.publishingVideo
                                        visible: liveClient.connected && liveClient.canPublishVideo
                                        text: liveClient.publishingVideo ? qsTr("📷 قطع وب‌کم") : qsTr("📷 وب‌کم")
                                        ToolTip.visible: hovered
                                        ToolTip.text: liveClient.publishingVideo
                                                      ? qsTr("توقف ارسال تصویر وب‌کم")
                                                      : qsTr("شروع ارسال تصویر وب‌کم به کلاس")
                                        onClicked: liveClient.togglePublishVideo()
                                    }

                                    Label {
                                        visible: liveClient.connected && !liveClient.canPublishAudio && !liveClient.canPublishVideo
                                        height: 30
                                        width: Math.min(implicitWidth, audioControlsFlow.width)
                                        verticalAlignment: Text.AlignVCenter
                                        color: "#64748b"
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                        text: qsTr("در انتظار مجوز میکروفون/وب‌کم از استاد")
                                    }

                                    AppButton {
                                        id: deviceSettingsBtn
                                        compact: true
                                        visible: liveClient.connected && (liveClient.canPublishAudio || liveClient.canPublishVideo)
                                        text: "⚙"
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("انتخاب میکروفون و وب‌کم")
                                        onClicked: {
                                            liveClient.refreshMediaDevices()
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
                                    radius: 6
                                    color: (liveClient.liveAudioUrls.length > 0 || root.activeVideoCount > 0) ? "#052e16" : "#1e293b"
                                    border.width: 1
                                    border.color: (liveClient.liveAudioUrls.length > 0 || root.activeVideoCount > 0) ? "#15803d" : "#334155"
                                    implicitWidth: mediaBadgeLbl.implicitWidth + 14
                                    implicitHeight: 24

                                    Label {
                                        id: mediaBadgeLbl
                                        anchors.centerIn: parent
                                        text: qsTr("صدا: %1  •  ویدیو: %2")
                                              .arg(liveClient.liveAudioUrls.length)
                                              .arg(root.activeVideoCount)
                                        color: (liveClient.liveAudioUrls.length > 0 || root.activeVideoCount > 0) ? "#4ade80" : "#94a3b8"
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
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 6

                        Label {
                            text: qsTr("جریان‌های زندهٔ شناسایی‌شده (wss://:1443)")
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
                            model: liveClient.activeStreams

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
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    spacing: 8

                                    Rectangle {
                                        radius: 5
                                        color: streamDelegate.modelData.kind === "screenshare"
                                               ? "#1e3a8a"
                                               : (streamDelegate.modelData.kind === "cameraVoip" ? "#5b21b6" : "#064e3b")
                                        implicitWidth: kindLbl.implicitWidth + 10
                                        implicitHeight: 22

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
                                            text: qsTr("%1  •  %2 بسته  •  %3")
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
                                visible: liveClient.activeStreams.length === 0
                                color: "#64748b"
                                font.pixelSize: 11
                                text: qsTr("هنوز جریان رسانه‌ای فعالی ثبت نشده است.")
                            }
                        }
                    }
                }
            }

            // Right sidebar: Live Chat + Attendees
            Rectangle {
                Layout.preferredWidth: 310
                Layout.fillHeight: true
                color: "#111622"

                Rectangle {
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    width: 1
                    color: "#1e2636"
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        AppButton {
                            Layout.fillWidth: true
                            compact: true
                            primary: root.sidebarTab === 0
                            text: qsTr("گفتگو (%1)").arg(liveClient.liveChatMessages.length)
                            onClicked: root.sidebarTab = 0
                        }

                        AppButton {
                            Layout.fillWidth: true
                            compact: true
                            primary: root.sidebarTab === 1
                            text: qsTr("حاضران (%1)").arg(liveClient.attendees.length)
                            onClicked: root.sidebarTab = 1
                        }
                    }

                    // Live Chat tab
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        visible: root.sidebarTab === 0
                        spacing: 8

                        ListView {
                            id: liveChatList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            spacing: 6
                            model: liveClient.liveChatMessages

                            onCountChanged: {
                                if (count > 0) {
                                    Qt.callLater(() => liveChatList.positionViewAtEnd())
                                }
                            }

                            delegate: Rectangle {
                                id: chatDelegate
                                required property var modelData
                                width: ListView.view ? ListView.view.width : 260
                                height: chatCol.implicitHeight + 14
                                radius: 8
                                color: "#151c2c"

                                ColumnLayout {
                                    id: chatCol
                                    anchors.fill: parent
                                    anchors.margins: 7
                                    spacing: 2

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            text: chatDelegate.modelData.sender
                                            color: "#60a5fa"
                                            font.pixelSize: 11
                                            font.bold: true
                                            Layout.fillWidth: true
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            text: chatDelegate.modelData.time
                                            color: "#64748b"
                                            font.pixelSize: 10
                                        }
                                    }

                                    Label {
                                        text: chatDelegate.modelData.text
                                        color: "#e2e8f0"
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                        Layout.fillWidth: true
                                    }
                                }
                            }

                            Label {
                                anchors.centerIn: parent
                                visible: liveClient.liveChatMessages.length === 0
                                color: "#64748b"
                                font.pixelSize: 12
                                text: qsTr("هنوز پیامی دریافت نشده است.")
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 34
                                radius: 8
                                color: "#0b0e14"
                                border.width: 1
                                border.color: chatInput.activeFocus ? "#3b82f6" : "#243045"

                                TextInput {
                                    id: chatInput
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: "#e2e8f0"
                                    font.pixelSize: 12
                                    clip: true
                                    enabled: liveClient.connected
                                    onAccepted: {
                                        if (text.trim() !== "") {
                                            liveClient.sendChatMessage(text)
                                            text = ""
                                        }
                                    }

                                    Text {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        text: liveClient.connected ? qsTr("پیام خود را بنویسید...") : qsTr("ابتدا متصل شوید")
                                        color: "#64748b"
                                        font.pixelSize: 11
                                        visible: !chatInput.text && !chatInput.activeFocus
                                    }
                                }
                            }

                            AppButton {
                                compact: true
                                primary: true
                                enabled: liveClient.connected && chatInput.text.trim() !== ""
                                text: qsTr("ارسال")
                                onClicked: {
                                    liveClient.sendChatMessage(chatInput.text)
                                    chatInput.text = ""
                                }
                            }
                        }
                    }

                    // Attendees tab
                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        visible: root.sidebarTab === 1
                        clip: true
                        spacing: 6
                        model: liveClient.attendees

                        delegate: Rectangle {
                            id: attendeeDelegate
                            required property var modelData
                            width: ListView.view ? ListView.view.width : 260
                            height: 40
                            radius: 8
                            color: "#151c2c"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                spacing: 8

                                Label {
                                    text: attendeeDelegate.modelData.name
                                    color: "#f1f5f9"
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }

                                Rectangle {
                                    radius: 5
                                    color: attendeeDelegate.modelData.role === "host" ? "#7c2d12" : "#1e293b"
                                    implicitWidth: roleLbl.implicitWidth + 10
                                    implicitHeight: 20

                                    Label {
                                        id: roleLbl
                                        anchors.centerIn: parent
                                        text: root.roleLabel(attendeeDelegate.modelData.role)
                                        color: "#cbd5e1"
                                        font.pixelSize: 10
                                    }
                                }
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            visible: liveClient.attendees.length === 0
                            color: "#64748b"
                            font.pixelSize: 12
                            text: qsTr("لیست حاضران خالی است.")
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: deviceSettingsPopup
        parent: root
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 48 : 380, 380)
        modal: true
        padding: 16
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: Rectangle {
            radius: 12
            color: "#111622"
            border.width: 1
            border.color: "#243045"
        }

        contentItem: ColumnLayout {
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: qsTr("تنظیمات میکروفون و وب‌کم")
                    color: "#f1f5f9"
                    font.pixelSize: 13
                    font.bold: true
                }

                AppButton {
                    compact: true
                    text: "↻"
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("تازه‌سازی لیست دستگاه‌ها")
                    onClicked: liveClient.refreshMediaDevices()
                }

                AppButton {
                    compact: true
                    text: "✕"
                    onClicked: deviceSettingsPopup.close()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Label {
                    text: qsTr("میکروفون ورودی")
                    color: "#94a3b8"
                    font.pixelSize: 11
                }

                ComboBox {
                    id: micDeviceCombo
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    model: liveClient.audioInputDevices
                    textRole: "label"
                    enabled: liveClient.audioInputDevices.length > 0
                    currentIndex: {
                        const devs = liveClient.audioInputDevices || []
                        for (let i = 0; i < devs.length; ++i) {
                            if (String(devs[i].id || "") === liveClient.selectedAudioDeviceId) return i
                        }
                        return devs.length > 0 ? 0 : -1
                    }

                    background: Rectangle {
                        radius: 8
                        color: micDeviceCombo.hovered ? "#1e293b" : "#151c2c"
                        border.width: 1
                        border.color: micDeviceCombo.activeFocus ? "#3b82f6" : "#243045"
                    }

                    contentItem: Label {
                        leftPadding: 10
                        rightPadding: 24
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        color: "#e2e8f0"
                        font.pixelSize: 12
                        text: (micDeviceCombo.currentIndex >= 0 && micDeviceCombo.currentIndex < liveClient.audioInputDevices.length)
                              ? liveClient.audioInputDevices[micDeviceCombo.currentIndex].label
                              : qsTr("میکروفونی یافت نشد")
                    }

                    popup: Popup {
                        y: micDeviceCombo.height + 4
                        width: micDeviceCombo.width
                        padding: 4
                        background: Rectangle {
                            radius: 8
                            color: "#111622"
                            border.width: 1
                            border.color: "#2563eb"
                        }
                        contentItem: ListView {
                            clip: true
                            implicitHeight: Math.min(contentHeight, 200)
                            model: micDeviceCombo.popup.visible ? micDeviceCombo.delegateModel : null
                        }
                    }

                    delegate: ItemDelegate {
                        id: micDelegate
                        required property var modelData
                        required property int index
                        width: ListView.view ? ListView.view.width : 280
                        highlighted: micDeviceCombo.highlightedIndex === micDelegate.index
                        contentItem: Label {
                            text: micDelegate.modelData.label
                            color: "#f1f5f9"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            radius: 6
                            color: micDelegate.highlighted ? "#1e293b" : "transparent"
                        }
                    }

                    onActivated: (idx) => {
                        if (idx >= 0 && idx < liveClient.audioInputDevices.length) {
                            liveClient.selectedAudioDeviceId = liveClient.audioInputDevices[idx].id
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Label {
                    text: qsTr("دوربین (وب‌کم)")
                    color: "#94a3b8"
                    font.pixelSize: 11
                }

                ComboBox {
                    id: camDeviceCombo
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    model: liveClient.videoInputDevices
                    textRole: "label"
                    enabled: liveClient.videoInputDevices.length > 0
                    currentIndex: {
                        const devs = liveClient.videoInputDevices || []
                        for (let i = 0; i < devs.length; ++i) {
                            if (String(devs[i].id || "") === liveClient.selectedVideoDeviceId) return i
                        }
                        return devs.length > 0 ? 0 : -1
                    }

                    background: Rectangle {
                        radius: 8
                        color: camDeviceCombo.hovered ? "#1e293b" : "#151c2c"
                        border.width: 1
                        border.color: camDeviceCombo.activeFocus ? "#3b82f6" : "#243045"
                    }

                    contentItem: Label {
                        leftPadding: 10
                        rightPadding: 24
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        color: "#e2e8f0"
                        font.pixelSize: 12
                        text: (camDeviceCombo.currentIndex >= 0 && camDeviceCombo.currentIndex < liveClient.videoInputDevices.length)
                              ? liveClient.videoInputDevices[camDeviceCombo.currentIndex].label
                              : qsTr("وب‌کمی یافت نشد")
                    }

                    popup: Popup {
                        y: camDeviceCombo.height + 4
                        width: camDeviceCombo.width
                        padding: 4
                        background: Rectangle {
                            radius: 8
                            color: "#111622"
                            border.width: 1
                            border.color: "#2563eb"
                        }
                        contentItem: ListView {
                            clip: true
                            implicitHeight: Math.min(contentHeight, 200)
                            model: camDeviceCombo.popup.visible ? camDeviceCombo.delegateModel : null
                        }
                    }

                    delegate: ItemDelegate {
                        id: camDelegate
                        required property var modelData
                        required property int index
                        width: ListView.view ? ListView.view.width : 280
                        highlighted: camDeviceCombo.highlightedIndex === camDelegate.index
                        contentItem: Label {
                            text: camDelegate.modelData.label
                            color: "#f1f5f9"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            radius: 6
                            color: camDelegate.highlighted ? "#1e293b" : "transparent"
                        }
                    }

                    onActivated: (idx) => {
                        if (idx >= 0 && idx < liveClient.videoInputDevices.length) {
                            liveClient.selectedVideoDeviceId = liveClient.videoInputDevices[idx].id
                        }
                    }
                }
            }
        }
    }
}
