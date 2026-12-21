import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root

    signal languageSelected(string lang)

    color: "#cc05080f"
    focus: true

    Keys.onEscapePressed: (event) => {
        event.accepted = true
    }

    component LanguageCard: Rectangle {
        id: card

        property string titleText: ""
        property string subtitleText: ""
        signal activated()

        Layout.fillWidth: true
        Layout.preferredWidth: 1
        implicitHeight: Math.max(108, cardInner.implicitHeight + 32)
        radius: 12
        color: cardMouse.pressed
               ? "#1d2940"
               : ((cardMouse.containsMouse || card.activeFocus) ? "#182235" : "#0d121c")
        border.width: card.activeFocus ? 2 : 1
        border.color: card.activeFocus
                      ? "#60a5fa"
                      : (cardMouse.containsMouse ? "#3b82f6" : "#283244")

        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: card.titleText + " " + card.subtitleText

        Keys.onReturnPressed: (event) => {
            event.accepted = true
            card.activated()
        }
        Keys.onEnterPressed: (event) => {
            event.accepted = true
            card.activated()
        }
        Keys.onSpacePressed: (event) => {
            event.accepted = true
            card.activated()
        }

        ColumnLayout {
            id: cardInner
            anchors.centerIn: parent
            width: Math.max(0, parent.width - 24)
            spacing: 6

            Label {
                Layout.fillWidth: true
                text: card.titleText
                color: "#f8fafc"
                font.pixelSize: 18
                font.bold: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                text: card.subtitleText
                color: "#94a3b8"
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
            }
        }

        MouseArea {
            id: cardMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                card.forceActiveFocus()
                card.activated()
            }
        }
    }

    // Absorb backdrop clicks; Escape and outside clicks are intentionally ignored until a language is chosen
    MouseArea {
        anchors.fill: parent
    }

    Rectangle {
        id: modalCard
        anchors.centerIn: parent
        width: Math.max(0, Math.min(parent.width - 48, 480))
        height: Math.max(0, Math.min(parent.height - 48, cardCol.implicitHeight + 48))
        radius: 16
        color: "#111622"
        border.width: 1
        border.color: "#2563eb"

        // Prevent clicks inside card from propagating to backdrop
        MouseArea {
            anchors.fill: parent
        }

        Flickable {
            id: scrollArea
            anchors.fill: parent
            anchors.margins: Math.min(24, Math.floor(Math.min(modalCard.width, modalCard.height) / 2))
            clip: true
            contentWidth: width
            contentHeight: cardCol.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: cardCol
                width: scrollArea.width
                spacing: 18

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Label {
                        Layout.fillWidth: true
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: false
                        text: "Choose Language"
                        color: "#f8fafc"
                        font.pixelSize: 20
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }

                    Label {
                        Layout.fillWidth: true
                        LayoutMirroring.enabled: true
                        LayoutMirroring.childrenInherit: true
                        text: "زبان برنامه را انتخاب کنید"
                        color: "#93c5fd"
                        font.pixelSize: 18
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    spacing: 14

                    LanguageCard {
                        id: englishCard
                        objectName: "languageCard_en"
                        titleText: "English"
                        subtitleText: "Left-to-Right (LTR)"
                        KeyNavigation.left: persianCard
                        KeyNavigation.right: persianCard
                        KeyNavigation.tab: persianCard
                        KeyNavigation.backtab: persianCard
                        onActivated: root.languageSelected("en")
                    }

                    LanguageCard {
                        id: persianCard
                        objectName: "languageCard_fa"
                        titleText: "فارسی"
                        subtitleText: "\u2067راست‌به‌چپ (\u2066RTL\u2069)\u2069"
                        KeyNavigation.left: englishCard
                        KeyNavigation.right: englishCard
                        KeyNavigation.tab: englishCard
                        KeyNavigation.backtab: englishCard
                        onActivated: root.languageSelected("fa")
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("You can change this later in Settings.")
                    color: "#94a3b8"
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    Component.onCompleted: englishCard.forceActiveFocus()
}
