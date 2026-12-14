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
        httpUserAgent: "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

        onDownloadRequested: (download) => {
            if (root.webSession.recordingQueue.tryHandleWebDownload(download)) {
                root.queueDownloadClaimed()
                return
            }
            root.webSession.handleWebDownload(download)
        }

        Component.onCompleted: {
            root.webSession.attachProfile(persistentProfile)
            persistentProfile.userScripts.collection = [{
                name: "LibreConnectLiveBootstrapObserver",
                sourceCode: root.webSession.liveObserverScriptSource(),
                injectionPoint: WebEngineScript.DocumentCreation,
                worldId: WebEngineScript.MainWorld,
                runsOnSubFrames: true
            }]
        }
    }
}
