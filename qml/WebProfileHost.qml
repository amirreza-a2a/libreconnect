import QtQuick
import QtWebEngine

Item {
    id: root

    required property var webSession
    readonly property alias profile: persistentProfile

    signal queueDownloadClaimed()

    visible: true
    width: 1
    height: 1
    opacity: 0
    enabled: false
    clip: true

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
            if (root.webSession.tryHandleWebDownload(download)) {
                loadFailTimer.stop()
                return
            }
            root.webSession.handleWebDownload(download)
        }

        Component.onCompleted: {
            root.webSession.attachProfile(persistentProfile)
            root.webSession.setWebEnginePdfBridgeReady(true)
            persistentProfile.userScripts.collection = [{
                name: "LibreConnectLiveBootstrapObserver",
                sourceCode: root.webSession.liveObserverScriptSource(),
                injectionPoint: WebEngineScript.DocumentCreation,
                worldId: WebEngineScript.MainWorld,
                runsOnSubFrames: true
            }]
        }
    }

    // Minimal hidden view so Chromium initializes persistentProfile's SQLite cookie store eagerly at app startup
    WebEngineView {
        id: cookieBootstrapView
        visible: true
        width: 1
        height: 1
        audioMuted: true
        profile: persistentProfile
        url: "about:blank"

        onLoadingChanged: (loadRequest) => {
            if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                root.webSession.refreshCookiesFromProfile()
            }
        }
    }

    // Hidden WebEngineView sharing persistentProfile so PDF downloads always use Chromium's persisted session cookies
    WebEngineView {
        id: pdfDownloadView
        visible: true
        width: 1
        height: 1
        audioMuted: true
        profile: persistentProfile
        settings.pdfViewerEnabled: false
        url: "about:blank"

        property int activeSerial: 0
        property bool formSubmitted: false
        property url pendingFailUrl: ""
        property string pendingFailError: ""

        onLoadingChanged: (loadRequest) => {
            if (activeSerial === 0)
                return

            const urlStr = loadRequest.url.toString()
            if (urlStr === "about:blank")
                return

            const serial = activeSerial
            if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                loadFailTimer.stop()
                pdfDownloadView.runJavaScript(
                    `(() => {
                        const form = document.forms["downloadForm"] || document.getElementById("downloadForm");
                        const body = document.body ? document.body.innerText.slice(0, 4000) : "";
                        const head = document.documentElement ? document.documentElement.innerHTML.slice(0, 4000) : "";
                        return {
                            hasForm: !!form,
                            title: document.title || "",
                            body: body + "\\n" + head
                        };
                    })()`,
                    function(res) {
                        if (pdfDownloadView.activeSerial !== serial)
                            return
                        if (res && res.hasForm && !pdfDownloadView.formSubmitted) {
                            pdfDownloadView.formSubmitted = true
                            pdfDownloadView.runJavaScript(
                                'var f = document.forms["downloadForm"] || document.getElementById("downloadForm"); if (f) f.submit();'
                            )
                            return
                        }
                        root.webSession.notifyWebEnginePdfPageLoaded(
                            serial,
                            loadRequest.url,
                            res ? (res.title || "") : "",
                            res ? (res.body || "") : ""
                        )
                    }
                )
            } else if (loadRequest.status === WebEngineView.LoadFailedStatus) {
                // Chromium emits LoadFailedStatus right before firing downloadRequested for attachment/PDF responses
                pendingFailUrl = loadRequest.url
                pendingFailError = loadRequest.errorString
                loadFailTimer.restart()
            }
        }
    }

    Timer {
        id: loadFailTimer
        interval: 600
        repeat: false
        onTriggered: {
            if (pdfDownloadView.activeSerial > 0) {
                root.webSession.notifyWebEnginePdfLoadFailed(
                    pdfDownloadView.activeSerial,
                    pdfDownloadView.pendingFailUrl,
                    pdfDownloadView.pendingFailError
                )
            }
        }
    }

    Connections {
        target: root.webSession

        function onWebEnginePdfRequested(url, requestSerial) {
            loadFailTimer.stop()
            pdfDownloadView.activeSerial = requestSerial
            pdfDownloadView.formSubmitted = false
            pdfDownloadView.pendingFailUrl = ""
            pdfDownloadView.pendingFailError = ""
            pdfDownloadView.url = url
        }

        function onWebEnginePdfCancelRequested() {
            loadFailTimer.stop()
            pdfDownloadView.activeSerial = 0
            pdfDownloadView.formSubmitted = false
            pdfDownloadView.stop()
            pdfDownloadView.url = "about:blank"
        }
    }
}
