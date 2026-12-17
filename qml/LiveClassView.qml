import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs as QtDialogs
import QtQuick.Layouts
import QtWebEngine
import LibreConnect

Item {
    id: root

    required property WebSessionManager webSession
    required property WebEngineProfile webProfile
    property var appSettings: null
    property var deepFilterManager: null
    property bool tabActive: false
    property string initialExternalUrl: ""

    signal openBatchDialogRequested()
    signal externalUrlConsumed()
    signal toastRequested(string message, bool isError)
    signal recordingSaved(string zipPath)
    signal openRecordedZipRequested(string zipPath)

    property bool componentReady: false
    property bool initializedOnce: false
    property string currentRecordingUrl: ""
    property bool nativeLiveMode: false
    property string lastAutoHtmlRetryUrl: ""
    property string savedRoomUrl: ""
    property string lastNonMeetingHtmlUrl: ""
    property var pendingBootstrapPayload: null

    // Hidden Chromium downloader + SESS -> vc2 SSO bridge state
    // dlMode: "idle" | "download" | "sso"
    property string dlMode: "idle"
    property string pendingDownloadUrl: ""
    property string pendingDlFailUrl: ""
    property string pendingDlFailError: ""
    property string ssoPortalHost: ""
    property bool ssoReachedTargetHost: false
    property var grantedMediaOrigins: ({})
    property var pendingFeatureRequest: null
    property var pendingJsDialogRequest: null
    property var pendingFileDialogRequest: null
    property int bootstrapFetchSerial: 0
    property var pendingWebBootstrapFetch: null

    function featurePermissionLabel(feature) {
        if (feature === WebEngineView.MediaAudioCapture) {
            return qsTr("میکروفون")
        }
        if (feature === WebEngineView.MediaVideoCapture) {
            return qsTr("وب‌کم")
        }
        if (feature === WebEngineView.MediaAudioVideoCapture) {
            return qsTr("میکروفون و وب‌کم")
        }
        if (feature === WebEngineView.DesktopVideoCapture || feature === WebEngineView.DesktopAudioVideoCapture) {
            return qsTr("اشتراک صفحه")
        }
        return qsTr("دسترسی رسانه")
    }

    function isTrustedClassroomOrigin(originUrl) {
        const originStr = String(originUrl || "").trim()
        if (originStr === "") {
            return false
        }
        if (root.grantedMediaOrigins && root.grantedMediaOrigins[originStr]) {
            return true
        }
        const originHost = root.extractHost(originStr)
        if (originHost === "") {
            return false
        }
        if (root.webSession.isConfirmedAdobeHost(originHost)) {
            return true
        }
        if (originHost === root.extractHost(root.webSession.serverBaseUrl)) {
            return true
        }
        const activeHost = String(root.webSession.activeHost || "").toLowerCase()
        if (activeHost !== "" && originHost === activeHost) {
            return true
        }
        const profiles = root.webSession.serverProfiles || []
        for (let i = 0; i < profiles.length; ++i) {
            if (originHost === root.extractHost(profiles[i].url)) {
                return true
            }
        }
        return false
    }

    function resolvePendingMediaPermission(allow) {
        const req = root.pendingFeatureRequest
        root.pendingFeatureRequest = null
        if (!req) {
            return
        }
        if (allow) {
            const next = Object.assign({}, root.grantedMediaOrigins || {})
            next[String(req.origin)] = true
            root.grantedMediaOrigins = next
        }
        webView.grantFeaturePermission(req.origin, req.feature, Boolean(allow))
    }

    function resolvePendingJsDialog(accepted) {
        const req = root.pendingJsDialogRequest
        root.pendingJsDialogRequest = null
        if (!req) {
            return
        }
        if (accepted) {
            if (req.type === JavaScriptDialogRequest.DialogTypePrompt) {
                req.dialogAccept(jsDialogInput.text)
            } else {
                req.dialogAccept()
            }
        } else {
            req.dialogReject()
        }
    }

    function urlToLocalPath(fileUrl) {
        let s = String(fileUrl || "")
        if (s.startsWith("file:///")) {
            s = /^file:\/\/\/[A-Za-z]:/.test(s) ? s.slice(8) : s.slice(7)
        }
        try {
            return decodeURIComponent(s)
        } catch (e) {
            return s
        }
    }

    function openExternalRoomUrl(roomUrl) {
        const clean = String(roomUrl || "").trim()
        if (clean === "") {
            return
        }
        root.initializedOnce = true
        webView.url = clean
    }

    function maybeNavigateInitial() {
        if (root.componentReady && root.tabActive && !root.initializedOnce) {
            root.initializedOnce = true
            if (root.initialExternalUrl !== "") {
                const target = root.initialExternalUrl
                root.externalUrlConsumed()
                webView.url = target
            } else {
                root.navigateTo(root.webSession.serverBaseUrl)
            }
        }
    }

    function onQueueDownloadClaimed() {
        root.dlMode = "idle"
        root.pendingDlFailUrl = ""
        root.pendingDlFailError = ""
        ssoTimeoutTimer.stop()
        ssoCookieFlushTimer.stop()
        dlFailGraceTimer.stop()
    }

    function isAdobeConnectRecordingUrl(rawUrl) {
        return root.webSession.recordingQueue.isRecordingUrl(rawUrl)
    }

    function extractHost(rawUrl) {
        const m = String(rawUrl || "").match(/^https?:\/\/([^\/:?#]+)/i)
        return m ? m[1].toLowerCase() : ""
    }

    function extractOrigin(rawUrl) {
        const m = String(rawUrl || "").trim().match(/^(https?:\/\/[^\/?#]+)/i)
        return m ? m[1].toLowerCase() : ""
    }

    function extractHtmlViewRedirectUrl(rawUrl) {
        const s = String(rawUrl || "").trim()
        const m = s.match(/^(https?:\/\/[^\/]+)\/system\/get-player\?[^#]*\burlPath=([^&#]+)/i)
        if (!m) {
            return ""
        }
        let origin = m[1]
        let roomPath = ""
        try {
            roomPath = decodeURIComponent(m[2])
        } catch (e) {
            roomPath = m[2]
        }
        roomPath = roomPath.trim()
        if (roomPath === "") {
            return ""
        }
        if (!roomPath.startsWith("/")) {
            roomPath = "/" + roomPath
        }
        const sep = roomPath.indexOf("?") >= 0 ? "&" : "?"
        return origin + roomPath + sep + "html-view=true"
    }

    function navigateTo(rawUrl) {
        const target = String(rawUrl || "").trim()
        if (target === "") {
            return
        }
        root.lastAutoHtmlRetryUrl = ""
        const res = root.webSession.resolveAndPrepareUrl(target)
        if (!res || !res.valid) {
            root.toastRequested(res && res.error ? res.error : qsTr("آدرس واردشده معتبر نیست."), true)
            return
        }
        if (res.injectedSession) {
            root.toastRequested(qsTr("نشست %1 از لینک connectpro:// تزریق شد.").arg(res.host), false)
        }
        webView.url = res.roomUrl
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

        const currentHost = root.extractHost(webView.url.toString())
        const isSessPortal = /^sess\d*\./i.test(root.ssoPortalHost)
                             || webView.url.toString().indexOf("/sess/") !== -1
        if (!isSessPortal) {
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
        webView.runJavaScript(js, function(resp) {
            if (root.dlMode !== "sso") {
                return
            }
            const text = String(resp || "").trim()
            if (text === "1") {
                ssoWebView.url = portalOrigin + "/sess/Service/VirtualClassRequest.aspx"
            } else {
                root.resetHiddenDownloader()
                root.webSession.recordingQueue.notifyBrowserDownloadFailed(
                    text === "" ? qsTr("پاسخ خالی از سس") : text.substring(0, 60),
                    false
                )
            }
        })
    }

    function scanPageForRecordings(scheduleDelayedRetry) {
        const js = `
            (function() {
                var result = {
                    courseName: "",
                    teacherName: "",
                    semester: "",
                    portalOrigin: window.location.origin || "",
                    sessions: []
                };
                var seen = {};
                function clean(s) { return (s || "").replace(/\\s+/g, " ").trim(); }
                function extractUrl(raw) {
                    if (!raw) return "";
                    if (/\\/_a\\d*\\//i.test(raw) || /\\/mod\\/adobeconnect\\//i.test(raw) || /\\.php(?:[\\/?#]|$)/i.test(raw)) return "";
                    var mOut = raw.match(/https?:\\/\\/[^'"\\s)\\?]+\\/output\\/[^'"\\s)\\?]+\\.zip(?:\\?[^'"\\s)]*)?/i);
                    if (mOut) return mOut[0];
                    var mSlug = raw.match(/https?:\\/\\/[^'"\\s)\\?]+\\/p(?=[a-z0-9]{6,20}(?:\\/|\\?|#|$))[a-z0-9]*\\d[a-z0-9]*\\/?/i);
                    if (mSlug) return mSlug[0];
                    var mMarker = raw.match(/https?:\\/\\/[^'"\\s)\\?]+\\/(?:recording|recordings|record|rec|meeting|meetings|meet|room|rooms|class|classes|session|sessions|playback|archive)\\/[a-z0-9][a-z0-9._-]{1,63}(?:\\/(?:output|default|index|launcher))?\\/?(?=[\\s'"\\)?#]|$)/i);
                    if (mMarker) return mMarker[0];
                    var mRel = raw.match(/['"](\\/(?:[^'"\\s)\\?]+\\/)?(?:p(?=[a-z0-9]{6,20}(?:\\/|\\?|#|$))[a-z0-9]*\\d[a-z0-9]*\\/?|output\\/[^'"\\s)\\?]+\\.zip(?:\\?[^'"\\s)]*)?))['"]/i);
                    if (mRel) {
                        try { return new URL(mRel[1], window.location.href).href; } catch (e) {}
                    }
                    return "";
                }

                // 1. Shiraz University SESS table (#edList)
                var courseEl = document.getElementById("edCourseName");
                if (courseEl) result.courseName = clean(courseEl.textContent);
                var tchEl = document.getElementById("edTchName");
                if (tchEl) result.teacherName = clean(tchEl.textContent);
                var semEl = document.getElementById("edSemester");
                if (semEl) result.semester = clean(semEl.textContent);

                var edList = document.getElementById("edList");
                if (edList) {
                    var rows = edList.querySelectorAll("tr.listOdd, tr.listEven");
                    for (var i = 0; i < rows.length; i++) {
                        var tds = rows[i].querySelectorAll("td");
                        if (tds.length < 4) continue;
                        var url = "";
                        for (var c = 4; c < tds.length; c++) {
                            var oc = tds[c].getAttribute("onclick") || "";
                            var found = extractUrl(oc);
                            if (found) { url = found; break; }
                            var a = tds[c].querySelector("a[href]");
                            if (a) {
                                found = extractUrl(a.href);
                                if (found) { url = found; break; }
                            }
                        }
                        if (url && !seen[url]) {
                            seen[url] = true;
                            result.sessions.push({
                                rowNumber: clean(tds[0].textContent),
                                date: clean(tds[1].textContent),
                                time: clean(tds[2].textContent),
                                title: clean(tds[3].textContent),
                                url: url
                            });
                        }
                    }
                }

                // 2. Generic fallback for any other university LMS/Moodle page with Adobe Connect links
                if (result.sessions.length === 0) {
                    var els = document.querySelectorAll("a[href], [onclick]");
                    var idx = 0;
                    for (var j = 0; j < els.length; j++) {
                        var ocAttr = els[j].getAttribute("onclick") || "";
                        var resolvedHref = els[j].href ? String(els[j].href) : "";
                        var rawHref = els[j].getAttribute("href") || "";
                        var u = extractUrl(ocAttr) || extractUrl(resolvedHref) || extractUrl(rawHref);
                        if (u && !seen[u]) {
                            seen[u] = true;
                            idx++;
                            result.sessions.push({
                                rowNumber: String(idx),
                                date: "",
                                time: "",
                                title: clean(els[j].textContent) || ("جلسه " + idx),
                                url: u
                            });
                        }
                    }
                    if (result.sessions.length > 0 && !result.courseName) {
                        result.courseName = clean(document.title);
                    }
                }
                return result;
            })();
        `
        webView.runJavaScript(js, function(res) {
            if (res && res.sessions && res.sessions.length > 0) {
                root.webSession.recordingQueue.loadDetectedSessions(res)
            } else if (scheduleDelayedRetry) {
                delayedScanTimer.restart()
            }
        })
    }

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
        id: delayedScanTimer
        interval: 900
        repeat: false
        onTriggered: root.scanPageForRecordings(false)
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
                                : qsTr("خطا در دریافت پاسخ سرور")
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
                    qsTr("اتمام مهلت پاسخ از سرور"),
                    wasDownload
                )
            }
        }
    }

    function computeActiveRoomUrl() {
        const currentWeb = webView.url.toString()
        if (currentWeb !== "" && currentWeb !== "about:blank") {
            if (currentWeb.indexOf("/common/meetinghtml/") === -1) {
                return currentWeb
            }
            if (root.lastNonMeetingHtmlUrl !== ""
                && root.extractHost(root.lastNonMeetingHtmlUrl) === root.extractHost(currentWeb)) {
                return root.lastNonMeetingHtmlUrl
            }
            return currentWeb
        }
        if (root.lastNonMeetingHtmlUrl !== "") {
            return root.lastNonMeetingHtmlUrl
        }
        return String(urlInput.text || "").trim()
    }

    onTabActiveChanged: root.maybeNavigateInitial()
    onNativeLiveModeChanged: {
        if (root.nativeLiveMode) {
            returnToWebTimer.stop()
            const active = root.computeActiveRoomUrl()
            if (active !== "") {
                root.savedRoomUrl = active
            }
        } else {
            nativeConnectGraceTimer.stop()
            root.cancelPendingWebBootstrapFetch()
            root.pendingBootstrapPayload = null
            nativeLivePanel.disconnectRoom()
            returnToWebTimer.restart()
        }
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
        nativeLivePanel.completeWebViewBootstrapFallback(String(htmlBody || ""), String(finalUrl || ""), roomUrl)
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
            nativeLivePanel.completeWebViewBootstrapFallback("", "", raw)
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
            nativeLivePanel.completeWebViewBootstrapFallback("", "", raw)
            return
        }

        const serial = root.bootstrapFetchSerial
        const useMain = (root.extractHost(webView.url.toString()) === targetHost)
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
            root.executeBootstrapFetchInView(webView, fetchUrl, serial)
        } else {
            bootstrapWebView.url = originUrl + "/favicon.ico"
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
            const view = req.useMainWebView ? webView : bootstrapWebView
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

    Component.onDestruction: root.cancelPendingWebBootstrapFetch()

    Timer {
        id: nativeConnectGraceTimer
        interval: 150
        repeat: false
        onTriggered: {
            if (!root.nativeLiveMode) {
                root.pendingBootstrapPayload = null
                return
            }
            const payload = root.pendingBootstrapPayload
            root.pendingBootstrapPayload = null
            nativeLivePanel.connectWithCapturedOrFallback(payload)
        }
    }

    Timer {
        id: returnToWebTimer
        interval: 220
        repeat: false
        onTriggered: {
            if (!root.nativeLiveMode && root.savedRoomUrl !== "") {
                const cur = webView.url.toString()
                if (cur === "" || cur === "about:blank") {
                    const reloadUrl = root.savedRoomUrl
                    root.savedRoomUrl = ""
                    webView.url = reloadUrl
                }
            }
        }
    }

    function queryCapturedLiveBootstrapAndConnect() {
        root.cancelPendingWebBootstrapFetch()
        const active = root.computeActiveRoomUrl()
        if (active !== "") {
            root.savedRoomUrl = active
        }
        root.webSession.refreshCookiesFromProfile()

        const pageUrl = webView.url.toString()
        if (pageUrl === "" || pageUrl === "about:blank") {
            nativeLivePanel.connectWithCapturedOrFallback(null)
            return
        }
        const js = `
            (function() {
                function looksLikeSwf(val) {
                    return typeof val === "string" && (val.indexOf("swfUrl=") !== -1
                        || val.indexOf("shell.swf") !== -1
                        || (val.indexOf("ticket=") !== -1 && (val.indexOf("appInstance=") !== -1 || val.indexOf("origins=") !== -1)));
                }
                function extractSwfFromHtml(html) {
                    if (!html || typeof html !== "string") return "";
                    var m = html.match(/swfParam\\s*=\\s*["']([^"']{20,8192})["']/i);
                    if (m) return m[1];
                    m = html.match(/["'](swfUrl=[^"']{20,8192})["']/i);
                    if (m) return m[1];
                    m = html.match(/(https?(?:\\:\\/\\/|%3A%2F%2F)[^"'\\s<>]*shell\\.swf(?:\\?|%3F)[^"'\\s<>]{10,8192})/i);
                    return m ? m[1] : "";
                }

                var href = (window.location && window.location.href) ? window.location.href : "";
                var rawStore = window.__lcLiveBootstrap || {};
                var s = (!rawStore.__pageHref || rawStore.__pageHref === href) ? rawStore : {};
                var rawSwf = s.rawSwfParam || "";
                var roomName = s.roomName || "";
                var ticket = s.ticket || "";
                var rtmpUrl = s.rtmpUrl || "";
                var wsUrl = s.wsUrl || "";
                var swfUrl = s.swfUrl || "";
                var appInstance = s.appInstance || "";

                if (!rawSwf && looksLikeSwf(window.swfParam)) {
                    rawSwf = window.swfParam;
                }
                if (!rawSwf && window.location && looksLikeSwf(window.location.search)) {
                    rawSwf = window.location.search.replace(/^\\?/, "");
                }
                if (!wsUrl && typeof window.wsConnectionURI === "string" && window.wsConnectionURI.indexOf("ws") === 0) {
                    wsUrl = window.wsConnectionURI;
                }
                if (!ticket && typeof window.ticket === "string" && window.ticket.length >= 12) {
                    ticket = window.ticket;
                }
                if (!appInstance && typeof window.appInstance === "string" && window.appInstance.indexOf("/") !== -1) {
                    appInstance = window.appInstance;
                }
                if (!roomName && typeof window.roomNameForMobile === "string" && window.roomNameForMobile) {
                    roomName = window.roomNameForMobile;
                }

                try {
                    var frames = document.querySelectorAll("iframe");
                    for (var i = 0; i < frames.length; i++) {
                        var fr = frames[i];
                        if (!rawSwf && fr.src && looksLikeSwf(fr.src)) {
                            var q = fr.src.indexOf("?");
                            rawSwf = q !== -1 ? fr.src.slice(q + 1) : fr.src;
                        }
                        try {
                            var cw = fr.contentWindow;
                            if (cw) {
                                if (!rawSwf && looksLikeSwf(cw.swfParam)) {
                                    rawSwf = cw.swfParam;
                                }
                                if (!wsUrl && typeof cw.wsConnectionURI === "string" && cw.wsConnectionURI.indexOf("ws") === 0) {
                                    wsUrl = cw.wsConnectionURI;
                                }
                                if (!ticket && typeof cw.ticket === "string" && cw.ticket.length >= 12) {
                                    ticket = cw.ticket;
                                }
                                if (!appInstance && typeof cw.appInstance === "string" && cw.appInstance.indexOf("/") !== -1) {
                                    appInstance = cw.appInstance;
                                }
                                var fs = cw.__lcLiveBootstrap;
                                if (fs) {
                                    if (!ticket && fs.ticket) ticket = fs.ticket;
                                    if (!rtmpUrl && fs.rtmpUrl) rtmpUrl = fs.rtmpUrl;
                                    if (!wsUrl && fs.wsUrl) wsUrl = fs.wsUrl;
                                    if (!swfUrl && fs.swfUrl) swfUrl = fs.swfUrl;
                                    if (!appInstance && fs.appInstance) appInstance = fs.appInstance;
                                    if (!rawSwf && fs.rawSwfParam) rawSwf = fs.rawSwfParam;
                                }
                            }
                            if (!rawSwf && fr.contentDocument && fr.contentDocument.documentElement) {
                                rawSwf = extractSwfFromHtml(fr.contentDocument.documentElement.innerHTML);
                            }
                        } catch (e) {}
                    }
                } catch (e) {}

                if (!rawSwf && typeof performance !== "undefined" && performance.getEntriesByType) {
                    try {
                        var entries = performance.getEntriesByType("resource");
                        for (var r = 0; r < entries.length; r++) {
                            var nm = entries[r] && entries[r].name ? entries[r].name : "";
                            if (looksLikeSwf(nm)) {
                                rawSwf = nm;
                                break;
                            }
                        }
                    } catch (e) {}
                }

                if (!rawSwf && !ticket && document && document.documentElement) {
                    rawSwf = extractSwfFromHtml(document.documentElement.innerHTML);
                }

                try {
                    if (window.__lcLiveBootstrap) {
                        window.__lcLiveBootstrap.ticket = "";
                        delete window.__lcLiveBootstrap;
                    }
                    if (window.top && window.top !== window && window.top.__lcLiveBootstrap) {
                        window.top.__lcLiveBootstrap.ticket = "";
                        delete window.top.__lcLiveBootstrap;
                    }
                } catch (e) {}

                return {
                    wsUrl: wsUrl,
                    rtmpUrl: rtmpUrl,
                    ticket: ticket,
                    appInstance: appInstance,
                    swfUrl: swfUrl,
                    rawSwfParam: rawSwf,
                    originUrl: s.originUrl || (window.location.origin || ""),
                    host: s.host || (window.location.hostname || ""),
                    roomName: roomName || (document.title || "")
                };
            })();
        `
        const expectedHost = root.extractHost(pageUrl !== "" && pageUrl !== "about:blank" ? pageUrl : urlInput.text)
        webView.runJavaScript(js, function(res) {
            const payload = (res && expectedHost !== "" && res.host && res.host.toLowerCase() !== expectedHost)
                ? null
                : res
            // Unload background WebEngineView before opening the native socket so Adobe Connect only sees one active session
            webView.stop()
            webView.url = "about:blank"
            root.pendingBootstrapPayload = payload
            nativeConnectGraceTimer.restart()
        })
    }

    Component.onCompleted: {
        root.componentReady = true
        root.maybeNavigateInitial()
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
                    root.webSession.recordingQueue.notifyBrowserDownloadFailed(qsTr("خطا در بارگذاری انتقال سس"), false)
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
                            titleStr !== "" ? titleStr : qsTr("صفحهٔ HTML به‌جای فایل ZIP"),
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

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Browser navigation toolbar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 50
            color: "#111622"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                spacing: 8

                AppButton {
                    compact: true
                    text: "▶"
                    enabled: webView.canGoBack
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("صفحهٔ قبلی")
                    onClicked: webView.goBack()
                }

                AppButton {
                    compact: true
                    text: "◀"
                    enabled: webView.canGoForward
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("صفحهٔ بعدی")
                    onClicked: webView.goForward()
                }

                AppButton {
                    compact: true
                    text: webView.loading ? "✕" : "↻"
                    ToolTip.visible: hovered
                    ToolTip.text: webView.loading ? qsTr("توقف بارگذاری") : qsTr("بارگذاری مجدد صفحه")
                    onClicked: webView.loading ? webView.stop() : webView.reload()
                }

                ComboBox {
                    id: serverCombo
                    Layout.preferredWidth: 165
                    Layout.preferredHeight: 34
                    visible: root.webSession.serverProfiles.length > 0
                    model: root.webSession.serverProfiles
                    textRole: "name"
                    font.pixelSize: 12
                    currentIndex: {
                        const profiles = root.webSession.serverProfiles
                        const viewUrl = webView.url.toString()
                        const viewOrigin = (viewUrl !== "" && viewUrl !== "about:blank")
                                           ? root.extractOrigin(viewUrl)
                                           : ""
                        const cur = viewOrigin !== "" ? viewOrigin : String(root.webSession.serverBaseUrl || "").toLowerCase()
                        for (let i = 0; i < profiles.length; ++i) {
                            if (String(profiles[i].url || "").toLowerCase() === cur) return i
                        }
                        return -1
                    }

                    background: Rectangle {
                        radius: 8
                        color: serverCombo.hovered ? "#1e293b" : "#151c2c"
                        border.width: 1
                        border.color: serverCombo.activeFocus ? "#3b82f6" : "#243045"
                    }

                    contentItem: Label {
                        leftPadding: 10
                        rightPadding: 24
                        verticalAlignment: Text.AlignVCenter
                        text: serverCombo.currentIndex >= 0 && serverCombo.currentIndex < root.webSession.serverProfiles.length
                              ? root.webSession.serverProfiles[serverCombo.currentIndex].name
                              : qsTr("انتخاب سرور")
                        color: "#e2e8f0"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    popup: Popup {
                        y: serverCombo.height + 4
                        width: Math.max(serverCombo.width, 220)
                        padding: 4
                        background: Rectangle {
                            radius: 8
                            color: "#111622"
                            border.width: 1
                            border.color: "#2563eb"
                        }
                        contentItem: ListView {
                            clip: true
                            implicitHeight: Math.min(contentHeight, 240)
                            model: serverCombo.popup.visible ? serverCombo.delegateModel : null
                        }
                    }

                    delegate: ItemDelegate {
                        id: serverItemDelegate
                        required property var modelData
                        required property int index
                        width: ListView.view ? ListView.view.width : 200
                        highlighted: serverCombo.highlightedIndex === serverItemDelegate.index
                        contentItem: ColumnLayout {
                            spacing: 1
                            Label {
                                text: serverItemDelegate.modelData.name
                                color: "#f1f5f9"
                                font.pixelSize: 12
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Label {
                                text: serverItemDelegate.modelData.url
                                color: "#64748b"
                                font.family: "monospace"
                                font.pixelSize: 10
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        background: Rectangle {
                            radius: 6
                            color: serverItemDelegate.highlighted ? "#1e293b" : "transparent"
                        }
                    }

                    onActivated: (idx) => {
                        if (idx >= 0 && idx < root.webSession.serverProfiles.length) {
                            const chosenUrl = root.webSession.serverProfiles[idx].url
                            root.webSession.selectServerProfile(idx)
                            root.navigateTo(chosenUrl)
                        }
                    }
                }

                // URL bar (strictly LTR)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: false
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: urlInput.activeFocus ? "#3b82f6" : "#243045"

                    TextInput {
                        id: urlInput
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        verticalAlignment: TextInput.AlignVCenter
                        color: "#e2e8f0"
                        selectionColor: "#2563eb"
                        selectedTextColor: "#ffffff"
                        font.family: "monospace"
                        font.pixelSize: 12
                        clip: true
                        text: root.webSession.serverBaseUrl

                        onAccepted: {
                            root.navigateTo(text)
                            urlInput.focus = false
                        }

                        Text {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("آدرس کلاس، سرور یا لینک connectpro:// ...")
                            color: "#64748b"
                            font.pixelSize: 11
                            visible: !urlInput.text && !urlInput.activeFocus
                        }
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    text: qsTr("برو")
                    onClicked: {
                        root.navigateTo(urlInput.text)
                        urlInput.focus = false
                    }
                }

                // Contextual Single-Recording ZIP Download button (syncs session cookies & supports 404 fallback + error reporting)
                AppButton {
                    compact: true
                    primary: true
                    visible: root.currentRecordingUrl !== ""
                    enabled: !root.webSession.downloading
                    text: qsTr("دانلود ZIP همین جلسه")
                    onClicked: {
                        root.webSession.downloadRecordingZip(root.currentRecordingUrl, webView.title)
                    }
                }

                // Contextual Batch Recording Downloader button (lights up on SESS #edList or LMS pages)
                AppButton {
                    compact: true
                    primary: true
                    visible: root.webSession.recordingQueue.totalCount > 0
                    text: root.webSession.recordingQueue.running
                          ? qsTr("صف دانلود (%1/%2)")
                                .arg(root.webSession.recordingQueue.completedCount)
                                .arg(root.webSession.recordingQueue.totalCount)
                          : qsTr("دانلود گروهی (%1 جلسه)").arg(root.webSession.recordingQueue.totalCount)
                    onClicked: root.openBatchDialogRequested()
                }

                // Dual-Mode switch: Web view | Native Live (Beta)
                Rectangle {
                    radius: 8
                    color: "#0b0e14"
                    border.width: 1
                    border.color: "#243045"
                    implicitWidth: modeSwitchRow.implicitWidth + 6
                    implicitHeight: 32

                    RowLayout {
                        id: modeSwitchRow
                        anchors.centerIn: parent
                        spacing: 3

                        AppButton {
                            compact: true
                            primary: !root.nativeLiveMode
                            text: qsTr("نمای وب")
                            onClicked: root.nativeLiveMode = false
                        }

                        AppButton {
                            compact: true
                            primary: root.nativeLiveMode
                            text: qsTr("نمای نیتیو (بتا)")
                            onClicked: root.nativeLiveMode = true
                        }
                    }
                }

                // Session status pill
                Rectangle {
                    radius: 6
                    color: root.webSession.cookieCount > 0 ? "#052e16" : "#1e293b"
                    border.width: 1
                    border.color: root.webSession.cookieCount > 0 ? "#15803d" : "#334155"
                    implicitWidth: sessionLabel.implicitWidth + 16
                    implicitHeight: 28

                    Label {
                        id: sessionLabel
                        anchors.centerIn: parent
                        text: root.webSession.cookieCount > 0
                              ? qsTr("نشست فعال")
                              : qsTr("وارد نشده")
                        color: root.webSession.cookieCount > 0 ? "#4ade80" : "#94a3b8"
                        font.pixelSize: 11
                    }
                }
            }

            // Slim web page load progress bar
            Rectangle {
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                height: 3
                width: webView.loading ? parent.width * (webView.loadProgress / 100.0) : 0
                color: "#3b82f6"
                visible: webView.loading
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: "#1e2636"
            }
        }

        // Dual-Mode viewport: WebEngineView + NativeLivePanel side-by-side (never replacing Web mode)
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            WebEngineView {
                id: webView
                anchors.fill: parent
                visible: !root.nativeLiveMode
                profile: root.webProfile
                backgroundColor: "#0b0e14"
                settings.screenCaptureEnabled: true
                settings.playbackRequiresUserGesture: false

                onUrlChanged: {
                    const urlStr = url.toString()
                    if (urlStr === "" || urlStr === "about:blank") {
                        return
                    }
                    const htmlRetry = root.extractHtmlViewRedirectUrl(urlStr)
                    if (htmlRetry !== "" && htmlRetry !== root.lastAutoHtmlRetryUrl) {
                        root.lastAutoHtmlRetryUrl = htmlRetry
                        root.toastRequested(qsTr("صفحهٔ Flash شناسایی شد — انتقال خودکار به نسخهٔ HTML5..."), false)
                        Qt.callLater(() => { webView.url = htmlRetry })
                        return
                    }
                    if (urlStr.indexOf("/common/meetinghtml/") === -1) {
                        root.lastNonMeetingHtmlUrl = urlStr
                    }
                    if (!urlInput.activeFocus) {
                        urlInput.text = urlStr
                    }
                    const candidateRecUrl = root.computeActiveRoomUrl()
                    root.currentRecordingUrl = root.isAdobeConnectRecordingUrl(candidateRecUrl) ? candidateRecUrl : ""
                    root.webSession.noteVisitedUrl(url)
                }

                onLoadingChanged: (loadRequest) => {
                    if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                        root.webSession.refreshCookiesFromProfile()
                        root.scanPageForRecordings(true)
                    }
                }

                onFeaturePermissionRequested: (securityOrigin, feature) => {
                    const isClassroomMedia =
                        feature === WebEngineView.MediaAudioCapture ||
                        feature === WebEngineView.MediaVideoCapture ||
                        feature === WebEngineView.MediaAudioVideoCapture ||
                        feature === WebEngineView.DesktopVideoCapture ||
                        feature === WebEngineView.DesktopAudioVideoCapture
                    if (!isClassroomMedia) {
                        webView.grantFeaturePermission(securityOrigin, feature, false)
                        return
                    }
                    if (root.isTrustedClassroomOrigin(securityOrigin)) {
                        webView.grantFeaturePermission(securityOrigin, feature, true)
                        return
                    }
                    if (root.pendingFeatureRequest) {
                        root.resolvePendingMediaPermission(false)
                    }
                    root.pendingFeatureRequest = {
                        origin: securityOrigin,
                        feature: feature,
                        host: root.extractHost(securityOrigin.toString()),
                        label: root.featurePermissionLabel(feature)
                    }
                    mediaPermissionDialog.open()
                }

                onJavaScriptDialogRequested: (request) => {
                    request.accepted = true
                    if (request.type === JavaScriptDialogRequest.DialogTypeUnload) {
                        request.dialogAccept()
                        return
                    }
                    if (root.pendingJsDialogRequest) {
                        root.resolvePendingJsDialog(false)
                    }
                    root.pendingJsDialogRequest = request
                    jsDialogInput.text = request.defaultText || ""
                    jsDialog.open()
                }

                onFileDialogRequested: (request) => {
                    request.accepted = true
                    if (root.pendingFileDialogRequest) {
                        root.pendingFileDialogRequest.dialogReject()
                    }
                    root.pendingFileDialogRequest = request
                    if (request.mode === FileDialogRequest.FileModeOpenMultiple) {
                        webFileDialog.fileMode = QtDialogs.FileDialog.OpenFiles
                    } else if (request.mode === FileDialogRequest.FileModeSave) {
                        webFileDialog.fileMode = QtDialogs.FileDialog.SaveFile
                    } else {
                        webFileDialog.fileMode = QtDialogs.FileDialog.OpenFile
                    }
                    webFileDialog.open()
                }

                onNavigationRequested: (request) => {
                    const targetUrl = request.url.toString()
                    const lowerTarget = targetUrl.toLowerCase()
                    if (lowerTarget.startsWith("connectpro://") || lowerTarget.startsWith("adobeconnect://")) {
                        request.reject()
                        Qt.callLater(() => root.navigateTo(targetUrl))
                        return
                    }
                    const htmlRetry = root.extractHtmlViewRedirectUrl(targetUrl)
                    if (htmlRetry !== "" && htmlRetry !== root.lastAutoHtmlRetryUrl) {
                        root.lastAutoHtmlRetryUrl = htmlRetry
                        request.reject()
                        root.toastRequested(qsTr("صفحهٔ Flash شناسایی شد — انتقال خودکار به نسخهٔ HTML5..."), false)
                        Qt.callLater(() => { webView.url = htmlRetry })
                    }
                }

                onNewWindowRequested: (request) => {
                    request.openIn(webView)
                }
            }

            NativeLivePanel {
                id: nativeLivePanel
                anchors.fill: parent
                visible: root.nativeLiveMode
                webSession: root.webSession
                appSettings: root.appSettings
                deepFilterManager: root.deepFilterManager
                currentRoomUrl: root.savedRoomUrl !== ""
                                ? root.savedRoomUrl
                                : root.computeActiveRoomUrl()
                onSwitchToWebModeRequested: root.nativeLiveMode = false
                onConnectRequested: root.queryCapturedLiveBootstrapAndConnect()
                onFreshBootstrapFromWebViewRequested: (roomUrl) => root.fetchFreshBootstrapInWebView(roomUrl)
                onToastRequested: (message, isError) => root.toastRequested(message, isError)
                onRecordingSaved: (zipPath) => root.recordingSaved(zipPath)
                onOpenRecordedZipRequested: (zipPath) => root.openRecordedZipRequested(zipPath)
            }
        }
    }

    Dialog {
        id: mediaPermissionDialog
        parent: root
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 48 : 420, 420)
        modal: true
        closePolicy: Popup.CloseOnEscape
        padding: 18

        background: Rectangle {
            radius: 12
            color: "#111622"
            border.width: 1
            border.color: "#243045"
        }

        contentItem: ColumnLayout {
            spacing: 12

            Label {
                Layout.fillWidth: true
                text: qsTr("درخواست دسترسی %1").arg(root.pendingFeatureRequest ? root.pendingFeatureRequest.label : "")
                color: "#f1f5f9"
                font.pixelSize: 14
                font.bold: true
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("سایت «%1» درخواست دسترسی به %2 دارد. آیا اجازه می‌دهید؟")
                      .arg(root.pendingFeatureRequest ? root.pendingFeatureRequest.host : "")
                      .arg(root.pendingFeatureRequest ? root.pendingFeatureRequest.label : "")
                color: "#cbd5e1"
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    text: qsTr("رد")
                    onClicked: {
                        root.resolvePendingMediaPermission(false)
                        mediaPermissionDialog.close()
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    text: qsTr("اجازه")
                    onClicked: {
                        root.resolvePendingMediaPermission(true)
                        mediaPermissionDialog.close()
                    }
                }
            }
        }

        onClosed: {
            if (root.pendingFeatureRequest) {
                root.resolvePendingMediaPermission(false)
            }
        }
    }

    Dialog {
        id: jsDialog
        parent: root
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 48 : 440, 440)
        modal: true
        closePolicy: Popup.CloseOnEscape
        padding: 18

        background: Rectangle {
            radius: 12
            color: "#111622"
            border.width: 1
            border.color: "#243045"
        }

        contentItem: ColumnLayout {
            spacing: 12

            Label {
                Layout.fillWidth: true
                text: (root.pendingJsDialogRequest && String(root.pendingJsDialogRequest.title || "") !== "")
                      ? String(root.pendingJsDialogRequest.title)
                      : qsTr("پیام صفحهٔ کلاس")
                color: "#f1f5f9"
                font.pixelSize: 14
                font.bold: true
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: root.pendingJsDialogRequest ? String(root.pendingJsDialogRequest.message || "") : ""
                color: "#cbd5e1"
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                visible: root.pendingJsDialogRequest
                         && root.pendingJsDialogRequest.type === JavaScriptDialogRequest.DialogTypePrompt
                radius: 8
                color: "#0b0e14"
                border.width: 1
                border.color: jsDialogInput.activeFocus ? "#3b82f6" : "#243045"

                TextInput {
                    id: jsDialogInput
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: TextInput.AlignVCenter
                    color: "#e2e8f0"
                    font.pixelSize: 12
                    clip: true
                    onAccepted: {
                        root.resolvePendingJsDialog(true)
                        jsDialog.close()
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                AppButton {
                    compact: true
                    visible: root.pendingJsDialogRequest
                             && root.pendingJsDialogRequest.type !== JavaScriptDialogRequest.DialogTypeAlert
                    text: qsTr("انصراف")
                    onClicked: {
                        root.resolvePendingJsDialog(false)
                        jsDialog.close()
                    }
                }

                AppButton {
                    compact: true
                    primary: true
                    text: qsTr("تأیید")
                    onClicked: {
                        root.resolvePendingJsDialog(true)
                        jsDialog.close()
                    }
                }
            }
        }

        onClosed: {
            if (root.pendingJsDialogRequest) {
                root.resolvePendingJsDialog(false)
            }
        }
    }

    QtDialogs.FileDialog {
        id: webFileDialog
        title: qsTr("انتخاب فایل")
        onAccepted: {
            const req = root.pendingFileDialogRequest
            root.pendingFileDialogRequest = null
            if (!req) {
                return
            }
            const paths = []
            if (webFileDialog.fileMode === QtDialogs.FileDialog.OpenFiles && webFileDialog.selectedFiles) {
                for (let i = 0; i < webFileDialog.selectedFiles.length; ++i) {
                    paths.push(root.urlToLocalPath(webFileDialog.selectedFiles[i]))
                }
            } else if (webFileDialog.selectedFile) {
                paths.push(root.urlToLocalPath(webFileDialog.selectedFile))
            }
            if (paths.length > 0) {
                req.dialogAccept(paths)
            } else {
                req.dialogReject()
            }
        }
        onRejected: {
            const req = root.pendingFileDialogRequest
            root.pendingFileDialogRequest = null
            if (req) {
                req.dialogReject()
            }
        }
    }
}
