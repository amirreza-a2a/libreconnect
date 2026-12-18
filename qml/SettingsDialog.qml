import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property AppSettings appSettings
    property var deepFilterManager: null
    required property WebSessionManager webSession

    signal closed()

    property string feedbackText: ""
    property bool feedbackIsError: false

    function showFeedback(msg, isError) {
        root.feedbackText = msg
        root.feedbackIsError = isError
    }

    function commitServerUrl() {
        if (root.webSession.saveServerBaseUrl(serverUrlInput.text)) {
            serverUrlInput.text = root.webSession.serverBaseUrl
            root.showFeedback(qsTr("آدرس سرور ذخیره شد: %1").arg(root.webSession.serverBaseUrl), false)
        } else {
            root.showFeedback(qsTr("آدرس واردشده معتبر نیست (مثلاً https://connect.example.edu)."), true)
        }
        serverUrlInput.focus = false
    }

    color: "#cc05080f"

    // Absorb background clicks; clicking dimmed backdrop closes settings
    MouseArea {
        anchors.fill: parent
        onClicked: root.closed()
    }

    FolderDialog {
        id: downloadsFolderDialog
        title: qsTr("انتخاب پوشهٔ ذخیرهٔ فایل‌های دانلودی")
        onAccepted: {
            root.webSession.downloadsDir = selectedFolder
            root.showFeedback(qsTr("پوشهٔ دانلودها به‌روزرسانی شد."), false)
        }
    }

    ProtocolRegistrar {
        id: protocolRegistrar
    }

    component ToggleRow: RowLayout {
        id: row
        property string title: ""
        property string subtitle: ""
        property bool checked: false
        signal toggled(bool newValue)

        Layout.fillWidth: true
        spacing: 12

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                Layout.fillWidth: true
                text: row.title
                color: "#f1f5f9"
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                visible: row.subtitle !== ""
                text: row.subtitle
                color: "#94a3b8"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }

        Rectangle {
            Layout.preferredWidth: 44
            Layout.preferredHeight: 24
            radius: 12
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: false
            color: row.checked ? "#2563eb" : "#1e293b"
            border.width: 1
            border.color: row.checked ? "#3b82f6" : "#334155"

            Behavior on color { ColorAnimation { duration: 140 } }

            Rectangle {
                width: 18
                height: 18
                radius: 9
                y: 3
                x: row.checked ? 23 : 3
                color: "#ffffff"

                Behavior on x { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: row.toggled(!row.checked)
            }
        }
    }

    component SectionCard: Rectangle {
        id: card
        property string heading: ""
        default property alias bodyData: innerCol.data

        Layout.fillWidth: true
        implicitHeight: cardCol.implicitHeight + 28
        radius: 12
        color: "#0d121c"
        border.width: 1
        border.color: "#1e293b"

        ColumnLayout {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 12

            Label {
                text: card.heading
                color: "#93c5fd"
                font.pixelSize: 13
                font.bold: true
            }

            ColumnLayout {
                id: innerCol
                Layout.fillWidth: true
                spacing: 12
            }
        }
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
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 16
                    color: "#131926"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    spacing: 10

                    Label {
                        text: qsTr("تنظیمات LibreConnect")
                        font.pixelSize: 16
                        font.bold: true
                        color: "#f8fafc"
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        compact: true
                        text: qsTr("بستن")
                        onClicked: root.closed()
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

                    // 1. Player & Display
                    SectionCard {
                        heading: qsTr("پخش‌کننده و نمایش")

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("سرعت پخش پیش‌فرض")
                                color: "#f1f5f9"
                                font.pixelSize: 13
                            }

                            Repeater {
                                model: [1.0, 1.25, 1.5, 2.0]

                                AppButton {
                                    required property double modelData
                                    compact: true
                                    active: Math.abs(root.appSettings.defaultPlaybackSpeed - modelData) < 0.05
                                    text: modelData + "x"
                                    onClicked: {
                                        root.appSettings.defaultPlaybackSpeed = modelData
                                        root.showFeedback(qsTr("سرعت پخش پیش‌فرض روی %1x تنظیم شد.").arg(modelData), false)
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("گام جلو و عقب بردن")
                                color: "#f1f5f9"
                                font.pixelSize: 13
                            }

                            Repeater {
                                model: [5, 10, 15, 30]

                                AppButton {
                                    required property int modelData
                                    compact: true
                                    active: root.appSettings.seekStepSeconds === modelData
                                    text: qsTr("%1 ثانیه").arg(modelData)
                                    onClicked: {
                                        root.appSettings.seekStepSeconds = modelData
                                        root.showFeedback(qsTr("گام پرش روی %1 ثانیه تنظیم شد.").arg(modelData), false)
                                    }
                                }
                            }
                        }

                        ToggleRow {
                            title: qsTr("نمایش پنل کتابخانهٔ دروس")
                            subtitle: qsTr("کلید میانبر K در تب پخش‌کننده نیز این پنل را باز و بسته می‌کند")
                            checked: root.appSettings.libraryPanelVisible
                            onToggled: (v) => root.appSettings.libraryPanelVisible = v
                        }

                        ToggleRow {
                            title: qsTr("نمایش پنل کناری چت‌های کلاس")
                            subtitle: qsTr("کلید میانبر C در تب پخش‌کننده نیز این پنل را باز و بسته می‌کند")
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
                                    text: qsTr("تقویت پیش‌فرض صدای استاد")
                                    color: "#f1f5f9"
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("میانبر V در پخش‌کننده: خاموش ← شفاف (حذف بم/سوت و وضوح) ← استودیو (حذف نویز عصبی)")
                                    color: "#94a3b8"
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                            }

                            Repeater {
                                model: [
                                    { mode: 0, label: qsTr("خاموش") },
                                    { mode: 1, label: qsTr("شفاف") },
                                    { mode: 2, label: qsTr("استودیو") }
                                ]

                                AppButton {
                                    required property var modelData
                                    compact: true
                                    active: root.appSettings.defaultVoiceEnhanceMode === modelData.mode
                                    text: modelData.label
                                    onClicked: {
                                        root.appSettings.defaultVoiceEnhanceMode = modelData.mode
                                        root.showFeedback(qsTr("حالت پیش‌فرض صدای استاد روی «%1» تنظیم شد.").arg(modelData.label), false)
                                    }
                                }
                            }
                        }

                        ToggleRow {
                            title: qsTr("پیروی خودکار از زوم و اسکرول استاد روی PDF")
                            subtitle: qsTr("نمایش دقیق همان بخشی از صفحه که استاد زوم کرده است")
                            checked: root.appSettings.defaultFollowPdfZoom
                            onToggled: (v) => root.appSettings.defaultFollowPdfZoom = v
                        }

                        ToggleRow {
                            title: qsTr("تم تیره برای تخته (تخته سیاه)")
                            subtitle: qsTr("رنگ خطوط وایت‌برد به‌طور خودکار برای پس‌زمینهٔ تیره تنظیم می‌شود")
                            checked: root.appSettings.defaultDarkBoard
                            onToggled: (v) => root.appSettings.defaultDarkBoard = v
                        }
                    }

                    // 2. Optional Studio Neural Engine (DeepFilterNet3)
                    SectionCard {
                        visible: root.deepFilterManager !== null
                        heading: qsTr("موتور استودیویی پیشرفته (DeepFilterNet3)")

                        Label {
                            Layout.fillWidth: true
                            visible: root.deepFilterManager && !root.deepFilterManager.supported
                            text: qsTr("نسخهٔ آمادهٔ DeepFilterNet3 در حال حاضر فقط برای لینوکس و ویندوز x86_64 پشتیبانی می‌شود. حالت «استودیو» همچنان با مدل عصبی داخلی کار می‌کند.")
                            color: "#94a3b8"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: root.deepFilterManager && root.deepFilterManager.supported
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
                                              ? qsTr("وضعیت: نصب‌شده و آماده (حجم: %1)").arg(root.deepFilterManager.installedSizeText)
                                              : qsTr("وضعیت: نصب‌نشده (مدل عصبی داخلی ~300 KB هم‌اکنون فعال است)")
                                        color: root.deepFilterManager && root.deepFilterManager.installed ? "#86efac" : "#f1f5f9"
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: root.deepFilterManager && root.deepFilterManager.ladspaPlaybackSupported
                                              ? qsTr("در لینوکس، DeepFilterNet3 هم در پخش زنده (LADSPA) و هم در خروجی ویدیو/صدا به کار می‌رود (دانلود ~۸۹ مگابایت با تأیید SHA-256).")
                                              : qsTr("در ویندوز، DeepFilterNet3 برای پاک‌سازی استودیویی خروجی MP4/M4A به کار می‌رود و پخش زنده از مدل عصبی داخلی استفاده می‌کند (~۲۷ مگابایت با تأیید SHA-256).")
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
                                    text: qsTr("دانلود و نصب")
                                    onClicked: root.deepFilterManager.install()
                                }

                                AppButton {
                                    compact: true
                                    visible: !(root.deepFilterManager && root.deepFilterManager.downloading)
                                             && (root.deepFilterManager && root.deepFilterManager.installed)
                                    text: qsTr("حذف موتور")
                                    onClicked: {
                                        root.deepFilterManager.uninstall()
                                        root.showFeedback(qsTr("موتور DeepFilterNet3 حذف شد."), false)
                                    }
                                }

                                AppButton {
                                    compact: true
                                    visible: root.deepFilterManager && root.deepFilterManager.downloading
                                    text: qsTr("لغو")
                                    onClicked: root.deepFilterManager.cancelInstall()
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: root.deepFilterManager && root.deepFilterManager.downloading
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
                                    radius: 3
                                    color: "#1e293b"
                                    LayoutMirroring.enabled: false
                                    LayoutMirroring.childrenInherit: false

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
                                visible: root.deepFilterManager && root.deepFilterManager.errorMessage !== ""
                                text: root.deepFilterManager ? root.deepFilterManager.errorMessage : ""
                                color: "#fca5a5"
                                font.pixelSize: 11
                                wrapMode: Text.Wrap
                            }

                            ToggleRow {
                                visible: root.deepFilterManager && root.deepFilterManager.installed
                                title: qsTr("استفاده از DeepFilterNet3 در حالت «استودیو»")
                                subtitle: qsTr("در صورت غیرفعال بودن، حالت «استودیو» از مدل عصبی سبک داخلی استفاده می‌کند")
                                checked: root.appSettings.deepFilterEnabled
                                onToggled: (v) => root.appSettings.deepFilterEnabled = v
                            }
                        }
                    }

                    // 2. University Server & Downloads
                    SectionCard {
                        heading: qsTr("سرور دانشگاه و دانلودها")

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                text: qsTr("آدرس پیش‌فرض سامانهٔ کلاس آنلاین دانشگاه:")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 34
                                    LayoutMirroring.enabled: false
                                    LayoutMirroring.childrenInherit: false
                                    radius: 8
                                    color: "#0b0e14"
                                    border.width: 1
                                    border.color: serverUrlInput.activeFocus ? "#3b82f6" : "#243045"

                                    TextInput {
                                        id: serverUrlInput
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: "#e2e8f0"
                                        selectionColor: "#2563eb"
                                        selectedTextColor: "#ffffff"
                                        font.family: "monospace"
                                        font.pixelSize: 12
                                        clip: true
                                        text: root.webSession.serverBaseUrl
                                        onAccepted: root.commitServerUrl()
                                    }
                                }

                                AppButton {
                                    compact: true
                                    primary: true
                                    text: qsTr("ذخیره")
                                    onClicked: root.commitServerUrl()
                                }
                            }

                            Label {
                                text: qsTr("سرورهای ذخیره‌شده (پشتیبانی از هر سرور Adobe Connect):")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                                Layout.topMargin: 6
                            }

                            Repeater {
                                model: root.webSession.serverProfiles
                                delegate: Rectangle {
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    implicitHeight: 38
                                    radius: 8
                                    color: modelData.url === root.webSession.serverBaseUrl ? "#16243d" : "#0b0e14"
                                    border.width: 1
                                    border.color: modelData.url === root.webSession.serverBaseUrl ? "#3b82f6" : "#1e293b"

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 8
                                        spacing: 8

                                        Label {
                                            text: modelData.name
                                            color: "#f1f5f9"
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                            Layout.preferredWidth: 150
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: modelData.url
                                            color: "#94a3b8"
                                            font.family: "monospace"
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }

                                        AppButton {
                                            compact: true
                                            text: modelData.url === root.webSession.serverBaseUrl ? qsTr("فعال") : qsTr("انتخاب")
                                            enabled: modelData.url !== root.webSession.serverBaseUrl
                                            onClicked: {
                                                if (root.webSession.selectServerProfile(index)) {
                                                    serverUrlInput.text = root.webSession.serverBaseUrl
                                                    root.showFeedback(qsTr("سرور فعال به %1 تغییر کرد.").arg(modelData.name), false)
                                                } else {
                                                    root.showFeedback(qsTr("نشانی «%1» پورتال عمومی است و به‌عنوان سرور PDF جایگزین نمی‌شود.").arg(modelData.url), true)
                                                }
                                            }
                                        }

                                        AppButton {
                                            compact: true
                                            text: qsTr("حذف")
                                            onClicked: {
                                                root.webSession.removeServerProfile(index)
                                                root.showFeedback(qsTr("سرور از فهرست حذف شد."), false)
                                            }
                                        }
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Layout.topMargin: 4

                                Rectangle {
                                    Layout.preferredWidth: 150
                                    Layout.preferredHeight: 34
                                    radius: 8
                                    color: "#0b0e14"
                                    border.width: 1
                                    border.color: newServerNameInput.activeFocus ? "#3b82f6" : "#243045"

                                    TextInput {
                                        id: newServerNameInput
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: "#e2e8f0"
                                        font.pixelSize: 12
                                        clip: true
                                        Text {
                                            anchors.fill: parent
                                            verticalAlignment: Text.AlignVCenter
                                            text: qsTr("نام سرور (مثلاً شریف)")
                                            color: "#64748b"
                                            font.pixelSize: 11
                                            visible: !newServerNameInput.text && !newServerNameInput.activeFocus
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 34
                                    LayoutMirroring.enabled: false
                                    LayoutMirroring.childrenInherit: false
                                    radius: 8
                                    color: "#0b0e14"
                                    border.width: 1
                                    border.color: newServerUrlInput.activeFocus ? "#3b82f6" : "#243045"

                                    TextInput {
                                        id: newServerUrlInput
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: "#e2e8f0"
                                        font.family: "monospace"
                                        font.pixelSize: 12
                                        clip: true
                                        onAccepted: {
                                            if (root.webSession.addServerProfile(newServerNameInput.text, newServerUrlInput.text)) {
                                                serverUrlInput.text = root.webSession.serverBaseUrl
                                                newServerNameInput.text = ""
                                                newServerUrlInput.text = ""
                                                root.showFeedback(qsTr("سرور جدید به فهرست اضافه و فعال شد."), false)
                                            } else {
                                                root.showFeedback(qsTr("آدرس سرور جدید معتبر نیست."), true)
                                            }
                                        }
                                        Text {
                                            anchors.fill: parent
                                            verticalAlignment: Text.AlignVCenter
                                            text: "https://connect.example.edu"
                                            color: "#64748b"
                                            font.family: "monospace"
                                            font.pixelSize: 11
                                            visible: !newServerUrlInput.text && !newServerUrlInput.activeFocus
                                        }
                                    }
                                }

                                AppButton {
                                    compact: true
                                    primary: true
                                    text: qsTr("افزودن")
                                    onClicked: {
                                        if (root.webSession.addServerProfile(newServerNameInput.text, newServerUrlInput.text)) {
                                            serverUrlInput.text = root.webSession.serverBaseUrl
                                            newServerNameInput.text = ""
                                            newServerUrlInput.text = ""
                                            root.showFeedback(qsTr("سرور جدید به فهرست اضافه و فعال شد."), false)
                                        } else {
                                            root.showFeedback(qsTr("آدرس سرور جدید معتبر نیست."), true)
                                        }
                                    }
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                text: qsTr("پوشهٔ ذخیرهٔ فایل‌های ZIP و PDF دانلودشده:")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 34
                                    LayoutMirroring.enabled: false
                                    LayoutMirroring.childrenInherit: false
                                    radius: 8
                                    color: "#0b0e14"
                                    border.width: 1
                                    border.color: "#1e293b"

                                    Label {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        verticalAlignment: Text.AlignVCenter
                                        text: root.webSession.downloadsDir
                                        color: "#94a3b8"
                                        font.family: "monospace"
                                        font.pixelSize: 11
                                        elide: Text.ElideMiddle
                                    }
                                }

                                AppButton {
                                    compact: true
                                    text: qsTr("تغییر پوشه")
                                    onClicked: downloadsFolderDialog.open()
                                }

                                AppButton {
                                    compact: true
                                    text: qsTr("پیش‌فرض")
                                    onClicked: {
                                        root.webSession.resetDownloadsDir()
                                        root.showFeedback(qsTr("پوشهٔ دانلود به مسیر پیش‌فرض بازگردانده شد."), false)
                                    }
                                }
                            }
                        }
                    }

                    // 3. Live Class Recording
                    SectionCard {
                        heading: qsTr("کلاس آنلاین و ضبط خودکار")

                        ToggleRow {
                            title: qsTr("ضبط خودکار کلاس‌های آنلاین (نمای نیتیو)")
                            subtitle: qsTr("جلسات زنده به‌صورت مستقیم و بدون رمزگذاری مجدد در قالب بستهٔ آفلاین ‎.zip (با پشتیبانی از حذف نویز و چت) در پوشهٔ دانلودهای کتابخانه ذخیره می‌شوند.")
                            checked: root.appSettings.autoRecordLiveSessions
                            onToggled: (v) => root.appSettings.autoRecordLiveSessions = v
                        }
                    }

                    // 4. Privacy & Storage
                    SectionCard {
                        heading: qsTr("حریم خصوصی و حافظهٔ برنامه")

                        ToggleRow {
                            title: qsTr("پرسش خودکار هنگام نبود فایل PDF در زیپ")
                            subtitle: qsTr("برنامه هیچ‌گاه بدون اجازهٔ شما پوشه‌های سیستم را جست‌وجو نمی‌کند")
                            checked: root.appSettings.promptMissingPdf
                            onToggled: (v) => root.appSettings.promptMissingPdf = v
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("مسیرهای به‌خاطرسپرده‌شدهٔ PDF: %1 مورد").arg(root.appSettings.rememberedPdfCount)
                                color: "#cbd5e1"
                                font.pixelSize: 12
                            }

                            AppButton {
                                compact: true
                                enabled: root.appSettings.rememberedPdfCount > 0
                                text: qsTr("پاک کردن مسیرهای PDF")
                                onClicked: {
                                    root.appSettings.clearRememberedPdfs()
                                    root.showFeedback(qsTr("مسیرهای ذخیره‌شدهٔ فایل‌های PDF پاک شدند."), false)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                Layout.fillWidth: true
                                text: root.webSession.cookieCount > 0
                                      ? qsTr("نشست‌های وب: %1 کوکی کل (%2 کوکی روی %3)")
                                            .arg(root.webSession.cookieCount)
                                            .arg(root.webSession.activeHostCookieCount)
                                            .arg(root.webSession.activeHost)
                                      : qsTr("هیچ نشست فعالی در تب کلاس آنلاین ذخیره نشده است")
                                color: "#cbd5e1"
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }

                            AppButton {
                                compact: true
                                enabled: root.webSession.activeHostCookieCount > 0
                                text: qsTr("پاک کردن همین سرور")
                                onClicked: {
                                    root.webSession.clearCookiesForHost(root.webSession.activeHost)
                                    root.showFeedback(qsTr("کوکی‌های سرور %1 پاک شدند.").arg(root.webSession.activeHost), false)
                                }
                            }

                            AppButton {
                                compact: true
                                enabled: root.webSession.cookieCount > 0
                                text: qsTr("پاک کردن همه")
                                onClicked: {
                                    root.webSession.clearSessionCookies()
                                    root.showFeedback(qsTr("کوکی‌های تمام سرورها پاک شدند."), false)
                                }
                            }
                        }
                    }

                    // 4. OS Protocol Handler (connectpro:// & adobeconnect://)
                    SectionCard {
                        heading: qsTr("پروتکل لینک‌های کلاس (connectpro://)")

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
                                      ? qsTr("ثبت مجدد پروتکل")
                                      : qsTr("ثبت به‌عنوان برنامهٔ پیش‌فرض connectpro://")
                                onClicked: {
                                    if (protocolRegistrar.registerHandler()) {
                                        root.showFeedback(qsTr("پروتکل‌های connectpro:// و adobeconnect:// با موفقیت ثبت شدند."), false)
                                    } else {
                                        root.showFeedback(protocolRegistrar.lastError !== "" ? protocolRegistrar.lastError : qsTr("ثبت پروتکل ناموفق بود."), true)
                                    }
                                }
                            }

                            AppButton {
                                compact: true
                                enabled: protocolRegistrar.supported && protocolRegistrar.registered
                                text: qsTr("لغو ثبت")
                                onClicked: {
                                    if (protocolRegistrar.unregisterHandler()) {
                                        root.showFeedback(qsTr("ثبت پروتکل connectpro:// لغو شد."), false)
                                    } else {
                                        root.showFeedback(qsTr("لغو ثبت پروتکل کامل انجام نشد."), true)
                                    }
                                }
                            }
                        }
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
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 16
                    color: "#131926"
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 1
                    color: "#1e2636"
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20

                    AppButton {
                        compact: true
                        text: qsTr("بازگردانی به پیش‌فرض")
                        onClicked: {
                            root.appSettings.resetToDefaults()
                            root.showFeedback(qsTr("تنظیمات پخش‌کننده به حالت پیش‌فرض بازگشتند."), false)
                        }
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        primary: true
                        compact: true
                        text: qsTr("تأیید و بستن")
                        onClicked: root.closed()
                    }
                }
            }
        }
    }

    Component.onCompleted: {
        root.appSettings.refreshRememberedPdfCount()
        protocolRegistrar.refreshStatus()
    }
}
