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
        heading: qsTr("کلاس آنلاین و ضبط خودکار")

        SettingsToggleRow {
            title: qsTr("ضبط خودکار کلاس‌های آنلاین (نمای نیتیو)")
            subtitle: qsTr("جلسات زنده به‌صورت مستقیم و بدون رمزگذاری مجدد در قالب بستهٔ آفلاین ‎.zip (با پشتیبانی از حذف نویز و چت) در پوشهٔ دانلودهای کتابخانه ذخیره می‌شوند.")
            checked: root.appSettings.autoRecordLiveSessions
            onToggled: (v) => root.appSettings.autoRecordLiveSessions = v
        }
    }

    // Privacy & Storage
    SettingsSectionCard {
        heading: qsTr("حریم خصوصی و حافظهٔ برنامه")

        SettingsToggleRow {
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
                    root.feedbackRequested(qsTr("مسیرهای ذخیره‌شدهٔ فایل‌های PDF پاک شدند."), false)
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
                    root.feedbackRequested(qsTr("کوکی‌های سرور %1 پاک شدند.").arg(root.webSession.activeHost), false)
                }
            }

            AppButton {
                compact: true
                enabled: root.webSession.cookieCount > 0
                text: qsTr("پاک کردن همه")
                onClicked: {
                    root.webSession.clearSessionCookies()
                    root.feedbackRequested(qsTr("کوکی‌های تمام سرورها پاک شدند."), false)
                }
            }
        }
    }

    // OS Protocol Handler (connectpro:// & adobeconnect://)
    SettingsSectionCard {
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
                        root.feedbackRequested(qsTr("پروتکل‌های connectpro:// و adobeconnect:// با موفقیت ثبت شدند."), false)
                    } else {
                        root.feedbackRequested(protocolRegistrar.lastError !== "" ? protocolRegistrar.lastError : qsTr("ثبت پروتکل ناموفق بود."), true)
                    }
                }
            }

            AppButton {
                compact: true
                enabled: protocolRegistrar.supported && protocolRegistrar.registered
                text: qsTr("لغو ثبت")
                onClicked: {
                    if (protocolRegistrar.unregisterHandler()) {
                        root.feedbackRequested(qsTr("ثبت پروتکل connectpro:// لغو شد."), false)
                    } else {
                        root.feedbackRequested(qsTr("لغو ثبت پروتکل کامل انجام نشد."), true)
                    }
                }
            }
        }
    }
}
