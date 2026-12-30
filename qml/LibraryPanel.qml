import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Templates as T
import LibreConnect

Rectangle {
    id: root

    required property LibraryModel libraryModel
    property var transcriptSearchModel: null
    property var batchQueue: null
    property var tinyAsrManager: null
    property var appSettings: null

    readonly property bool searchFocused: searchInput.activeFocus || dialogs.anyOpen
    readonly property bool modalOpen: dialogs.anyOpen
    readonly property bool transcriptSearchAvailable: root.transcriptSearchModel !== null
    readonly property bool batchTranscribeAvailable: root.batchQueue !== null && root.tinyAsrManager !== null

    property bool transcriptSearchMode: false
    property bool multiSelectMode: false
    property var selectedPaths: ({})
    property int selectedCount: 0

    property string bannerText: ""
    property bool bannerIsError: false

    signal openSessionRequested(string filePath)
    signal openSessionAtRequested(string filePath, double startSec)
    signal closeRequested()
    signal feedbackRequested(string message, bool isError)

    readonly property bool isRtl: root.LayoutMirroring.enabled

    color: "#0f141e"
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Course library")

    function focusPrimaryControl() {
        searchInput.forceActiveFocus(Qt.TabFocusReason)
    }

    function localizeDigits(value) {
        const s = String(value)
        if (!root.isRtl) {
            return s
        }
        const map = ["۰", "۱", "۲", "۳", "۴", "۵", "۶", "۷", "۸", "۹"]
        let out = ""
        for (let i = 0; i < s.length; ++i) {
            const code = s.charCodeAt(i)
            out += (code >= 48 && code <= 57) ? map[code - 48] : s.charAt(i)
        }
        return out
    }

    function sortModeLabel(mode) {
        if (mode === LibraryModel.SortName) {
            return qsTr("Name")
        }
        if (mode === LibraryModel.SortUnwatchedFirst) {
            return qsTr("Unwatched")
        }
        return qsTr("Newest")
    }

    function showBanner(msg, isError) {
        root.bannerText = msg
        root.bannerIsError = Boolean(isError)
        bannerTimer.restart()
        root.feedbackRequested(msg, Boolean(isError))
    }

    function popupMenuSafely(menu, anchorItem) {
        if (!anchorItem) {
            menu.open()
            return
        }
        const overlay = root.T.Overlay.overlay
        if (!overlay) {
            menu.popup(anchorItem, 0, anchorItem.height + 4)
            return
        }
        const pt = anchorItem.mapToItem(overlay, 0, anchorItem.height + 4)
        const minX = 8
        const maxX = Math.max(minX, overlay.width - menu.width - 8)
        const preferredX = root.isRtl
                           ? (pt.x + anchorItem.width - menu.width)
                           : pt.x
        const clampedX = Math.max(minX, Math.min(maxX, preferredX))
        const estHeight = Math.max(80, menu.implicitHeight)
        const maxY = Math.max(8, overlay.height - estHeight - 8)
        const clampedY = Math.max(8, Math.min(maxY, pt.y))
        menu.parent = overlay
        menu.x = clampedX
        menu.y = clampedY
        menu.open()
    }

    function openSessionMenu(anchorItem, filePath, title, courseName) {
        sessionContextMenu.targetFilePath = filePath
        sessionContextMenu.targetTitle = title
        sessionContextMenu.targetCourse = courseName
        root.popupMenuSafely(sessionContextMenu, anchorItem)
    }

    function activeAsrModelId() {
        if (root.appSettings && root.appSettings.tinyAsrModel) {
            return root.appSettings.tinyAsrModel
        }
        if (root.tinyAsrManager && root.tinyAsrManager.selectedModel) {
            return root.tinyAsrManager.selectedModel
        }
        return "en-fa"
    }

    function setSearchMode(isTranscriptMode) {
        const next = Boolean(isTranscriptMode) && root.transcriptSearchAvailable
        if (root.transcriptSearchMode === next) {
            return
        }
        root.transcriptSearchMode = next
        if (next) {
            root.multiSelectMode = false
            root.clearSelection()
            const q = searchInput.text
            if (root.transcriptSearchModel) {
                root.transcriptSearchModel.searchQuery = q
                root.transcriptSearchModel.searchNow()
            }
            root.libraryModel.searchQuery = ""
        } else {
            root.libraryModel.searchQuery = searchInput.text
        }
    }

    function isPathSelected(filePath) {
        return Boolean(root.selectedPaths && root.selectedPaths[filePath])
    }

    function toggleSessionSelected(filePath) {
        const next = Object.assign({}, root.selectedPaths)
        if (next[filePath]) {
            delete next[filePath]
        } else {
            next[filePath] = true
        }
        root.selectedPaths = next
        root.selectedCount = Object.keys(next).length
    }

    function selectAllInScope() {
        const paths = root.libraryModel.sessionPathsForCourse(root.libraryModel.selectedCourse)
        const next = {}
        for (let i = 0; i < paths.length; ++i) {
            next[paths[i]] = true
        }
        root.selectedPaths = next
        root.selectedCount = Object.keys(next).length
    }

    function clearSelection() {
        root.selectedPaths = ({})
        root.selectedCount = 0
    }

    function enqueuePathsForTranscription(paths) {
        if (!root.batchQueue) {
            return
        }
        const added = root.batchQueue.enqueueSessions(paths, root.tinyAsrManager, root.activeAsrModelId())
        if (added <= 0) {
            if (root.batchQueue.errorMessage !== "") {
                root.showBanner(root.batchQueue.errorMessage, true)
            }
            return
        }
        root.multiSelectMode = false
        root.clearSelection()
        root.showBanner(qsTr("Queued %1 session(s) for offline transcription").arg(root.localizeDigits(added)), false)
    }

    function enqueueCourseForTranscription(courseName) {
        if (!root.batchQueue) {
            return
        }
        const added = root.batchQueue.enqueueCourse(root.libraryModel, courseName, root.tinyAsrManager, root.activeAsrModelId())
        if (added <= 0) {
            if (root.batchQueue.errorMessage !== "") {
                root.showBanner(root.batchQueue.errorMessage, true)
            }
            return
        }
        root.multiSelectMode = false
        root.clearSelection()
        root.showBanner(qsTr("Queued %1 session(s) for offline transcription").arg(root.localizeDigits(added)), false)
    }

    Timer {
        id: bannerTimer
        interval: 4500
        onTriggered: root.bannerText = ""
    }

    LibraryDialogs {
        id: dialogs
        libraryModel: root.libraryModel
        overlayHost: root
        onOperationFeedback: (msg, isError) => root.showBanner(msg, isError)
    }

    component DarkMenuItem: MenuItem {
        id: menuItemControl
        property bool destructive: false
        width: parent ? parent.width : 200
        implicitWidth: Math.max(150, itemLabel.implicitWidth + leftPadding + rightPadding)
        implicitHeight: 36
        leftPadding: 12
        rightPadding: 12
        hoverEnabled: true

        contentItem: Text {
            id: itemLabel
            width: Math.max(0, menuItemControl.availableWidth)
            text: menuItemControl.text
            font.pixelSize: 12
            color: menuItemControl.destructive
                   ? "#fca5a5"
                   : (menuItemControl.highlighted ? "#ffffff" : "#e2e8f0")
            horizontalAlignment: root.isRtl ? Text.AlignRight : Text.AlignLeft
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: 6
            color: menuItemControl.highlighted
                   ? (menuItemControl.destructive ? "#7f1d1d" : "#1e293b")
                   : "transparent"
        }
    }

    Menu {
        id: sortMenu
        width: 150
        padding: 6
        background: Rectangle {
            radius: 10
            color: "#111622"
            border.width: 1
            border.color: "#283244"
        }

        DarkMenuItem {
            text: (root.libraryModel.sortMode === LibraryModel.SortNewest ? "✓  " : "    ") + qsTr("Newest")
            onTriggered: root.libraryModel.sortMode = LibraryModel.SortNewest
        }
        DarkMenuItem {
            text: (root.libraryModel.sortMode === LibraryModel.SortName ? "✓  " : "    ") + qsTr("Name")
            onTriggered: root.libraryModel.sortMode = LibraryModel.SortName
        }
        DarkMenuItem {
            text: (root.libraryModel.sortMode === LibraryModel.SortUnwatchedFirst ? "✓  " : "    ") + qsTr("Unwatched")
            onTriggered: root.libraryModel.sortMode = LibraryModel.SortUnwatchedFirst
        }
    }

    Menu {
        id: courseContextMenu
        property string targetCourseName: ""
        width: 200
        padding: 6
        background: Rectangle {
            radius: 10
            color: "#111622"
            border.width: 1
            border.color: "#283244"
        }

        DarkMenuItem {
            enabled: root.batchTranscribeAvailable
            opacity: enabled ? 1.0 : 0.45
            text: qsTr("Transcribe Course")
            onTriggered: root.enqueueCourseForTranscription(courseContextMenu.targetCourseName)
        }
        DarkMenuItem {
            text: qsTr("Rename Folder")
            onTriggered: dialogs.openRenameFolder(courseContextMenu.targetCourseName)
        }
        DarkMenuItem {
            destructive: true
            text: qsTr("Delete Folder")
            onTriggered: dialogs.openDeleteFolder(courseContextMenu.targetCourseName)
        }
    }

    Menu {
        id: sessionContextMenu
        property string targetFilePath: ""
        property string targetTitle: ""
        property string targetCourse: ""
        width: 200
        padding: 6
        background: Rectangle {
            radius: 10
            color: "#111622"
            border.width: 1
            border.color: "#283244"
        }

        DarkMenuItem {
            enabled: root.batchTranscribeAvailable
            opacity: enabled ? 1.0 : 0.45
            text: qsTr("Transcribe Session")
            onTriggered: root.enqueuePathsForTranscription([sessionContextMenu.targetFilePath])
        }
        DarkMenuItem {
            enabled: root.batchTranscribeAvailable
            opacity: enabled ? 1.0 : 0.45
            text: qsTr("Select Multiple...")
            onTriggered: {
                root.transcriptSearchMode = false
                root.multiSelectMode = true
                if (!root.isPathSelected(sessionContextMenu.targetFilePath)) {
                    root.toggleSessionSelected(sessionContextMenu.targetFilePath)
                }
            }
        }
        DarkMenuItem {
            text: qsTr("Rename Session")
            onTriggered: dialogs.openRenameSession(sessionContextMenu.targetFilePath, sessionContextMenu.targetTitle)
        }
        DarkMenuItem {
            text: qsTr("Move to Folder...")
            onTriggered: dialogs.openMoveSession(
                             sessionContextMenu.targetFilePath,
                             sessionContextMenu.targetTitle,
                             sessionContextMenu.targetCourse)
        }
        DarkMenuItem {
            text: qsTr("Show in Folder")
            onTriggered: root.libraryModel.revealInFileManager(sessionContextMenu.targetFilePath)
        }
        DarkMenuItem {
            destructive: true
            text: qsTr("Move to Trash")
            onTriggered: dialogs.openTrashSession(sessionContextMenu.targetFilePath, sessionContextMenu.targetTitle)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 50
            color: "#111622"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 4

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Course Library")
                    font.pixelSize: 13
                    font.bold: true
                    color: "#f8fafc"
                    elide: Text.ElideRight
                }

                Rectangle {
                    radius: 10
                    color: "#1e293b"
                    implicitWidth: countBadge.implicitWidth + 12
                    implicitHeight: 20

                    Label {
                        id: countBadge
                        anchors.centerIn: parent
                        text: root.localizeDigits(root.libraryModel.totalCount)
                        color: "#93c5fd"
                        font.pixelSize: 11
                    }
                }

                AppButton {
                    id: openFolderBtn
                    compact: true
                    implicitWidth: 26
                    leftPadding: 0
                    rightPadding: 0
                    Accessible.name: qsTr("Open library folder")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Open library folder")
                    onClicked: root.libraryModel.openDownloadsFolder()

                    contentItem: Item {
                        implicitWidth: 16
                        implicitHeight: 14

                        Item {
                            anchors.centerIn: parent
                            width: 15
                            height: 12
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: false

                            Rectangle {
                                x: 0
                                y: 0
                                width: 7
                                height: 4
                                radius: 1.5
                                color: "transparent"
                                border.width: 1.4
                                border.color: "#e2e8f0"
                            }

                            Rectangle {
                                x: 0
                                y: 2.5
                                width: 15
                                height: 9.5
                                radius: 2
                                color: openFolderBtn.down
                                       ? "#273142"
                                       : (openFolderBtn.hovered ? "#242d3d" : "#1b2230")
                                border.width: 1.4
                                border.color: "#e2e8f0"
                            }
                        }
                    }
                }

                AppButton {
                    compact: true
                    implicitWidth: 26
                    leftPadding: 0
                    rightPadding: 0
                    text: "↻"
                    Accessible.name: qsTr("Refresh sessions list")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Refresh sessions list")
                    onClicked: root.libraryModel.refresh()
                }

                AppButton {
                    compact: true
                    implicitWidth: 26
                    leftPadding: 0
                    rightPadding: 0
                    text: "✕"
                    Accessible.name: qsTr("Close library")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Close library (K)")
                    onClicked: root.closeRequested()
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

        // Non-blocking inline feedback banner
        Rectangle {
            Layout.fillWidth: true
            Layout.margins: 8
            Layout.bottomMargin: 0
            visible: root.bannerText !== ""
            implicitHeight: bannerRow.implicitHeight + 12
            radius: 8
            color: root.bannerIsError ? "#3b1116" : "#0b2919"
            border.width: 1
            border.color: root.bannerIsError ? "#ef4444" : "#22c55e"

            RowLayout {
                id: bannerRow
                anchors.fill: parent
                anchors.margins: 6
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    text: root.bannerText
                    color: root.bannerIsError ? "#fecaca" : "#bbf7d0"
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }

                AppButton {
                    compact: true
                    implicitHeight: 22
                    leftPadding: 6
                    rightPadding: 6
                    text: "✕"
                    Accessible.name: qsTr("Dismiss notification")
                    onClicked: root.bannerText = ""
                }
            }
        }

        // Search & Sort bar
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Layout.topMargin: 8
            Layout.bottomMargin: 6
            spacing: 6

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 32
                radius: 8
                color: "#0b0e14"
                border.width: 1
                border.color: searchInput.activeFocus ? "#3b82f6" : "#1e293b"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 4

                    TextInput {
                        id: searchInput
                        Layout.fillWidth: true
                        activeFocusOnTab: true
                        Accessible.role: Accessible.EditableText
                        Accessible.name: root.transcriptSearchMode
                                         ? qsTr("Search cached transcripts across sessions")
                                         : qsTr("Search sessions and courses")
                        color: "#e2e8f0"
                        selectionColor: "#2563eb"
                        selectedTextColor: "#ffffff"
                        font.pixelSize: 12
                        clip: true
                        onTextChanged: {
                            if (root.transcriptSearchMode && root.transcriptSearchModel) {
                                root.transcriptSearchModel.searchQuery = text
                            } else {
                                root.libraryModel.searchQuery = text
                            }
                        }
                        Keys.onReturnPressed: (event) => {
                            if (root.transcriptSearchMode && root.transcriptSearchModel) {
                                root.transcriptSearchModel.searchNow()
                                event.accepted = true
                            }
                        }
                        Keys.onEnterPressed: (event) => {
                            if (root.transcriptSearchMode && root.transcriptSearchModel) {
                                root.transcriptSearchModel.searchNow()
                                event.accepted = true
                            }
                        }

                        Text {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: root.transcriptSearchMode
                                  ? qsTr("Search spoken transcripts...")
                                  : qsTr("Search sessions and courses...")
                            color: "#475569"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            visible: searchInput.text === "" && !searchInput.activeFocus
                        }
                    }

                    AppButton {
                        compact: true
                        implicitHeight: 22
                        leftPadding: 6
                        rightPadding: 6
                        visible: searchInput.text !== ""
                        text: "✕"
                        Accessible.name: qsTr("Clear search")
                        onClicked: {
                            searchInput.text = ""
                            searchInput.focus = false
                        }
                    }
                }
            }

            AppButton {
                id: sortButton
                visible: !root.transcriptSearchMode
                compact: true
                implicitHeight: 32
                leftPadding: 8
                rightPadding: 8
                text: root.sortModeLabel(root.libraryModel.sortMode) + " ▾"
                Accessible.name: qsTr("Sort sessions: %1").arg(root.sortModeLabel(root.libraryModel.sortMode))
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Sort sessions")
                onClicked: root.popupMenuSafely(sortMenu, sortButton)
            }
        }

        // Mode toggle (Sessions / Transcripts) & multi-select trigger
        RowLayout {
            visible: root.transcriptSearchAvailable || root.batchTranscribeAvailable
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Layout.bottomMargin: 6
            spacing: 6

            AppButton {
                visible: root.transcriptSearchAvailable
                compact: true
                implicitHeight: 26
                leftPadding: 9
                rightPadding: 9
                active: !root.transcriptSearchMode
                text: qsTr("Sessions")
                Accessible.checkable: true
                Accessible.checked: !root.transcriptSearchMode
                onClicked: root.setSearchMode(false)
            }

            AppButton {
                visible: root.transcriptSearchAvailable
                compact: true
                implicitHeight: 26
                leftPadding: 9
                rightPadding: 9
                active: root.transcriptSearchMode
                text: qsTr("Transcripts")
                Accessible.checkable: true
                Accessible.checked: root.transcriptSearchMode
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Search across cached lecture transcripts")
                onClicked: root.setSearchMode(true)
            }

            Item { Layout.fillWidth: true }

            AppButton {
                visible: !root.transcriptSearchMode && root.batchTranscribeAvailable && root.libraryModel.totalCount > 0
                compact: true
                implicitHeight: 26
                leftPadding: 8
                rightPadding: 8
                active: root.multiSelectMode
                text: root.multiSelectMode ? qsTr("Done") : qsTr("Select")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Select multiple sessions for batch transcription")
                onClicked: {
                    root.multiSelectMode = !root.multiSelectMode
                    if (!root.multiSelectMode) {
                        root.clearSelection()
                    }
                }
            }
        }

        // Multi-select batch action bar
        Rectangle {
            visible: root.multiSelectMode && !root.transcriptSearchMode && root.batchTranscribeAvailable
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Layout.bottomMargin: 6
            implicitHeight: multiRow.implicitHeight + 10
            radius: 8
            color: "#111c33"
            border.width: 1
            border.color: "#1d4ed8"

            RowLayout {
                id: multiRow
                anchors.fill: parent
                anchors.margins: 5
                spacing: 5

                AppButton {
                    compact: true
                    implicitHeight: 24
                    leftPadding: 7
                    rightPadding: 7
                    text: qsTr("All")
                    Accessible.name: qsTr("Select all sessions in current course")
                    onClicked: root.selectAllInScope()
                }

                AppButton {
                    compact: true
                    implicitHeight: 24
                    leftPadding: 7
                    rightPadding: 7
                    enabled: root.selectedCount > 0
                    text: qsTr("Clear")
                    Accessible.name: qsTr("Clear selected sessions")
                    onClicked: root.clearSelection()
                }

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    implicitHeight: 24
                    leftPadding: 9
                    rightPadding: 9
                    primary: true
                    enabled: root.selectedCount > 0
                    text: qsTr("Transcribe (%1)").arg(root.localizeDigits(root.selectedCount))
                    onClicked: root.enqueuePathsForTranscription(Object.keys(root.selectedPaths))
                }
            }
        }

        // Wrapping course filter chips + "+ New Folder"
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(courseFlow.implicitHeight + 14, 118)
            color: "#0d121c"

            Flickable {
                id: courseFlickable
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                contentWidth: width
                contentHeight: courseFlow.implicitHeight + 14
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                }

                Flow {
                    id: courseFlow
                    width: courseFlickable.width
                    y: 7
                    spacing: 6

                    Repeater {
                        model: root.libraryModel.courseChips

                        AppButton {
                            id: courseChip
                            required property var modelData
                            readonly property bool isCustomCourse: !modelData.isAll && !modelData.isGeneral

                            compact: true
                            implicitHeight: 28
                            leftPadding: 9
                            rightPadding: 9
                            active: root.libraryModel.selectedCourse === modelData.name
                            text: qsTr("%1 (%2)")
                                      .arg(modelData.isAll ? qsTr("All") : modelData.name)
                                      .arg(root.localizeDigits(modelData.count))
                            ToolTip.visible: hovered && isCustomCourse
                            ToolTip.text: qsTr("Right-click to rename or delete folder")
                            Accessible.checkable: true
                            Accessible.checked: root.libraryModel.selectedCourse === modelData.name
                            onClicked: root.libraryModel.selectedCourse = modelData.name
                            Keys.onMenuPressed: (event) => {
                                if (courseChip.isCustomCourse) {
                                    courseContextMenu.targetCourseName = courseChip.modelData.name
                                    root.popupMenuSafely(courseContextMenu, courseChip)
                                    event.accepted = true
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                acceptedButtons: Qt.RightButton
                                enabled: courseChip.isCustomCourse
                                onClicked: {
                                    courseContextMenu.targetCourseName = courseChip.modelData.name
                                    root.popupMenuSafely(courseContextMenu, courseChip)
                                }
                            }
                        }
                    }

                    AppButton {
                        compact: true
                        implicitHeight: 28
                        leftPadding: 9
                        rightPadding: 9
                        text: qsTr("+ New Folder")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Create new course folder")
                        onClicked: dialogs.openNewFolder()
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

        // Non-blocking Batch Transcription status card
        LibraryBatchBar {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: visible ? 8 : 0
            batchQueue: root.batchQueue
            isRtl: root.isRtl
        }

        // Cross-session transcript search results view
        LibraryTranscriptSearchView {
            visible: root.transcriptSearchMode && root.transcriptSearchAvailable
            Layout.fillWidth: true
            Layout.fillHeight: true
            searchModel: root.transcriptSearchModel
            isRtl: root.isRtl
            canBatchTranscribe: root.batchTranscribeAvailable && root.libraryModel.totalCount > 0
            activeScopeLabel: root.libraryModel.selectedCourse
            onOpenHitRequested: (filePath, startSec) => root.openSessionAtRequested(filePath, startSec)
            onTranscribeCourseRequested: root.enqueueCourseForTranscription(root.libraryModel.selectedCourse)
        }

        // Sessions list
        Item {
            visible: !root.transcriptSearchMode || !root.transcriptSearchAvailable
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: sessionList
                anchors.fill: parent
                anchors.margins: 8
                spacing: 7
                clip: true
                model: root.libraryModel
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Recorded sessions")
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                }

                delegate: Rectangle {
                    id: card
                    required property string filePath
                    required property string fileName
                    required property string title
                    required property string courseName
                    required property string sizeText
                    required property string modifiedDateText
                    required property double resumeProgress
                    required property bool isWatched
                    required property bool isCurrent

                    readonly property bool isSelected: root.multiSelectMode && root.isPathSelected(card.filePath)
                    readonly property bool consumesSpaceKey: true
                    activeFocusOnTab: true
                    width: sessionList.width
                    implicitHeight: cardCol.implicitHeight + (card.resumeProgress > 0.02 ? 22 : 16)
                    radius: 10
                    color: card.isSelected
                           ? "#1e293b"
                           : (card.isCurrent
                              ? "#172554"
                              : (cardArea.containsMouse ? "#161e2e" : "#111622"))
                    border.width: card.activeFocus || card.isSelected ? 2 : 1
                    border.color: card.activeFocus
                                  ? "#93c5fd"
                                  : (card.isSelected
                                     ? "#38bdf8"
                                     : (card.isCurrent
                                        ? "#3b82f6"
                                        : (cardArea.containsMouse ? "#334155" : "#1e2636")))

                    Accessible.role: Accessible.ListItem
                    Accessible.name: {
                        let s = card.title + ", " + card.courseName
                        if (card.isCurrent) s += ", " + qsTr("Playing")
                        else if (card.isWatched) s += ", " + qsTr("Watched")
                        if (card.resumeProgress > 0.02) s += ", " + Math.round(card.resumeProgress * 100) + "%"
                        return s
                    }
                    Accessible.description: qsTr("Press Enter to play, Menu key for session options")
                    Accessible.focusable: true
                    Accessible.focused: card.activeFocus

                    Keys.onReturnPressed: (event) => {
                        if (root.multiSelectMode) {
                            root.toggleSessionSelected(card.filePath)
                        } else {
                            root.openSessionRequested(card.filePath)
                        }
                        event.accepted = true
                    }
                    Keys.onEnterPressed: (event) => {
                        if (root.multiSelectMode) {
                            root.toggleSessionSelected(card.filePath)
                        } else {
                            root.openSessionRequested(card.filePath)
                        }
                        event.accepted = true
                    }
                    Keys.onSpacePressed: (event) => {
                        if (root.multiSelectMode) {
                            root.toggleSessionSelected(card.filePath)
                        } else {
                            root.openSessionRequested(card.filePath)
                        }
                        event.accepted = true
                    }
                    Keys.onMenuPressed: (event) => {
                        root.openSessionMenu(card, card.filePath, card.title, card.courseName)
                        event.accepted = true
                    }

                    MouseArea {
                        id: cardArea
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: Qt.PointingHandCursor
                        onClicked: (mouse) => {
                            if (mouse.button === Qt.RightButton) {
                                root.openSessionMenu(card, card.filePath, card.title, card.courseName)
                            } else if (root.multiSelectMode) {
                                root.toggleSessionSelected(card.filePath)
                            } else {
                                root.openSessionRequested(card.filePath)
                            }
                        }
                    }

                    ColumnLayout {
                        id: cardCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.topMargin: 8
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Rectangle {
                                visible: root.multiSelectMode
                                implicitWidth: 16
                                implicitHeight: 16
                                radius: 4
                                color: card.isSelected ? "#2563eb" : "#0b0e14"
                                border.width: 1.5
                                border.color: card.isSelected ? "#60a5fa" : "#475569"

                                Label {
                                    anchors.centerIn: parent
                                    visible: card.isSelected
                                    text: "✓"
                                    color: "#ffffff"
                                    font.pixelSize: 10
                                    font.bold: true
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: card.title
                                color: card.isCurrent ? "#ffffff" : "#e2e8f0"
                                font.pixelSize: 12
                                font.bold: card.isCurrent
                                elide: Text.ElideRight
                                maximumLineCount: 2
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                visible: card.isWatched
                                radius: 4
                                color: "#052e16"
                                border.width: 1
                                border.color: "#16a34a"
                                implicitWidth: watchedLbl.implicitWidth + 8
                                implicitHeight: 18

                                Label {
                                    id: watchedLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Watched")
                                    color: "#86efac"
                                    font.pixelSize: 9
                                    font.bold: true
                                }
                            }

                            Rectangle {
                                visible: card.isCurrent
                                radius: 4
                                color: "#2563eb"
                                implicitWidth: playingLbl.implicitWidth + 8
                                implicitHeight: 18

                                Label {
                                    id: playingLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Playing")
                                    color: "#ffffff"
                                    font.pixelSize: 9
                                    font.bold: true
                                }
                            }

                            AppButton {
                                id: cardMenuBtn
                                compact: true
                                implicitWidth: 26
                                implicitHeight: 24
                                leftPadding: 0
                                rightPadding: 0
                                text: "⋮"
                                Accessible.name: qsTr("Session options for %1").arg(card.title)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Session options")
                                onClicked: root.openSessionMenu(cardMenuBtn, card.filePath, card.title, card.courseName)
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Rectangle {
                                radius: 5
                                color: "#172033"
                                border.width: 1
                                border.color: "#23314d"
                                implicitWidth: Math.min(courseLbl.implicitWidth + 10, 120)
                                implicitHeight: 20

                                Label {
                                    id: courseLbl
                                    anchors.centerIn: parent
                                    width: parent.width - 8
                                    text: card.courseName
                                    color: "#60a5fa"
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignHCenter
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: {
                                    let parts = [card.sizeText]
                                    if (card.modifiedDateText !== "") {
                                        parts.push(card.modifiedDateText)
                                    }
                                    if (card.resumeProgress > 0.02) {
                                        parts.push(root.isRtl
                                                   ? (root.localizeDigits(Math.round(card.resumeProgress * 100)) + "٪")
                                                   : (Math.round(card.resumeProgress * 100) + "%"))
                                    }
                                    return parts.join(" · ")
                                }
                                color: "#64748b"
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }

                            AppButton {
                                compact: true
                                implicitHeight: 24
                                leftPadding: 10
                                rightPadding: 10
                                primary: !card.isCurrent
                                active: card.isCurrent
                                text: qsTr("Play")
                                onClicked: root.openSessionRequested(card.filePath)
                            }
                        }
                    }

                    // Thin resume progress bar at card bottom (strictly LTR)
                    Rectangle {
                        visible: card.resumeProgress > 0.02
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.bottomMargin: 6
                        height: 3
                        radius: 1.5
                        color: "#1e293b"
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: false

                        Rectangle {
                            width: Math.max(4, parent.width * Math.min(1.0, card.resumeProgress))
                            height: parent.height
                            radius: 1.5
                            color: card.resumeProgress >= 0.90 ? "#22c55e" : "#3b82f6"
                        }
                    }
                }
            }

            // Empty state
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 28
                spacing: 10
                visible: sessionList.count === 0

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: root.libraryModel.totalCount === 0
                          ? qsTr("No sessions saved in the downloads folder yet")
                          : qsTr("No sessions match this filter")
                    color: "#94a3b8"
                    font.pixelSize: 12
                }

                AppButton {
                    Layout.alignment: Qt.AlignHCenter
                    compact: true
                    visible: root.libraryModel.totalCount === 0
                    text: qsTr("Open Downloads Folder")
                    onClicked: root.libraryModel.openDownloadsFolder()
                }
            }
        }
    }
}
