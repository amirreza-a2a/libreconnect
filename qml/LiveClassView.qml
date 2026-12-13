import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtWebEngine
import LibreConnect

Item {
    id: root

    required property WebSessionManager webSession
    property bool tabActive: false

    signal openBatchDialogRequested()

    property bool initializedOnce: false
    property string currentRecordingUrl: ""

    // Hidden Chromium downloader + SESS -> vc2 SSO bridge state
    // dlMode: "idle" | "download" | "sso"
    property string dlMode: "idle"
    property string pendingDownloadUrl: ""
    property string ssoPortalHost: ""
    property bool ssoReachedTargetHost: false

    function isAdobeConnectRecordingUrl(rawUrl) {
        if (/\/output\/[^\/]+\.zip/i.test(rawUrl)) {
            return false
        }
        return /^https?:\/\/[^\/]+\/p[a-z0-9]{6,20}(\/|\?|$)/i.test(rawUrl)
    }

    function extractHost(rawUrl) {
        const m = String(rawUrl || "").match(/^https?:\/\/([^\/:?#]+)/i)
        return m ? m[1].toLowerCase() : ""
    }

    function navigateTo(rawUrl) {
        let target = rawUrl.trim()
        if (target === "") {
            return
        }
        if (!target.startsWith("http://") && !target.startsWith("https://")) {
            target = "https://" + target
        }
        webView.url = target
    }

    function resetHiddenDownloader() {
        root.dlMode = "idle"
        root.pendingDownloadUrl = ""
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
                    var m = raw.match(/https?:\\/\\/[^'"\\s)\\?]+\\/p[a-z0-9]{6,20}\\/?/i);
                    return m ? m[0] : "";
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
                        var rawAttr = (els[j].getAttribute("href") || "") + " " + (els[j].getAttribute("onclick") || "");
                        var u = extractUrl(rawAttr);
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
                root.resetHiddenDownloader()
                root.webSession.recordingQueue.notifyBrowserDownloadFailed(qsTr("خطا در دریافت پاسخ سرور"), false)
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

    onTabActiveChanged: {
        if (tabActive && !initializedOnce) {
            initializedOnce = true
            navigateTo(webSession.serverBaseUrl)
        }
    }

    WebEngineProfile {
        id: persistentProfile
        storageName: "LibreConnectProfile"
        offTheRecord: false
        httpCacheType: WebEngineProfile.DiskHttpCache
        persistentCookiesPolicy: WebEngineProfile.ForcePersistentCookies

        onDownloadRequested: (download) => {
            if (root.webSession.recordingQueue.tryHandleWebDownload(download)) {
                root.dlMode = "idle"
                ssoTimeoutTimer.stop()
                ssoCookieFlushTimer.stop()
                dlFailGraceTimer.stop()
                return
            }
            root.webSession.handleWebDownload(download)
        }

        Component.onCompleted: {
            root.webSession.attachProfile(persistentProfile)
        }
    }

    // Hidden muted Chromium view sharing persistentProfile for native ZIP downloads & SESS SSO
    WebEngineView {
        id: ssoWebView
        visible: false
        width: 1
        height: 1
        audioMuted: true
        profile: persistentProfile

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
                    ssoWebView.runJavaScript("document.title || ''", function(pageTitle) {
                        if (root.dlMode !== "download") {
                            return
                        }
                        const titleStr = String(pageTitle || "").trim()
                        root.resetHiddenDownloader()
                        root.webSession.recordingQueue.notifyBrowserDownloadFailed(
                            titleStr !== "" ? titleStr : qsTr("صفحهٔ HTML به‌جای فایل ZIP"),
                            true
                        )
                    })
                } else if (loadRequest.status === WebEngineView.LoadFailedStatus) {
                    // Note: Chromium emits LoadFailedStatus (ERR_ABORTED) right when a navigation turns into a download;
                    // if onDownloadRequested already claimed it, dlMode is now "idle" so this is safely ignored!
                    if (root.dlMode === "download") {
                        dlFailGraceTimer.restart()
                    }
                }
            }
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

                AppButton {
                    compact: true
                    text: qsTr("پورتال سس")
                    onClicked: root.navigateTo("https://sess.shirazu.ac.ir/")
                }

                AppButton {
                    compact: true
                    text: qsTr("سرور کلاس")
                    onClicked: root.navigateTo(root.webSession.serverBaseUrl)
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

                // Contextual Single-Recording ZIP Download button (uses native Chromium download)
                AppButton {
                    compact: true
                    primary: true
                    visible: root.currentRecordingUrl !== ""
                    enabled: !root.webSession.downloading
                    text: qsTr("دانلود ZIP همین جلسه")
                    onClicked: {
                        const dlUrl = root.webSession.recordingQueue.buildZipDownloadUrlString(root.currentRecordingUrl)
                        if (dlUrl !== "") {
                            root.dlMode = "idle"
                            ssoWebView.url = dlUrl
                        }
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

        // Chromium WebEngineView
        WebEngineView {
            id: webView
            Layout.fillWidth: true
            Layout.fillHeight: true
            profile: persistentProfile
            backgroundColor: "#0b0e14"

            onUrlChanged: {
                const urlStr = url.toString()
                if (urlStr !== "" && !urlInput.activeFocus) {
                    urlInput.text = urlStr
                }
                root.currentRecordingUrl = root.isAdobeConnectRecordingUrl(urlStr) ? urlStr : ""
                root.webSession.noteVisitedUrl(url)
            }

            onLoadingChanged: (loadRequest) => {
                if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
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
                webView.grantFeaturePermission(securityOrigin, feature, isClassroomMedia)
            }

            onNewWindowRequested: (request) => {
                request.openIn(webView)
            }
        }
    }
}
