import QtQuick
import QtWebEngine
import LibreConnect

Item {
    id: root

    required property WebSessionManager webSession
    required property WebEngineProfile webProfile
    property WebEngineView mainWebView: null

    // Hidden Chromium downloader + SESS -> vc2 SSO bridge state
    // dlMode: "idle" | "download" | "sso"
    property string dlMode: "idle"
    property string pendingDownloadUrl: ""
    property string pendingDlFailUrl: ""
    property string pendingDlFailError: ""
    property string ssoPortalHost: ""
    property bool ssoReachedTargetHost: false
    property int bootstrapFetchSerial: 0
    property var pendingWebBootstrapFetch: null

    signal webBootstrapFallbackCompleted(string htmlBody, string finalUrl, string roomUrl)

    function extractHost(rawUrl) {
        const m = String(rawUrl || "").match(/^https?:\/\/([^\/:?#]+)/i)
        return m ? m[1].toLowerCase() : ""
    }

    function extractOrigin(rawUrl) {
        const m = String(rawUrl || "").trim().match(/^(https?:\/\/[^\/?#]+)/i)
        return m ? m[1].toLowerCase() : ""
    }

    function onQueueDownloadClaimed() {
        root.dlMode = "idle"
        root.pendingDlFailUrl = ""
        root.pendingDlFailError = ""
        ssoTimeoutTimer.stop()
        ssoCookieFlushTimer.stop()
        dlFailGraceTimer.stop()
    }

    function resetHiddenDownloader() {
        root.dlMode = "idle"
        root.pendingDownloadUrl = ""
        root.pendingDlFailUrl = ""
        root.pendingDlFailError = ""
        root.ssoReachedTargetHost = false
        ssoTimeoutTimer.stop()
        ssoCookieFlushTimer.stop()
        dlFailGraceTimer.stop()
        ssoWebView.stop()
        ssoWebView.url = "about:blank"
    }

    function triggerDownloadInHiddenBrowser(downloadUrl) {
        root.dlMode = "download"
        root.pendingDownloadUrl = downloadUrl
        ssoTimeoutTimer.restart()
        ssoWebView.url = downloadUrl
    }

    function startBrowserDownloadOrSso(downloadUrl, recordingUrl, portalOrigin, runSsoFirst) {
        root.pendingDownloadUrl = downloadUrl
        root.ssoPortalHost = root.extractHost(portalOrigin)

        if (!runSsoFirst) {
            root.triggerDownloadInHiddenBrowser(downloadUrl)
            return
        }

        root.dlMode = "sso"
        root.ssoReachedTargetHost = false
        ssoTimeoutTimer.restart()

        const currentWebUrl = root.mainWebView ? root.mainWebView.url.toString() : ""
        const currentHost = root.extractHost(currentWebUrl)
        const isSessPortal = /^sess\d*\./i.test(root.ssoPortalHost)
                             || currentWebUrl.indexOf("/sess/") !== -1
        if (!isSessPortal || !root.mainWebView) {
            root.triggerDownloadInHiddenBrowser(downloadUrl)
            return
        }
        if (currentHost !== root.ssoPortalHost) {
            ssoWebView.url = recordingUrl
            return
        }

        const js = `
            (function() {
                try {
                    var xhr = new XMLHttpRequest();
                    xhr.open('POST', '/sess/Script/AjaxMember.aspx?Act=OpenLinkVirtualClass&Ident=' + ${JSON.stringify(recordingUrl)}, false);
                    xhr.send();
                    return (xhr.responseText || '').trim();
                } catch (e) {
                    return 'ERR:' + e.message;
                }
            })();
        `
        root.mainWebView.runJavaScript(js, function(resp) {
            if (root.dlMode !== "sso") {
                return
            }
            const text = String(resp || "").trim()
            if (text === "1") {
                ssoWebView.url = portalOrigin + "/sess/Service/VirtualClassRequest.aspx"
            } else {
                root.resetHiddenDownloader()
                root.webSession.recordingQueue.notifyBrowserDownloadFailed(
                    text === "" ? qsTr("Empty response from SESS") : text.substring(0, 60),
                    false
                )
            }
        })
    }

    function cancelPendingWebBootstrapFetch() {
        ++root.bootstrapFetchSerial
        root.pendingWebBootstrapFetch = null
        bootstrapFetchPollTimer.stop()
        bootstrapFetchTimeoutTimer.stop()
        bootstrapWebView.stop()
        bootstrapWebView.url = "about:blank"
    }

    function finishPendingWebBootstrapFetch(htmlBody, finalUrl) {
        const req = root.pendingWebBootstrapFetch
        if (!req) {
            return
        }
        const roomUrl = req.roomUrl
        root.cancelPendingWebBootstrapFetch()
        root.webBootstrapFallbackCompleted(String(htmlBody || ""), String(finalUrl || ""), roomUrl)
    }

    function executeBootstrapFetchInView(targetView, fetchUrl, serial) {
        if (!targetView) {
            root.finishPendingWebBootstrapFetch("", "")
            return
        }
        const js = `
            (function() {
                window.__lcBootstrapFetchRes = null;
                try {
                    fetch(${JSON.stringify(fetchUrl)}, { credentials: "include" })
                        .then(async function(resp) {
                            var text = await resp.text();
                            window.__lcBootstrapFetchRes = {
                                ok: Boolean(resp.ok),
                                finalUrl: String(resp.url || ""),
                                html: String(text || "")
                            };
                        })
                        .catch(function(err) {
                            window.__lcBootstrapFetchRes = {
                                ok: false,
                                finalUrl: "",
                                html: "",
                                error: String(err || "fetch failed")
                            };
                        });
                    return true;
                } catch (e) {
                    window.__lcBootstrapFetchRes = {
                        ok: false,
                        finalUrl: "",
                        html: "",
                        error: String(e && e.message ? e.message : e)
                    };
                    return false;
                }
            })();
        `
        targetView.runJavaScript(js, function() {
            if (!root.pendingWebBootstrapFetch || root.pendingWebBootstrapFetch.serial !== serial) {
                return
            }
            bootstrapFetchPollTimer.start()
        })
    }

    function fetchFreshBootstrapInWebView(roomUrl) {
        root.cancelPendingWebBootstrapFetch()
        const raw = String(roomUrl || "").trim()
        if (raw === "") {
            root.webBootstrapFallbackCompleted("", "", raw)
            return
        }
        let fetchUrl = raw
        if (/^(?:connectpro|adobeconnect):\/\//i.test(fetchUrl) || !/^https?:\/\//i.test(fetchUrl)) {
            const prep = root.webSession.resolveAndPrepareUrl(fetchUrl)
            fetchUrl = (prep && prep.valid && prep.roomUrl) ? String(prep.roomUrl) : ""
        }
        if (fetchUrl !== "" && !/[?&]html-view=/i.test(fetchUrl)) {
            fetchUrl += (fetchUrl.indexOf("?") >= 0 ? "&" : "?") + "html-view=true"
        }
        const originUrl = root.extractOrigin(fetchUrl)
        const targetHost = root.extractHost(fetchUrl)
        if (fetchUrl === "" || originUrl === "" || targetHost === "") {
            root.webBootstrapFallbackCompleted("", "", raw)
            return
        }

        const serial = root.bootstrapFetchSerial
        const useMain = Boolean(root.mainWebView) && (root.extractHost(root.mainWebView.url.toString()) === targetHost)
        root.pendingWebBootstrapFetch = {
            serial: serial,
            roomUrl: raw,
            fetchUrl: fetchUrl,
            originUrl: originUrl,
            targetHost: targetHost,
            useMainWebView: useMain,
            startedFetch: useMain
        }
        bootstrapFetchTimeoutTimer.restart()

        if (useMain) {
            root.executeBootstrapFetchInView(root.mainWebView, fetchUrl, serial)
        } else {
            bootstrapWebView.url = originUrl + "/favicon.ico"
        }
    }

    visible: false

    Component.onDestruction: root.cancelPendingWebBootstrapFetch()

    Connections {
        target: root.webSession.recordingQueue
        function onBrowserDownloadRequested(downloadUrl, recordingUrl, portalOrigin, runSsoFirst) {
            root.startBrowserDownloadOrSso(downloadUrl, recordingUrl, portalOrigin, runSsoFirst)
        }
        function onBrowserTransferCancelled() {
            root.resetHiddenDownloader()
        }
    }

    Timer {
        id: ssoCookieFlushTimer
        interval: 1000
        repeat: false
        onTriggered: {
            if (root.dlMode === "sso" && root.pendingDownloadUrl !== "") {
                root.triggerDownloadInHiddenBrowser(root.pendingDownloadUrl)
            }
        }
    }

    Timer {
        id: dlFailGraceTimer
        interval: 600
        repeat: false
        onTriggered: {
            if (root.dlMode === "download") {
                const failUrl = root.pendingDlFailUrl || root.pendingDownloadUrl
                const failErr = root.pendingDlFailError !== ""
                                ? root.pendingDlFailError
                                : qsTr("Error receiving server response")
                root.resetHiddenDownloader()
                root.webSession.recordingQueue.notifyBrowserDownloadFailedDetailed(
                    failErr,
                    false,
                    failUrl,
                    ""
                )
            }
        }
    }

    Timer {
        id: ssoTimeoutTimer
        interval: 22000
        repeat: false
        onTriggered: {
            if (root.dlMode !== "idle") {
                const wasDownload = (root.dlMode === "download")
                root.resetHiddenDownloader()
                root.webSession.recordingQueue.notifyBrowserDownloadFailed(
                    qsTr("Timed out waiting for server response"),
                    wasDownload
                )
            }
        }
    }

    Timer {
        id: bootstrapFetchPollTimer
        interval: 40
        repeat: true
        onTriggered: {
            const req = root.pendingWebBootstrapFetch
            if (!req) {
                bootstrapFetchPollTimer.stop()
                return
            }
            const serial = req.serial
            const view = req.useMainWebView ? root.mainWebView : bootstrapWebView
            if (!view) {
                root.finishPendingWebBootstrapFetch("", "")
                return
            }
            view.runJavaScript("window.__lcBootstrapFetchRes || null", function(res) {
                if (!root.pendingWebBootstrapFetch || root.pendingWebBootstrapFetch.serial !== serial) {
                    return
                }
                if (!res) {
                    return
                }
                view.runJavaScript("window.__lcBootstrapFetchRes = null;")
                root.finishPendingWebBootstrapFetch(res.html || "", res.finalUrl || "")
            })
        }
    }

    Timer {
        id: bootstrapFetchTimeoutTimer
        interval: 12000
        repeat: false
        onTriggered: root.finishPendingWebBootstrapFetch("", "")
    }

    // Hidden muted Chromium view sharing persistent webProfile for native ZIP downloads & SESS SSO
    WebEngineView {
        id: ssoWebView
        visible: false
        width: 1
        height: 1
        audioMuted: true
        profile: root.webProfile

        onUrlChanged: {
            if (root.dlMode !== "sso") {
                return
            }
            const h = root.extractHost(url.toString())
            if (h !== "" && h !== root.ssoPortalHost) {
                root.ssoReachedTargetHost = true
                ssoCookieFlushTimer.restart()
            }
        }

        onLoadingChanged: (loadRequest) => {
            if (root.dlMode === "sso") {
                if (loadRequest.status === WebEngineView.LoadSucceededStatus && root.ssoReachedTargetHost) {
                    ssoCookieFlushTimer.restart()
                } else if (loadRequest.status === WebEngineView.LoadFailedStatus) {
                    root.resetHiddenDownloader()
                    root.webSession.recordingQueue.notifyBrowserDownloadFailed(qsTr("Failed to load SESS redirect"), false)
                }
            } else if (root.dlMode === "download") {
                // If Chromium loaded an HTML page instead of triggering onDownloadRequested, server didn't send a ZIP
                if (loadRequest.status === WebEngineView.LoadSucceededStatus && url.toString() !== "about:blank") {
                    const pageUrlStr = url.toString() !== "" ? url.toString() : loadRequest.url.toString()
                    ssoWebView.runJavaScript("({ title: document.title || '', body: document.body ? document.body.innerText.slice(0, 600) : '', hasPwd: Boolean(document.querySelector('input[type=\"password\"]')) })", function(res) {
                        if (root.dlMode !== "download") {
                            return
                        }
                        const titleStr = res && res.title ? String(res.title).trim() : ""
                        let bodyStr = res && res.body ? String(res.body).trim() : ""
                        if (res && res.hasPwd) {
                            bodyStr += " [LC_PWD_INPUT]"
                        }
                        root.resetHiddenDownloader()
                        root.webSession.recordingQueue.notifyBrowserDownloadFailedDetailed(
                            titleStr !== "" ? titleStr : qsTr("HTML page instead of ZIP file"),
                            true,
                            pageUrlStr,
                            bodyStr
                        )
                    })
                } else if (loadRequest.status === WebEngineView.LoadFailedStatus) {
                    // Note: Chromium emits LoadFailedStatus (ERR_ABORTED) right when a navigation turns into a download;
                    // if onDownloadRequested already claimed it, dlMode is now "idle" so this is safely ignored!
                    if (root.dlMode === "download") {
                        root.pendingDlFailUrl = loadRequest.url ? loadRequest.url.toString() : ""
                        root.pendingDlFailError = loadRequest.errorString ? String(loadRequest.errorString) : ""
                        dlFailGraceTimer.restart()
                    }
                }
            }
        }
    }

    // Dedicated hidden Chromium view sharing webProfile for same-origin authenticated bootstrap fetch()
    WebEngineView {
        id: bootstrapWebView
        visible: false
        width: 1
        height: 1
        audioMuted: true
        profile: root.webProfile

        onLoadingChanged: (loadRequest) => {
            const req = root.pendingWebBootstrapFetch
            if (!req || req.useMainWebView || req.startedFetch) {
                return
            }
            if (loadRequest.status !== WebEngineView.LoadSucceededStatus
                && loadRequest.status !== WebEngineView.LoadFailedStatus) {
                return
            }
            const loadedUrl = bootstrapWebView.url.toString()
            if (loadedUrl === "" || loadedUrl === "about:blank") {
                return
            }
            if (root.extractHost(loadedUrl) !== req.targetHost) {
                if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                    root.finishPendingWebBootstrapFetch("", "")
                }
                return
            }
            req.startedFetch = true
            root.executeBootstrapFetchInView(bootstrapWebView, req.fetchUrl, req.serial)
        }
    }
}
