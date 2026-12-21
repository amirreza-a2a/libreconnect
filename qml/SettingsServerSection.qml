import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreConnect

ColumnLayout {
    id: root

    required property WebSessionManager webSession

    signal feedbackRequested(string message, bool isError)

    function commitServerUrl() {
        if (root.webSession.saveServerBaseUrl(serverUrlInput.text)) {
            serverUrlInput.text = root.webSession.serverBaseUrl
            root.feedbackRequested(qsTr("آدرس سرور ذخیره شد: %1").arg(root.webSession.serverBaseUrl), false)
        } else {
            root.feedbackRequested(qsTr("آدرس واردشده معتبر نیست (مثلاً https://connect.example.edu)."), true)
        }
        serverUrlInput.focus = false
    }

    function addNewServer() {
        if (root.webSession.addServerProfile(newServerNameInput.text, newServerUrlInput.text)) {
            serverUrlInput.text = root.webSession.serverBaseUrl
            newServerNameInput.text = ""
            newServerUrlInput.text = ""
            root.feedbackRequested(qsTr("سرور جدید به فهرست اضافه و فعال شد."), false)
        } else {
            root.feedbackRequested(qsTr("آدرس سرور جدید معتبر نیست."), true)
        }
    }

    Layout.fillWidth: true
    spacing: 14

    FolderDialog {
        id: downloadsFolderDialog
        title: qsTr("انتخاب پوشهٔ ذخیرهٔ فایل‌های دانلودی")
        onAccepted: {
            root.webSession.downloadsDir = selectedFolder
            root.feedbackRequested(qsTr("پوشهٔ دانلودها به‌روزرسانی شد."), false)
        }
    }

    SettingsSectionCard {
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
                        anchors {
                            fill: parent
                            leftMargin: 10
                            rightMargin: 10
                        }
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
                Layout.topMargin: 6
                text: qsTr("سرورهای ذخیره‌شده (پشتیبانی از هر سرور Adobe Connect):")
                color: "#cbd5e1"
                font.pixelSize: 12
            }

            Repeater {
                model: root.webSession.serverProfiles

                delegate: Rectangle {
                    id: profileDelegate
                    required property var modelData
                    required property int index

                    Layout.fillWidth: true
                    implicitHeight: 38
                    radius: 8
                    color: profileDelegate.modelData.url === root.webSession.serverBaseUrl ? "#16243d" : "#0b0e14"
                    border.width: 1
                    border.color: profileDelegate.modelData.url === root.webSession.serverBaseUrl ? "#3b82f6" : "#1e293b"

                    RowLayout {
                        anchors {
                            fill: parent
                            leftMargin: 10
                            rightMargin: 8
                        }
                        spacing: 8

                        Label {
                            Layout.preferredWidth: 150
                            text: profileDelegate.modelData.name
                            color: "#f1f5f9"
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: profileDelegate.modelData.url
                            color: "#94a3b8"
                            font.family: "monospace"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }

                        AppButton {
                            compact: true
                            text: profileDelegate.modelData.url === root.webSession.serverBaseUrl ? qsTr("فعال") : qsTr("انتخاب")
                            enabled: profileDelegate.modelData.url !== root.webSession.serverBaseUrl
                            onClicked: {
                                if (root.webSession.selectServerProfile(profileDelegate.index)) {
                                    serverUrlInput.text = root.webSession.serverBaseUrl
                                    root.feedbackRequested(qsTr("سرور فعال به %1 تغییر کرد.").arg(profileDelegate.modelData.name), false)
                                } else {
                                    root.feedbackRequested(qsTr("نشانی «%1» پورتال عمومی است و به‌عنوان سرور PDF جایگزین نمی‌شود.").arg(profileDelegate.modelData.url), true)
                                }
                            }
                        }

                        AppButton {
                            compact: true
                            text: qsTr("حذف")
                            onClicked: {
                                root.webSession.removeServerProfile(profileDelegate.index)
                                root.feedbackRequested(qsTr("سرور از فهرست حذف شد."), false)
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8

                Rectangle {
                    Layout.preferredWidth: 150
                    Layout.preferredHeight: 34
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: newServerNameInput.activeFocus ? "#3b82f6" : "#243045"

                    TextInput {
                        id: newServerNameInput
                        anchors {
                            fill: parent
                            leftMargin: 10
                            rightMargin: 10
                        }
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
                        anchors {
                            fill: parent
                            leftMargin: 10
                            rightMargin: 10
                        }
                        verticalAlignment: TextInput.AlignVCenter
                        color: "#e2e8f0"
                        font.family: "monospace"
                        font.pixelSize: 12
                        clip: true
                        onAccepted: root.addNewServer()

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
                    onClicked: root.addNewServer()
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
                        anchors {
                            fill: parent
                            leftMargin: 10
                            rightMargin: 10
                        }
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
                        root.feedbackRequested(qsTr("پوشهٔ دانلود به مسیر پیش‌فرض بازگردانده شد."), false)
                    }
                }
            }
        }
    }
}
