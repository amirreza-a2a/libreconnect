import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property WebSessionManager webSession
    property string currentRoomUrl: ""

    signal switchToWebModeRequested()
    signal connectRequested()
    signal toastRequested(string message, bool isError)

    property int sidebarTab: 0 // 0 = chat, 1 = attendees

    color: "#0b0e14"

    function formatBytes(bytes) {
        const b = Number(bytes || 0)
        if (b < 1024) return b + " B"
        if (b < 1024 * 1024) return (b / 1024).toFixed(1) + " KB"
        return (b / (1024 * 1024)).toFixed(2) + " MB"
    }

    function roleLabel(role) {
        const r = String(role || "").toLowerCase()
        if (r === "host" || r === "owner") return qsTr("میزبان")
        if (r === "presenter") return qsTr("ارائه‌دهنده")
        return qsTr("شرکت‌کننده")
    }

    function streamKindLabel(kind) {
        if (kind === "screenshare") return qsTr("اشتراک صفحه")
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
        if (captured && (captured.rawSwfParam || (captured.ticket && (captured.rtmpUrl || captured.wsUrl)))) {
            liveClient.connectWithBootstrap(captured)
            return
        }
        const url = String(root.currentRoomUrl || "").trim()
        if (url !== "") {
            liveClient.connectToRoom(url, root.webSession)
        }
    }

    function disconnectRoom() {
        liveClient.disconnectFromRoom()
    }

    LiveRoomClient {
        id: liveClient
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Native live control bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 54
            color: "#111622"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 10

                Rectangle {
                    width: 10
                    height: 10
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

                AppButton {
                    compact: true
                    primary: !liveClient.connected && !liveClient.connecting
                    enabled: liveClient.webSocketsSupported
                    text: (liveClient.connected || liveClient.connecting)
                          ? qsTr("قطع اتصال")
                          : qsTr("اتصال زنده به کلاس")
                    onClicked: {
                        if (liveClient.connected || liveClient.connecting) {
                            liveClient.disconnectFromRoom()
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
                    onClicked: root.switchToWebModeRequested()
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
            visible: liveClient.lastError !== "" || !liveClient.webSocketsSupported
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
                      : liveClient.lastError
            }
        }

        // Main dual-pane workspace
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Stage & Native Stream Telemetry
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 16
                spacing: 12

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
                            Layout.preferredHeight: 62
                            radius: 10
                            color: "#111622"
                            border.width: 1
                            border.color: "#1e2636"

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 2

                                Label {
                                    text: statCard.modelData.title
                                    color: "#94a3b8"
                                    font.pixelSize: 11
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

                // Active binary streams list
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 12
                    color: "#111622"
                    border.width: 1
                    border.color: "#1e2636"

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10

                        Label {
                            text: qsTr("جریان‌های زندهٔ شناسایی‌شده (پروتکل مستقیم wss://:1443)")
                            color: "#e2e8f0"
                            font.pixelSize: 13
                            font.bold: true
                        }

                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            spacing: 8
                            model: liveClient.activeStreams

                            delegate: Rectangle {
                                id: streamDelegate
                                required property var modelData
                                width: ListView.view ? ListView.view.width : 300
                                height: 58
                                radius: 8
                                color: "#151c2c"
                                border.width: 1
                                border.color: "#243045"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 10

                                    Rectangle {
                                        radius: 6
                                        color: streamDelegate.modelData.kind === "screenshare" ? "#1e3a8a" : "#064e3b"
                                        implicitWidth: kindLbl.implicitWidth + 14
                                        implicitHeight: 24

                                        Label {
                                            id: kindLbl
                                            anchors.centerIn: parent
                                            text: root.streamKindLabel(streamDelegate.modelData.kind)
                                            color: "#f8fafc"
                                            font.pixelSize: 11
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            text: streamDelegate.modelData.streamName
                                            color: "#f1f5f9"
                                            font.family: "monospace"
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }
                                        Label {
                                            text: qsTr("شناسه: %1  •  %2 بسته  •  %3")
                                                  .arg(streamDelegate.modelData.nsId)
                                                  .arg(streamDelegate.modelData.packets)
                                                  .arg(root.formatBytes(streamDelegate.modelData.bytes))
                                            color: "#94a3b8"
                                            font.pixelSize: 11
                                        }
                                    }
                                }
                            }

                            Label {
                                anchors.centerIn: parent
                                visible: liveClient.activeStreams.length === 0
                                width: Math.min(parent.width - 32, 420)
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.WordWrap
                                color: "#64748b"
                                font.pixelSize: 12
                                text: liveClient.connected
                                      ? qsTr("اتصال نیتیو برقرار است و منتظر انتشار جریان صدا یا اشتراک صفحه از سوی استاد هستیم...")
                                      : qsTr("ابتدا در «نمای وب» وارد پورتال دانشگاه شوید تا نشست شما ثبت شود، سپس آدرس کلاس را باز کرده و روی «اتصال زنده به کلاس» بزنید.")
                            }
                        }

                        // Beta architecture note
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: betaNoteRow.implicitHeight + 16
                            radius: 8
                            color: "#0f172a"
                            border.width: 1
                            border.color: "#1e3a8a"

                            RowLayout {
                                id: betaNoteRow
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 10

                                Label {
                                    Layout.fillWidth: true
                                    wrapMode: Text.WordWrap
                                    color: "#93c5fd"
                                    font.pixelSize: 11
                                    text: qsTr("نسخهٔ بتای کلاینت نیتیو: اتصال WebSocket، احراز هویت، لیست حاضران، چت زنده، بالابردن دست و دریافت بسته‌های باینری به‌صورت کامل در C++20 اجرا می‌شود. برای مشاهدهٔ تصویر و صدای زنده، هر زمان می‌توانید با یک کلیک به نمای وب بروید.")
                                }

                                AppButton {
                                    compact: true
                                    primary: true
                                    text: qsTr("پخش تصویر و صدا (وب)")
                                    onClicked: root.switchToWebModeRequested()
                                }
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
}
