import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

Rectangle {
    id: root

    required property VideoExporter exporter
    required property TimelineEngine timelineEngine
    required property AppSettings appSettings
    property var deepFilterManager: null
    required property WebSessionManager webSession

    signal closed()

    property string selectedPreset: "telegram" // "telegram" | "hd" | "audio"
    property int optVoiceEnhanceMode: appSettings.defaultVoiceEnhanceMode
    property bool optIncludeChat: timelineEngine.chatModel.totalCount > 0
    property bool optDarkBoard: appSettings.defaultDarkBoard
    property bool optFollowPdfZoom: appSettings.defaultFollowPdfZoom
    property string customOutputPath: ""

    readonly property bool isAudioPreset: root.selectedPreset === "audio"
    readonly property string effectiveOutputPath: {
        if ((root.exporter.exporting || root.exporter.completed) && root.exporter.outputFilePath !== "") {
            return root.exporter.outputFilePath
        }
        if (root.customOutputPath !== "") {
            return root.customOutputPath
        }
        return root.exporter.suggestOutputPath(root.timelineEngine, root.webSession.downloadsDir, root.selectedPreset)
    }

    function selectPreset(pid) {
        if (root.exporter.exporting) {
            return
        }
        root.selectedPreset = pid
        if (root.customOutputPath !== "") {
            const wantExt = (pid === "audio") ? ".m4a" : ".mp4"
            root.customOutputPath = root.customOutputPath.replace(/\.(mp4|m4a)$/i, "") + wantExt
        }
    }

    function formatDuration(sec) {
        const total = Math.max(0, Math.floor(sec))
        const h = Math.floor(total / 3600)
        const m = Math.floor((total % 3600) / 60)
        const s = total % 60
        const pad = (n) => n < 10 ? "0" + n : "" + n
        return h > 0 ? (pad(h) + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
    }

    color: "#cc05080f"

    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (!root.exporter.exporting) {
                root.closed()
            }
        }
    }

    FileDialog {
        id: saveFileDialog
        fileMode: FileDialog.SaveFile
        title: qsTr("انتخاب مسیر ذخیرهٔ فایل خروجی")
        nameFilters: root.isAudioPreset
                     ? [qsTr("فایل صوتی M4A (*.m4a)")]
                     : [qsTr("ویدیو MP4 (*.mp4)")]
        onAccepted: {
            const local = root.exporter.urlToLocalPath(String(selectedFile || ""))
            if (local !== "") {
                root.customOutputPath = local
            }
        }
    }

    component OptionToggle: RowLayout {
        id: tog
        property string title: ""
        property string subtitle: ""
        property bool checked: false
        property bool controlEnabled: true
        signal toggled(bool newValue)

        Layout.fillWidth: true
        spacing: 10
        opacity: controlEnabled ? 1.0 : 0.55

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                Layout.fillWidth: true
                text: tog.title
                color: "#f1f5f9"
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                visible: tog.subtitle !== ""
                text: tog.subtitle
                color: "#94a3b8"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }

        Rectangle {
            Layout.preferredWidth: 42
            Layout.preferredHeight: 22
            radius: 11
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: false
            color: tog.checked ? "#2563eb" : "#1e293b"
            border.width: 1
            border.color: tog.checked ? "#3b82f6" : "#334155"

            Rectangle {
                width: 16
                height: 16
                radius: 8
                y: 3
                x: tog.checked ? 23 : 3
                color: "#ffffff"
                Behavior on x { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
            }

            MouseArea {
                anchors.fill: parent
                enabled: tog.controlEnabled
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: tog.toggled(!tog.checked)
            }
        }
    }

    component PresetCard: Rectangle {
        id: pcard
        property string presetId: ""
        property string title: ""
        property string badge: ""
        property string desc: ""
        readonly property bool isSelected: root.selectedPreset === presetId

        Layout.fillWidth: true
        implicitHeight: pcol.implicitHeight + 20
        radius: 10
        color: isSelected ? "#172554" : (pArea.containsMouse ? "#151c2b" : "#0d121c")
        border.width: isSelected ? 1.5 : 1
        border.color: isSelected ? "#3b82f6" : "#1e293b"
        opacity: root.exporter.exporting && !isSelected ? 0.5 : 1.0

        MouseArea {
            id: pArea
            anchors.fill: parent
            hoverEnabled: true
            enabled: !root.exporter.exporting
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.selectPreset(pcard.presetId)
        }

        ColumnLayout {
            id: pcol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 10
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    text: pcard.title
                    color: pcard.isSelected ? "#ffffff" : "#e2e8f0"
                    font.pixelSize: 12
                    font.bold: true
                    elide: Text.ElideRight
                }

                Rectangle {
                    radius: 4
                    color: pcard.isSelected ? "#2563eb" : "#1e293b"
                    implicitWidth: bLbl.implicitWidth + 10
                    implicitHeight: 18

                    Label {
                        id: bLbl
                        anchors.centerIn: parent
                        text: pcard.badge
                        color: pcard.isSelected ? "#ffffff" : "#93c5fd"
                        font.pixelSize: 10
                        font.family: "monospace"
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                text: pcard.desc
                color: pcard.isSelected ? "#bfdbfe" : "#94a3b8"
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }
    }

    Rectangle {
        id: modalCard
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 620)
        height: Math.min(parent.height - 40, 670)
        radius: 16
        color: "#111622"
        border.width: 1
        border.color: "#2563eb"

        MouseArea {
            anchors.fill: parent
            onClicked: {}
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 62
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
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 10

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            text: qsTr("خروجی ویدیو و صدا برای اشتراک‌گذاری")
                            font.pixelSize: 15
                            font.bold: true
                            color: "#f8fafc"
                        }

                        Label {
                            Layout.fillWidth: true
                            text: root.timelineEngine.loaded
                                  ? qsTr("%1  •  مدت: \u2066%2\u2069  •  %3")
                                        .arg(root.timelineEngine.archiveName)
                                        .arg(root.formatDuration(root.timelineEngine.totalDuration))
                                        .arg(root.timelineEngine.hasScreenshare
                                             ? qsTr("اسکرین‌شیر (رندر فوق‌سریع FFmpeg)")
                                             : (root.timelineEngine.whiteboardEngine.hasContent
                                                ? qsTr("وایت‌برد / PDF (رندر هیبریدی)")
                                                : qsTr("کلاس صوتی")))
                                  : qsTr("ابتدا یک کلاس ضبط‌شده را باز کنید")
                            color: "#93c5fd"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }

                    AppButton {
                        compact: true
                        text: root.exporter.exporting ? qsTr("مخفی کردن") : qsTr("بستن")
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

            // Scrollable Body
            Flickable {
                id: scrollBody
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: bodyCol.implicitHeight + 32
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: bodyCol
                    x: 16
                    y: 16
                    width: scrollBody.width - 32
                    spacing: 12

                    // Missing FFmpeg warning
                    Rectangle {
                        Layout.fillWidth: true
                        visible: !root.exporter.ffmpegAvailable
                        implicitHeight: ffWarn.implicitHeight + 16
                        radius: 8
                        color: "#2a1215"
                        border.width: 1
                        border.color: "#7f1d1d"

                        Label {
                            id: ffWarn
                            anchors.fill: parent
                            anchors.margins: 8
                            text: qsTr("ابزار FFmpeg روی سیستم یافت نشد. برای فعال‌سازی خروجی ویدیو در اوبونتو دستور sudo apt install ffmpeg را اجرا کنید.")
                            color: "#fca5a5"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }

                    // Error banner
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.exporter.errorMessage !== ""
                        implicitHeight: errLbl.implicitHeight + 16
                        radius: 8
                        color: "#2a1215"
                        border.width: 1
                        border.color: "#7f1d1d"

                        Label {
                            id: errLbl
                            anchors.fill: parent
                            anchors.margins: 8
                            text: root.exporter.errorMessage
                            color: "#fca5a5"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }

                    // Presets section
                    Label {
                        text: qsTr("انتخاب فرمت و کیفیت خروجی:")
                        color: "#cbd5e1"
                        font.pixelSize: 12
                        font.bold: true
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        PresetCard {
                            presetId: "telegram"
                            title: qsTr("بهینه برای تلگرام و اشتراک‌گذاری (پیشنهادی)")
                            badge: "720p MP4"
                            desc: qsTr("حجم کم (~۳۵ تا ۵۵ مگابایت برای ۹۰ دقیقه)، متن خوانا و پخش آنی در تلگرام، گوشی و مرورگر")
                        }

                        PresetCard {
                            presetId: "hd"
                            title: qsTr("کیفیت بالا برای آرشیو و مانیتور بزرگ")
                            badge: "1080p MP4"
                            desc: qsTr("وضوح کامل Full HD با صدای استریو ۹۶ کیلوبیت؛ مناسب برای اسلایدها و نمودارهای ریز")
                        }

                        PresetCard {
                            presetId: "audio"
                            title: qsTr("فقط صدا (پادکست کلاس)")
                            badge: "M4A"
                            desc: qsTr("تبدیل فوق‌سریع زیر ۵ ثانیه؛ میکس کامل همهٔ ترک‌های صوتی برای گوش دادن در مسیر")
                        }
                    }

                    // Options card
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: optCol.implicitHeight + 24
                        radius: 10
                        color: "#0d121c"
                        border.width: 1
                        border.color: "#1e293b"

                        ColumnLayout {
                            id: optCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 10

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("پردازش و تقویت صدای استاد در خروجی")
                                            color: "#f1f5f9"
                                            font.pixelSize: 12
                                            wrapMode: Text.Wrap
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: root.optVoiceEnhanceMode === 2
                                                  ? ((root.deepFilterManager && root.deepFilterManager.installed && root.appSettings.deepFilterEnabled)
                                                     ? qsTr("حذف نویز استودیویی DeepFilterNet3 + اکولایزر + تراز پخش (-16 LUFS)")
                                                     : qsTr("حذف نویز عصبی + اکولایزر وضوح + تراز پخش استاندارد (-16 LUFS)"))
                                                  : (root.optVoiceEnhanceMode === 1
                                                     ? qsTr("حذف همهمهٔ بم + اکولایزر وضوح + تراز پخش استاندارد (-16 LUFS)")
                                                     : qsTr("خروج صدای خام کلاس بدون فیلتر یا تغییر تراز صدا"))
                                            color: "#94a3b8"
                                            font.pixelSize: 11
                                            wrapMode: Text.Wrap
                                        }
                                    }

                                    RowLayout {
                                        spacing: 4
                                        enabled: !root.exporter.exporting

                                        Repeater {
                                            model: [
                                                { mode: 0, label: qsTr("خاموش") },
                                                { mode: 1, label: qsTr("شفاف") },
                                                { mode: 2, label: qsTr("استودیو") }
                                            ]

                                            AppButton {
                                                required property var modelData
                                                compact: true
                                                active: root.optVoiceEnhanceMode === modelData.mode
                                                text: modelData.label
                                                onClicked: root.optVoiceEnhanceMode = modelData.mode
                                            }
                                        }
                                    }
                                }
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && root.timelineEngine.chatModel.totalCount > 0
                                title: qsTr("افزودن چت کلاس به‌عنوان زیرنویس نرم (%1 پیام)").arg(root.timelineEngine.chatModel.totalCount)
                                subtitle: qsTr("مخاطب می‌تواند چت کلاس را در تلگرام یا VLC روشن یا خاموش کند")
                                checked: root.optIncludeChat
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => root.optIncludeChat = v
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && !root.timelineEngine.hasScreenshare && root.timelineEngine.whiteboardEngine.hasContent
                                title: qsTr("پیروی از زوم و اسکرول استاد روی PDF")
                                subtitle: qsTr("نمایش دقیق همان بخشی از جزوه که استاد روی آن زوم کرده است")
                                checked: root.optFollowPdfZoom
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => root.optFollowPdfZoom = v
                            }

                            OptionToggle {
                                visible: !root.isAudioPreset && !root.timelineEngine.hasScreenshare && root.timelineEngine.whiteboardEngine.hasContent
                                title: qsTr("تم تیره برای وایت‌برد (تخته سیاه)")
                                subtitle: qsTr("مناسب برای تماشا در نور کم؛ خطوط تخته به‌طور خودکار خوانا می‌شوند")
                                checked: root.optDarkBoard
                                controlEnabled: !root.exporter.exporting
                                onToggled: (v) => root.optDarkBoard = v
                            }
                        }
                    }

                    // Output file path
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Label {
                            text: qsTr("مسیر ذخیرهٔ فایل خروجی:")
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
                                    text: root.effectiveOutputPath
                                    color: "#94a3b8"
                                    font.family: "monospace"
                                    font.pixelSize: 11
                                    elide: Text.ElideMiddle
                                }
                            }

                            AppButton {
                                compact: true
                                enabled: !root.exporter.exporting
                                text: qsTr("تغییر مسیر")
                                onClicked: saveFileDialog.open()
                            }
                        }
                    }

                    // Live Progress Card
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.exporter.exporting
                        implicitHeight: progCol.implicitHeight + 24
                        radius: 10
                        color: "#0f172a"
                        border.width: 1
                        border.color: "#2563eb"

                        ColumnLayout {
                            id: progCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 8

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Label {
                                    Layout.fillWidth: true
                                    text: root.exporter.stageText
                                    color: "#f8fafc"
                                    font.pixelSize: 12
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    visible: root.exporter.speedText !== ""
                                    text: qsTr("سرعت: %1").arg(root.exporter.speedText)
                                    color: "#60a5fa"
                                    font.pixelSize: 11
                                }

                                Label {
                                    visible: root.exporter.etaText !== ""
                                    text: qsTr("باقی‌مانده: %1").arg(root.exporter.etaText)
                                    color: "#94a3b8"
                                    font.pixelSize: 11
                                }

                                Label {
                                    text: "\u2066" + Math.round(root.exporter.progress * 100) + "%\u2069"
                                    color: "#93c5fd"
                                    font.family: "monospace"
                                    font.pixelSize: 12
                                    font.bold: true
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 8
                                radius: 4
                                color: "#1e293b"
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: false

                                Rectangle {
                                    width: parent.width * Math.max(0.02, Math.min(1.0, root.exporter.progress))
                                    height: parent.height
                                    radius: 4
                                    color: "#3b82f6"
                                    Behavior on width { NumberAnimation { duration: 180 } }
                                }
                            }
                        }
                    }

                    // Completion Card
                    Rectangle {
                        Layout.fillWidth: true
                        visible: root.exporter.completed && !root.exporter.exporting
                        implicitHeight: doneCol.implicitHeight + 24
                        radius: 10
                        color: "#052e16"
                        border.width: 1
                        border.color: "#15803d"

                        ColumnLayout {
                            id: doneCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 8

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("فایل خروجی با موفقیت ساخته شد (حجم: %1)").arg(root.exporter.outputSizeText)
                                color: "#86efac"
                                font.pixelSize: 13
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            RowLayout {
                                spacing: 8

                                AppButton {
                                    compact: true
                                    primary: true
                                    text: qsTr("باز کردن پوشهٔ خروجی")
                                    onClicked: root.exporter.openOutputFolder()
                                }

                                AppButton {
                                    compact: true
                                    text: qsTr("پخش فایل خروجی")
                                    onClicked: root.exporter.openOutputFile()
                                }
                            }
                        }
                    }
                }
            }

            // Footer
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
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 10

                    AppButton {
                        visible: root.exporter.exporting
                        compact: true
                        text: qsTr("لغو خروجی")
                        onClicked: root.exporter.cancelExport()
                    }

                    Item { Layout.fillWidth: true }

                    AppButton {
                        primary: true
                        visible: !root.exporter.exporting
                        enabled: root.exporter.ffmpegAvailable && root.timelineEngine.loaded
                        text: root.exporter.completed ? qsTr("خروجی مجدد") : qsTr("شروع خروجی")
                        onClicked: {
                            root.exporter.startExport(
                                root.timelineEngine,
                                root.effectiveOutputPath,
                                root.selectedPreset,
                                root.optVoiceEnhanceMode,
                                root.optIncludeChat,
                                root.optDarkBoard,
                                root.optFollowPdfZoom
                            )
                        }
                    }
                }
            }
        }
    }
}
