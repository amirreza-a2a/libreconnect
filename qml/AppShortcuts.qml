import QtQuick

Item {
    id: root

    property bool playerShortcutsEnabled: false
    property bool spaceShortcutEnabled: playerShortcutsEnabled
    property bool arrowShortcutsEnabled: playerShortcutsEnabled
    property bool landmarkShortcutsEnabled: true
    property bool fullscreenMode: false
    property bool modalOpen: false
    property bool overlayDrawerOpen: false
    property bool exportAvailable: false
    property int seekStepSeconds: 5

    signal togglePlayPauseRequested()
    signal seekRelativeRequested(double deltaSec)
    signal seekToPercentRequested(double percent)
    signal toggleFullscreenRequested()
    signal toggleMuteRequested()
    signal toggleVoiceBoostRequested()
    signal toggleSilenceSkipRequested()
    signal cycleSilenceSkipSpeedRequested()
    signal addQuickBookmarkRequested()
    signal stepSpeedRequested(double delta)
    signal toggleChatRequested()
    signal toggleLibraryRequested()
    signal openExportRequested()
    signal escapeRequested()
    signal cycleLandmarkRequested(int direction)
    signal switchTabRequested(int tabIndex)
    signal announceStatusRequested()

    Shortcut {
        sequence: "Space"
        enabled: root.playerShortcutsEnabled && root.spaceShortcutEnabled
        onActivated: root.togglePlayPauseRequested()
    }

    Shortcut {
        sequence: "Left"
        enabled: root.playerShortcutsEnabled && root.arrowShortcutsEnabled
        onActivated: root.seekRelativeRequested(-root.seekStepSeconds)
    }

    Shortcut {
        sequence: "Right"
        enabled: root.playerShortcutsEnabled && root.arrowShortcutsEnabled
        onActivated: root.seekRelativeRequested(root.seekStepSeconds)
    }

    Shortcut {
        sequence: "J"
        enabled: root.playerShortcutsEnabled
        onActivated: root.seekRelativeRequested(-10)
    }

    Shortcut {
        sequence: "L"
        enabled: root.playerShortcutsEnabled
        onActivated: root.seekRelativeRequested(10)
    }

    Shortcut {
        sequence: "F"
        enabled: root.playerShortcutsEnabled
        onActivated: root.toggleFullscreenRequested()
    }

    Shortcut {
        sequence: "M"
        enabled: root.playerShortcutsEnabled
        onActivated: root.toggleMuteRequested()
    }

    Shortcut {
        sequence: "V"
        enabled: root.playerShortcutsEnabled
        onActivated: root.toggleVoiceBoostRequested()
    }

    Shortcut {
        sequence: "S"
        enabled: root.playerShortcutsEnabled
        onActivated: root.toggleSilenceSkipRequested()
    }

    Shortcut {
        sequence: "Shift+S"
        enabled: root.playerShortcutsEnabled
        onActivated: root.cycleSilenceSkipSpeedRequested()
    }

    Shortcut {
        sequence: "B"
        enabled: root.playerShortcutsEnabled
        onActivated: root.addQuickBookmarkRequested()
    }

    Shortcut {
        sequence: "["
        enabled: root.playerShortcutsEnabled
        onActivated: root.stepSpeedRequested(-0.25)
    }

    Shortcut {
        sequence: "]"
        enabled: root.playerShortcutsEnabled
        onActivated: root.stepSpeedRequested(0.25)
    }

    Shortcut {
        sequence: "C"
        enabled: root.playerShortcutsEnabled && !root.fullscreenMode
        onActivated: root.toggleChatRequested()
    }

    Shortcut {
        sequence: "Ctrl+E"
        enabled: root.playerShortcutsEnabled && root.exportAvailable
        onActivated: root.openExportRequested()
    }

    Shortcut {
        sequence: "K"
        enabled: root.playerShortcutsEnabled && !root.fullscreenMode
        onActivated: root.toggleLibraryRequested()
    }

    // Percentage jump shortcuts 0-9 (0%..90%)
    Shortcut { sequence: "0"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.0) }
    Shortcut { sequence: "1"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.1) }
    Shortcut { sequence: "2"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.2) }
    Shortcut { sequence: "3"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.3) }
    Shortcut { sequence: "4"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.4) }
    Shortcut { sequence: "5"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.5) }
    Shortcut { sequence: "6"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.6) }
    Shortcut { sequence: "7"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.7) }
    Shortcut { sequence: "8"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.8) }
    Shortcut { sequence: "9"; enabled: root.playerShortcutsEnabled; onActivated: root.seekToPercentRequested(0.9) }

    // Screen-reader & keyboard-only navigation landmarks
    Shortcut {
        sequence: "F6"
        enabled: root.landmarkShortcutsEnabled && !root.modalOpen
        onActivated: root.cycleLandmarkRequested(1)
    }

    Shortcut {
        sequence: "Shift+F6"
        enabled: root.landmarkShortcutsEnabled && !root.modalOpen
        onActivated: root.cycleLandmarkRequested(-1)
    }

    Shortcut {
        sequence: "Alt+1"
        enabled: root.landmarkShortcutsEnabled && !root.modalOpen
        onActivated: root.switchTabRequested(0)
    }

    Shortcut {
        sequence: "Alt+2"
        enabled: root.landmarkShortcutsEnabled && !root.modalOpen
        onActivated: root.switchTabRequested(1)
    }

    Shortcut {
        sequence: "Alt+S"
        enabled: root.landmarkShortcutsEnabled && !root.modalOpen
        onActivated: root.announceStatusRequested()
    }

    Shortcut {
        sequence: "Escape"
        enabled: root.modalOpen || root.fullscreenMode || root.overlayDrawerOpen
        onActivated: root.escapeRequested()
    }
}
