import QtQuick
import QtWebEngine

Item {
    id: root

    required property var webSession
    readonly property alias profile: persistentProfile

    signal queueDownloadClaimed()

    visible: false
    width: 0
    height: 0

    WebEngineProfile {
        id: persistentProfile
        storageName: "LibreConnectProfile"
        offTheRecord: false
        httpCacheType: WebEngineProfile.DiskHttpCache
        persistentCookiesPolicy: WebEngineProfile.ForcePersistentCookies

        onDownloadRequested: (download) => {
            if (root.webSession.recordingQueue.tryHandleWebDownload(download)) {
                root.queueDownloadClaimed()
                return
            }
            root.webSession.handleWebDownload(download)
        }

        Component.onCompleted: {
            root.webSession.attachProfile(persistentProfile)
        }
    }
}
