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

                delegate: AppButton {
                    id: speedBtn
                    required property double modelData
                    compact: true
                    active: Math.abs(root.appSettings.defaultPlaybackSpeed - speedBtn.modelData) < 0.05
                    text: speedBtn.modelData + "x"
                    onClicked: {
                        root.appSettings.defaultPlaybackSpeed = speedBtn.modelData
                        root.feedbackRequested(qsTr("سرعت پخش پیش‌فرض روی %1x تنظیم شد.").arg(speedBtn.modelData), false)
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

                delegate: AppButton {
                    id: seekBtn
                    required property int modelData
                    compact: true
                    active: root.appSettings.seekStepSeconds === seekBtn.modelData
                    text: qsTr("%1 ثانیه").arg(seekBtn.modelData)
                    onClicked: {
                        root.appSettings.seekStepSeconds = seekBtn.modelData
                        root.feedbackRequested(qsTr("گام پرش روی %1 ثانیه تنظیم شد.").arg(seekBtn.modelData), false)
                    }
                }
            }
        }

        SettingsToggleRow {
            title: qsTr("نمایش پنل کتابخانهٔ دروس")
            subtitle: qsTr("کلید میانبر K در تب پخش‌کننده نیز این پنل را باز و بسته می‌کند")
            checked: root.appSettings.libraryPanelVisible
            onToggled: (v) => root.appSettings.libraryPanelVisible = v
        }

        SettingsToggleRow {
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

                delegate: AppButton {
                    id: voiceBtn
                    required property var modelData
                    compact: true
                    active: root.appSettings.defaultVoiceEnhanceMode === voiceBtn.modelData.mode
                    text: voiceBtn.modelData.label
                    onClicked: {
                        root.appSettings.defaultVoiceEnhanceMode = voiceBtn.modelData.mode
                        root.feedbackRequested(qsTr("حالت پیش‌فرض صدای استاد روی «%1» تنظیم شد.").arg(voiceBtn.modelData.label), false)
                    }
                }
            }
        }

        SettingsToggleRow {
            title: qsTr("پیروی خودکار از زوم و اسکرول استاد روی PDF")
            subtitle: qsTr("نمایش دقیق همان بخشی از صفحه که استاد زوم کرده است")
            checked: root.appSettings.defaultFollowPdfZoom
            onToggled: (v) => root.appSettings.defaultFollowPdfZoom = v
        }

        SettingsToggleRow {
            title: qsTr("تم تیره برای تخته (تخته سیاه)")
            subtitle: qsTr("رنگ خطوط وایت‌برد به‌طور خودکار برای پس‌زمینهٔ تیره تنظیم می‌شود")
            checked: root.appSettings.defaultDarkBoard
            onToggled: (v) => root.appSettings.defaultDarkBoard = v
        }
    }

    // 2. Optional Studio Neural Engine (DeepFilterNet3)
    SettingsSectionCard {
        visible: Boolean(root.deepFilterManager)
        heading: qsTr("موتور استودیویی پیشرفته (DeepFilterNet3)")

        Label {
            Layout.fillWidth: true
            visible: Boolean(root.deepFilterManager) && !root.deepFilterManager.supported
            text: qsTr("نسخهٔ آمادهٔ DeepFilterNet3 در حال حاضر فقط برای لینوکس و ویندوز x86_64 پشتیبانی می‌شود. حالت «استودیو» همچنان با مدل عصبی داخلی کار می‌کند.")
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
                             && Boolean(root.deepFilterManager && root.deepFilterManager.installed)
                    text: qsTr("حذف موتور")
                    onClicked: {
                        root.deepFilterManager.uninstall()
                        root.feedbackRequested(qsTr("موتور DeepFilterNet3 حذف شد."), false)
                    }
                }

                AppButton {
                    compact: true
                    visible: Boolean(root.deepFilterManager && root.deepFilterManager.downloading)
                    text: qsTr("لغو")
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
                title: qsTr("استفاده از DeepFilterNet3 در حالت «استودیو»")
                subtitle: qsTr("در صورت غیرفعال بودن، حالت «استودیو» از مدل عصبی سبک داخلی استفاده می‌کند")
                checked: root.appSettings.deepFilterEnabled
                onToggled: (v) => root.appSettings.deepFilterEnabled = v
            }
        }
    }
}
