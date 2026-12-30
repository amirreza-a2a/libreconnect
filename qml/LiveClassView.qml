import QtQuick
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
    property string initialExternalRawUrl: ""
    property bool componentReady: false
    property bool initializedOnce: false
    property string currentRecordingUrl: ""
    property string transientSessionUrl: ""
    property bool nativeLiveMode: false
    property string lastAutoHtmlRetryUrl: ""
    property string savedRoomUrl: ""
    property string lastNonMeetingHtmlUrl: ""
    property var pendingBootstrapPayload: null
    property var grantedMediaOrigins: ({})

    signal openBatchDialogRequested()
    signal externalUrlConsumed()
    signal toastRequested(string message, bool isError)
    signal recordingSaved(string zipPath)
    signal openRecordedZipRequested(string zipPath)

    function featurePermissionLabel(feature) {
        if (feature === WebEngineView.MediaAudioCapture) {
            return qsTr("Microphone")
        }
        if (feature === WebEngineView.MediaVideoCapture) {
            return qsTr("Webcam")
        }
        if (feature === WebEngineView.MediaAudioVideoCapture) {
            return qsTr("Microphone and webcam")
        }
        if (feature === WebEngineView.DesktopVideoCapture || feature === WebEngineView.DesktopAudioVideoCapture) {
            return qsTr("Screen sharing")
        }
        return qsTr("Media access")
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

    function isValidSessionTokenValue(rawTok) {
        let tok = String(rawTok || "")
        try {
            tok = decodeURIComponent(tok)
        } catch (e) {
            return false
        }
        tok = tok.trim()
        if (tok.length < 4 || tok.length > 512) {
            return false
        }
        return /^[\x21-\x7E]+$/.test(tok) && !/[;,"\\]/.test(tok)
    }

    function extractNormalizedOriginAndPath(rawUrl) {
        const s = String(rawUrl || "").trim()
        const m = s.match(/^(https?):\/\/([^\/?#]+)([^?#]*)/i)
        if (!m) {
            return ""
        }
        const scheme = m[1].toLowerCase()
        let hostPort = m[2].toLowerCase()
        if (scheme === "https" && hostPort.endsWith(":443")) {
            hostPort = hostPort.slice(0, -4)
        } else if (scheme === "http" && hostPort.endsWith(":80")) {
            hostPort = hostPort.slice(0, -3)
        }
        let path = m[3] || "/"
        if (path.length > 1 && path.endsWith("/")) {
            path = path.slice(0, -1)
        }
        return scheme + "://" + hostPort + path
    }

    function rememberTransientSessionUrl(rawUrl, fallbackRoomUrl) {
        const raw = String(rawUrl || "").trim().split("#")[0]
        const room = String(fallbackRoomUrl || "").trim().split("#")[0]
        if (raw === "" || !/[?&](?:session|breezesession)=/i.test(raw)) {
            root.transientSessionUrl = ""
            return
        }
        let candidate = raw
        if (/^(?:connectpro|adobeconnect):\/\//i.test(candidate) && room !== "") {
            const tokMatch = raw.match(/[?&](session|breezesession)=([^&#]+)/i)
            if (!tokMatch || !root.isValidSessionTokenValue(tokMatch[2])) {
                root.transientSessionUrl = ""
                return
            }
            const sep = room.indexOf("?") >= 0 ? "&" : "?"
            candidate = room + sep + tokMatch[1] + "=" + tokMatch[2]
        } else if (!/^https?:\/\//i.test(candidate)) {
            candidate = (room.startsWith("http://") ? "http://" : "https://") + candidate
        }
        root.transientSessionUrl = root.isAdobeConnectRecordingUrl(candidate) ? candidate : ""
    }

    function effectiveRecordingCandidateUrl(activeUrl) {
        const activeKey = root.extractNormalizedOriginAndPath(activeUrl)
        if (root.transientSessionUrl !== ""
            && activeKey !== ""
            && root.extractNormalizedOriginAndPath(root.transientSessionUrl) === activeKey) {
            return root.transientSessionUrl
        }
        return activeUrl
    }

    function openExternalRoomUrl(roomUrl, rawSessionUrl) {
        const clean = String(roomUrl || "").trim()
        if (clean === "") {
            return
        }
        root.rememberTransientSessionUrl(rawSessionUrl, clean)
        root.initializedOnce = true
        webView.url = clean
    }

    function maybeNavigateInitial() {
        if (root.componentReady && root.tabActive && !root.initializedOnce) {
            root.initializedOnce = true
            if (root.initialExternalUrl !== "") {
                const target = root.initialExternalUrl
                const rawTarget = root.initialExternalRawUrl
                root.externalUrlConsumed()
                root.rememberTransientSessionUrl(rawTarget, target)
                webView.url = target
            } else {
                root.navigateTo(root.webSession.serverBaseUrl)
            }
        }
    }

    function onQueueDownloadClaimed() {
        hiddenBridge.onQueueDownloadClaimed()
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
        const m = s.match(/^(https?:\/\/[^\/]+)\/system\/get-player\?([^#]*)/i)
        if (!m) {
            return ""
        }
        const origin = m[1]
        const outerQuery = m[2]
        const urlPathMatch = outerQuery.match(/(?:^|&)urlPath=([^&]+)/i)
        if (!urlPathMatch) {
            return ""
        }
        let roomPath = ""
        try {
            roomPath = decodeURIComponent(urlPathMatch[1])
        } catch (e) {
            roomPath = urlPathMatch[1]
        }
        roomPath = roomPath.trim()
        if (roomPath === "") {
            return ""
        }
        if (!roomPath.startsWith("/")) {
            roomPath = "/" + roomPath
        }
        let out = origin + roomPath
        if (!/[?&]html-view=/i.test(out)) {
            out += (out.indexOf("?") >= 0 ? "&" : "?") + "html-view=true"
        }
        if (!/[?&](?:session|breezesession)=/i.test(out)) {
            const sessMatch = outerQuery.match(/(?:^|&)((?:session|breezesession)=[^&]+)/i)
            if (sessMatch) {
                out += (out.indexOf("?") >= 0 ? "&" : "?") + sessMatch[1]
            }
        }
        return out
    }

    function navigateTo(rawUrl) {
        const target = String(rawUrl || "").trim()
        if (target === "") {
            return
        }
        root.lastAutoHtmlRetryUrl = ""
        const res = root.webSession.resolveAndPrepareUrl(target)
        if (!res || !res.valid) {
            root.toastRequested(res && res.error ? res.error : qsTr("The entered URL is invalid."), true)
            return
        }
        if (res.injectedSession) {
            root.toastRequested(qsTr("Injected %1 session from connectpro:// link.").arg(res.host), false)
        }
        root.rememberTransientSessionUrl(target, res.roomUrl)
        webView.url = res.roomUrl
    }

    function scanPageForRecordings(scheduleDelayedRetry) {
        const sessionFallbackPrefix = JSON.stringify(qsTr("Session") + " ")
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
                function keepSafeQueryParams(urlStr) {
                    if (!urlStr) return "";
                    var noHash = urlStr.split("#")[0];
                    var qIdx = noHash.indexOf("?");
                    if (qIdx === -1) return noHash;
                    var base = noHash.slice(0, qIdx);
                    var parts = noHash.slice(qIdx + 1).split("&");
                    var kept = [];
                    for (var k = 0; k < parts.length; k++) {
                        var p = parts[k];
                        if (!p) continue;
                        var eq = p.indexOf("=");
                        var key = (eq >= 0 ? p.slice(0, eq) : p).toLowerCase();
                        if (key === "session" || key === "breezesession" || key === "pbmode") {
                            kept.push(p);
                        }
                    }
                    return kept.length > 0 ? (base + "?" + kept.join("&")) : base;
                }
                function isSafeSingleSegment(seg) {
                    if (!seg || seg.length > 64 || !/^[A-Za-z0-9][A-Za-z0-9._-]{1,63}$/.test(seg)) return false;
                    var lower = seg.toLowerCase();
                    if (/\\.(?:php|aspx|ashx|jsp|jspx|html|htm|js|css|png|jpg|jpeg|gif|svg|pdf|zip)$/.test(lower)) return false;
                    var banned = {
                        output:1, default:1, login:1, logout:1, index:1, source:1, list:1, view:1,
                        edit:1, new:1, create:1, dashboard:1, home:1, settings:1, help:1, search:1,
                        all:1, calendar:1, users:1, courses:1, profile:1, admin:1, error:1,
                        ac:1, vc:1, adobeconnect:1, connect:1, breeze:1,
                        recording:1, recordings:1, record:1, rec:1, meeting:1, meetings:1, meet:1,
                        room:1, rooms:1, class:1, classes:1, session:1, sessions:1, playback:1, archive:1,
                        system:1, common:1, api:1, app:1, servlet:1, static:1, assets:1
                    };
                    return !banned[lower] && !/^_a\\d*$/i.test(lower);
                }
                function isAdobeHostPrefix(host) {
                    var first = (host || "").toLowerCase().split(".")[0];
                    return /^(?:vc|ac|connect|adobeconnect|breeze)\\d*$/.test(first);
                }
                function isAllLetterAdobeSlug(seg) {
                    if (!/^p[a-z]{10,12}$/i.test(seg || "")) return false;
                    var common = {
                        participant:1, participants:1, permissions:1, preferences:1,
                        presentation:1, presentations:1, programming:1, publication:1,
                        publications:1, proceedings:1, performance:1, placeholder:1,
                        partnership:1, partnerships:1, prerecorded:1
                    };
                    return !common[seg.toLowerCase()];
                }
                function isValidSessionTokenValue(rawTok) {
                    var tok = String(rawTok || "");
                    try { tok = decodeURIComponent(tok); } catch (e) { return false; }
                    tok = tok.trim();
                    if (tok.length < 4 || tok.length > 512) return false;
                    return /^[\\x21-\\x7E]+$/.test(tok) && !/[;,"\\\\]/.test(tok);
                }
                function hasSingleSegmentSessionSignal(host, queryStr) {
                    if (!queryStr) return false;
                    var hasHtmlView = /(?:^|&)html-view=/i.test(queryStr);
                    var hasPbMode = /(?:^|&)pbmode=/i.test(queryStr);
                    if (hasHtmlView && !hasPbMode) return false;
                    if (hasPbMode) return true;
                    var bm = queryStr.match(/(?:^|&)breezesession=([^&#\\s]+)/i);
                    if (bm && isValidSessionTokenValue(bm[1])) return true;
                    var sm = queryStr.match(/(?:^|&)session=([^&#\\s]+)/i);
                    if (sm && isValidSessionTokenValue(sm[1])) {
                        var decodedTok = sm[1];
                        try { decodedTok = decodeURIComponent(decodedTok).trim(); } catch (e) {}
                        if (/^breez/i.test(decodedTok) || isAdobeHostPrefix(host)) return true;
                    }
                    return false;
                }
                function isGenericAnchorText(t) {
                    var c = clean(t).replace(/\\u064a/g, "ی").replace(/\\u0643/g, "ک");
                    if (!c) return true;
                    var stripped = c.replace(/[\\s\\-–—:|\\/\\\\.,;!?()\\[\\]{}<>«»"'•·►▶◀◄→←↓↑✓✔✕✖×+★☆🔗🎬🎥📹📺]+/g, "");
                    if (!stripped) return true;
                    return /^(?:view|play|watch|open|join|download|link|مشاهده|پخش|ورود|دانلود|لینک)$/i.test(stripped);
                }
                var dateRe = /(?:[0-9۰-۹٠-٩]{4}[\\/\\-][0-9۰-۹٠-٩]{1,2}[\\/\\-][0-9۰-۹٠-٩]{1,2}|[0-9۰-۹٠-٩]{1,2}[\\/\\-][0-9۰-۹٠-٩]{1,2}[\\/\\-][0-9۰-۹٠-٩]{4})/;
                var timeRe = /[0-9۰-۹٠-٩]{1,2}:[0-9۰-۹٠-٩]{2}(?::[0-9۰-۹٠-٩]{2})?/;
                var dateReG = new RegExp(dateRe.source, "g");
                var timeReG = new RegExp(timeRe.source, "g");
                function extractUrl(raw) {
                    if (!raw) return "";
                    if (/\\/_a\\d*\\//i.test(raw) || /\\/mod\\/adobeconnect\\//i.test(raw) || /\\/mod\\/onlineclass\\//i.test(raw) || /\\.php(?:[\\/?#]|$)/i.test(raw)) return "";
                    var mOut = raw.match(/https?:\\/\\/[^'"\\s\\?#)]+\\/output\\/[^'"\\s\\?#)]+\\.zip(?:\\?[^'"\\s#)]*)?/i);
                    if (mOut) return keepSafeQueryParams(mOut[0]);
                    var mSlug = raw.match(/https?:\\/\\/[^'"\\s\\?#)]+\\/p(?=[a-z0-9]{6,20}(?:\\/|\\?|#|$))[a-z0-9]*\\d[a-z0-9]*\\/?(?:\\?[^'"\\s#)]*)?/i);
                    if (mSlug) return keepSafeQueryParams(mSlug[0]);
                    var mAlphaSlug = raw.match(/https?:\\/\\/([^\\/'"\\s\\?#):]+(?::\\d+)?)(?:\\/[^'"\\s\\?#)]+)?\\/(p[a-z]{10,12})(?:\\/(?:output|default|index|launcher))?\\/?(?:\\?[^'"\\s#)]*)?(?=[\\s'"\\)?#]|$)/i);
                    if (mAlphaSlug) {
                        var aHost = mAlphaSlug[1].split(":")[0];
                        if (!/^(?:sess|lms|golestan|elearn|moodle|sso|cas|auth)\\d*$/i.test(aHost.split(".")[0])
                            && isAllLetterAdobeSlug(mAlphaSlug[2])) {
                            return keepSafeQueryParams(mAlphaSlug[0]);
                        }
                    }
                    var mMarker = raw.match(/https?:\\/\\/[^'"\\s\\?#)]+\\/(?:recording|recordings|record|rec|meeting|meetings|meet|room|rooms|class|classes|session|sessions|playback|archive)\\/[a-z0-9][a-z0-9._-]{1,63}(?:\\/(?:output|default|index|launcher))?\\/?(?:\\?[^'"\\s#)]*)?(?=[\\s'"\\)?#]|$)/i);
                    if (mMarker) return keepSafeQueryParams(mMarker[0]);
                    var mSingle = raw.match(/https?:\\/\\/([^\\/'"\\s\\?#):]+(?::\\d+)?)\\/([a-z0-9][a-z0-9._-]{1,63})\\/?\\?([^'"\\s#)]+)/i);
                    if (mSingle) {
                        var sHost = mSingle[1].split(":")[0];
                        var sSeg = mSingle[2];
                        var sQuery = mSingle[3];
                        if (!/^(?:sess|lms|golestan|elearn|moodle|sso|cas|auth)\\d*$/i.test(sHost.split(".")[0])
                            && isSafeSingleSegment(sSeg)
                            && hasSingleSegmentSessionSignal(sHost, sQuery)) {
                            return keepSafeQueryParams(mSingle[0]);
                        }
                    }
                    var mRel = raw.match(/['"](\\/(?:[^'"\\s\\?#)]+\\/)?(?:p(?=[a-z0-9]{6,20}(?:\\/|\\?|#|$))[a-z0-9]*\\d[a-z0-9]*\\/?|output\\/[^'"\\s\\?#)]+\\.zip)(?:\\?[^'"\\s#)]*)?)(?:#[^'"\\s)]*)?['"]/i);
                    if (mRel) {
                        try { return keepSafeQueryParams(new URL(mRel[1], window.location.href).href); } catch (e) {}
                    }
                    var mRelAlpha = raw.match(/['"](\\/(?:[^'"\\s\\?#)]+\\/)?(p[a-z]{10,12})(?:\\/(?:output|default|index|launcher))?\\/?(?:\\?[^'"\\s#)]*)?)(?:#[^'"\\s)]*)?['"]/i);
                    if (mRelAlpha
                        && !/^(?:sess|lms|golestan|elearn|moodle|sso|cas|auth)\\d*$/i.test((window.location.hostname || "").split(".")[0])
                        && isAllLetterAdobeSlug(mRelAlpha[2])) {
                        try { return keepSafeQueryParams(new URL(mRelAlpha[1], window.location.href).href); } catch (e) {}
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
                            var title = clean(els[j].textContent);
                            var date = "";
                            var time = "";
                            var bestTitle = "";
                            var tr = els[j].closest ? els[j].closest("tr") : null;
                            if (tr) {
                                var cells = tr.querySelectorAll("td, th");
                                for (var ci = 0; ci < cells.length; ci++) {
                                    var ct = clean(cells[ci].textContent);
                                    if (!ct || isGenericAnchorText(ct) || /^[0-9۰-۹٠-٩]{1,3}$/.test(ct)) {
                                        continue;
                                    }
                                    var dm = ct.match(dateRe);
                                    var tm = ct.match(timeRe);
                                    if (dm && !date) {
                                        date = dm[0];
                                    }
                                    if (tm && !time && ct.length <= 24) {
                                        time = tm[0];
                                    }
                                    var strippedDt = ct.replace(dateReG, "").replace(timeReG, "").replace(/[\\s\\-–—:|\\/\\\\.,]+/g, "");
                                    if (!strippedDt) {
                                        continue;
                                    }
                                    if (isGenericAnchorText(title) && !bestTitle) {
                                        bestTitle = ct;
                                    }
                                }
                                if (isGenericAnchorText(title) && bestTitle) {
                                    title = bestTitle;
                                }
                            }
                            if (!title || isGenericAnchorText(title)) {
                                title = ${sessionFallbackPrefix} + idx;
                            }
                            result.sessions.push({
                                rowNumber: String(idx),
                                date: date,
                                time: time,
                                title: title,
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
        return String(toolbar.urlInputText || "").trim()
    }

    function queryCapturedLiveBootstrapAndConnect() {
        hiddenBridge.cancelPendingWebBootstrapFetch()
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
        const expectedHost = root.extractHost(pageUrl !== "" && pageUrl !== "about:blank" ? pageUrl : toolbar.urlInputText)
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
            hiddenBridge.cancelPendingWebBootstrapFetch()
            root.pendingBootstrapPayload = null
            nativeLivePanel.disconnectRoom()
            returnToWebTimer.restart()
        }
    }

    Component.onCompleted: {
        root.componentReady = true
        root.maybeNavigateInitial()
    }

    Timer {
        id: delayedScanTimer
        interval: 900
        repeat: false
        onTriggered: root.scanPageForRecordings(false)
    }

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

    LiveHiddenBridge {
        id: hiddenBridge
        webSession: root.webSession
        webProfile: root.webProfile
        mainWebView: webView
        onWebBootstrapFallbackCompleted: (htmlBody, finalUrl, roomUrl) => {
            nativeLivePanel.completeWebViewBootstrapFallback(htmlBody, finalUrl, roomUrl)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        LiveClassToolbar {
            id: toolbar
            webSession: root.webSession
            canGoBack: webView.canGoBack
            canGoForward: webView.canGoForward
            loading: webView.loading
            loadProgress: webView.loadProgress
            currentWebUrl: webView.url.toString()
            currentRecordingUrl: root.currentRecordingUrl
            nativeLiveMode: root.nativeLiveMode
            onGoBackRequested: webView.goBack()
            onGoForwardRequested: webView.goForward()
            onReloadOrStopRequested: webView.loading ? webView.stop() : webView.reload()
            onNavigateRequested: (url) => root.navigateTo(url)
            onDownloadCurrentRecordingRequested: {
                root.webSession.downloadRecordingZip(root.currentRecordingUrl, webView.title)
            }
            onOpenBatchDialogRequested: root.openBatchDialogRequested()
            onNativeLiveModeRequested: (enabled) => root.nativeLiveMode = enabled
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
                        root.toastRequested(qsTr("Flash page detected. Switching to HTML5 automatically..."), false)
                        Qt.callLater(() => { webView.url = htmlRetry })
                        return
                    }
                    if (urlStr.indexOf("/common/meetinghtml/") === -1) {
                        root.lastNonMeetingHtmlUrl = urlStr
                        if (/[?&](?:session|breezesession)=/i.test(urlStr)) {
                            root.transientSessionUrl = ""
                        } else if (root.transientSessionUrl !== ""
                                   && root.extractNormalizedOriginAndPath(urlStr)
                                      !== root.extractNormalizedOriginAndPath(root.transientSessionUrl)) {
                            root.transientSessionUrl = ""
                        }
                    }
                    toolbar.setUrlTextIfUnfocused(urlStr)
                    const candidateRecUrl = root.effectiveRecordingCandidateUrl(root.computeActiveRoomUrl())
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
                    webDialogs.openMediaPermission(
                        securityOrigin,
                        feature,
                        root.extractHost(securityOrigin.toString()),
                        root.featurePermissionLabel(feature)
                    )
                }

                onJavaScriptDialogRequested: (request) => {
                    request.accepted = true
                    if (request.type === JavaScriptDialogRequest.DialogTypeUnload) {
                        request.dialogAccept()
                        return
                    }
                    webDialogs.openJsDialog(
                        request,
                        request.type === JavaScriptDialogRequest.DialogTypePrompt,
                        request.type === JavaScriptDialogRequest.DialogTypeAlert
                    )
                }

                onFileDialogRequested: (request) => {
                    request.accepted = true
                    let mode = "open"
                    if (request.mode === FileDialogRequest.FileModeOpenMultiple) {
                        mode = "openMultiple"
                    } else if (request.mode === FileDialogRequest.FileModeSave) {
                        mode = "save"
                    }
                    webDialogs.openFileDialog(request, mode)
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
                        root.toastRequested(qsTr("Flash page detected. Switching to HTML5 automatically..."), false)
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
                onFreshBootstrapFromWebViewRequested: (roomUrl) => hiddenBridge.fetchFreshBootstrapInWebView(roomUrl)
                onToastRequested: (message, isError) => root.toastRequested(message, isError)
                onRecordingSaved: (zipPath) => root.recordingSaved(zipPath)
                onOpenRecordedZipRequested: (zipPath) => root.openRecordedZipRequested(zipPath)
            }
        }
    }

    LiveWebDialogs {
        id: webDialogs
        anchors.fill: parent
        onMediaPermissionResolved: (origin, feature, allow) => {
            if (allow) {
                const next = Object.assign({}, root.grantedMediaOrigins || {})
                next[String(origin)] = true
                root.grantedMediaOrigins = next
            }
            webView.grantFeaturePermission(origin, feature, Boolean(allow))
        }
    }
}
