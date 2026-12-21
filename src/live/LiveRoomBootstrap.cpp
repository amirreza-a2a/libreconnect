#include "LiveRoomBootstrap.h"
#include "FormatUtils.h"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace LibreConnect {

namespace {

QString firstCapture(const QString &text, const QString &pattern)
{
    const QRegularExpression re(pattern, QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(text);
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

QString unescapeJsString(QString s)
{
    s.replace(QStringLiteral("\\/"), QStringLiteral("/"));
    s.replace(QStringLiteral("\\u002F"), QStringLiteral("/"));
    s.replace(QStringLiteral("\\u002f"), QStringLiteral("/"));
    s.replace(QStringLiteral("\\u0026"), QStringLiteral("&"));
    s.replace(QStringLiteral("\\x26"), QStringLiteral("&"));
    s.replace(QStringLiteral("\\u003d"), QStringLiteral("="));
    s.replace(QStringLiteral("\\u003D"), QStringLiteral("="));
    s.replace(QStringLiteral("\\x3d"), QStringLiteral("="));
    s.replace(QStringLiteral("\\x3D"), QStringLiteral("="));
    s.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return s;
}

QString defaultWsUrl(const QString &originUrl, const QString &host)
{
    const QUrl origin(originUrl);
    const bool isHttps = origin.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0;
    return QStringLiteral("%1://%2:%3/")
        .arg(isHttps ? QStringLiteral("wss") : QStringLiteral("ws"),
             host,
             isHttps ? QStringLiteral("1443") : QStringLiteral("1935"));
}

QHash<QString, QString> parseKeyValuePairs(const QString &query)
{
    QHash<QString, QString> map;
    const QStringList parts = query.split(QRegularExpression(QStringLiteral("[&;]")), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const qsizetype eq = part.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        const QString key = QUrl::fromPercentEncoding(part.left(eq).toUtf8()).trimmed();
        QString val = part.mid(eq + 1);
        val.replace(QLatin1Char('+'), QLatin1Char(' '));
        val = QUrl::fromPercentEncoding(val.toUtf8()).trimmed();
        if (!key.isEmpty() && !val.isEmpty()) {
            map.insert(key, val);
        }
    }
    return map;
}

void pickProtoPort(const QString &rawList,
                   const QStringList &preferredProtos,
                   QString &outProto,
                   QString &outPort)
{
    const QStringList entries = rawList.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &pref : preferredProtos) {
        for (const QString &entry : entries) {
            const QStringList pp = entry.trimmed().split(QLatin1Char(':'));
            if (!pp.isEmpty() && pp.at(0).compare(pref, Qt::CaseInsensitive) == 0) {
                outProto = pp.at(0).toLower();
                outPort = pp.size() > 1 ? pp.at(1).trimmed() : QString();
                return;
            }
        }
    }
    if (!entries.isEmpty()) {
        const QStringList pp = entries.constFirst().trimmed().split(QLatin1Char(':'));
        if (!pp.isEmpty()) {
            outProto = pp.at(0).toLower();
            outPort = pp.size() > 1 ? pp.at(1).trimmed() : QString();
        }
    }
}

QString firstCommaItem(const QString &rawList)
{
    const QStringList items = rawList.split(QLatin1Char(','), Qt::SkipEmptyParts);
    return items.isEmpty() ? QString() : items.constFirst().trimmed();
}

void extractAccountAndSco(const QString &appInstance, QString &accountId, QString &roomScoId)
{
    const QStringList parts = appInstance.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.size() >= 2) {
        if (accountId.isEmpty()) {
            accountId = parts.at(0).trimmed();
        }
        if (roomScoId.isEmpty()) {
            roomScoId = parts.at(1).trimmed();
        }
    }
}

bool looksLikeLoginPage(const QString &htmlBody, const QString &finalUrl, const QString &expectedHost)
{
    if (finalUrl.contains(QStringLiteral("/system/login"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/cas/login"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/cas/"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/login/index.php"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/saml/"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/oauth2/"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/openid-connect/"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/auth/realms/"), Qt::CaseInsensitive)
        || finalUrl.contains(QStringLiteral("/sso/"), Qt::CaseInsensitive)) {
        return true;
    }
    if (!finalUrl.isEmpty() && !expectedHost.isEmpty()) {
        const QString finalHost = QUrl(finalUrl).host().trimmed().toLower();
        if (!finalHost.isEmpty()
            && finalHost.compare(expectedHost, Qt::CaseInsensitive) != 0
            && (finalHost.contains(QLatin1String("sso"))
                || finalHost.contains(QLatin1String("cas"))
                || finalHost.contains(QLatin1String("auth"))
                || finalHost.contains(QLatin1String("login"))
                || finalHost.contains(QLatin1String("sess")))) {
            return true;
        }
    }
    if (htmlBody.contains(QStringLiteral("<title>Adobe Connect Login</title>"), Qt::CaseInsensitive)
        || htmlBody.contains(QStringLiteral("Adobe Connect Central Login"), Qt::CaseInsensitive)) {
        return true;
    }
    const bool hasBootstrapMarkers = htmlBody.contains(QStringLiteral("swfParam"), Qt::CaseInsensitive)
        || htmlBody.contains(QStringLiteral("shell.swf"), Qt::CaseInsensitive)
        || htmlBody.contains(QStringLiteral("meetinghtml"), Qt::CaseInsensitive);
    static const QRegularExpression pwdInputRe(
        QStringLiteral(R"(type\s*=\s*["']?password\b)"),
        QRegularExpression::CaseInsensitiveOption);
    if (!hasBootstrapMarkers
        && (htmlBody.contains(QStringLiteral("/system/login"), Qt::CaseInsensitive)
            || htmlBody.contains(QStringLiteral("SAMLRequest"), Qt::CaseInsensitive)
            || htmlBody.contains(QStringLiteral("SAMLResponse"), Qt::CaseInsensitive)
            || pwdInputRe.match(htmlBody).hasMatch())) {
        return true;
    }
    return false;
}

} // namespace

QString LiveRoomBootstrap::defaultChromeUserAgent()
{
    return QStringLiteral(
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
        "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
}

QString LiveRoomBootstrap::observerScriptSource()
{
    const bool liveDebug = qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
    QString script = QString::fromUtf8(R"LC_JS(
(function() {
    if (window.__lcObserverInstalled) return;
    window.__lcObserverInstalled = true;

    function getStore() {
        var href = (window.location && window.location.href) ? window.location.href : "";
        try {
            if (window.top && window.top.location && window.top.location.origin === window.location.origin) {
                var topHref = window.top.location.href || href;
                if (!window.top.__lcLiveBootstrap || window.top.__lcLiveBootstrap.__pageHref !== topHref) {
                    window.top.__lcLiveBootstrap = { __pageHref: topHref };
                }
                return window.top.__lcLiveBootstrap;
            }
        } catch (e) {}
        if (!window.__lcLiveBootstrap || window.__lcLiveBootstrap.__pageHref !== href) {
            window.__lcLiveBootstrap = { __pageHref: href };
        }
        return window.__lcLiveBootstrap;
    }

    function record(patch) {
        if (!patch) return;
        var s = getStore();
        for (var k in patch) {
            if (Object.prototype.hasOwnProperty.call(patch, k) && patch[k]) {
                s[k] = patch[k];
            }
        }
        s.originUrl = s.originUrl || (window.location.origin || "");
        s.host = s.host || (window.location.hostname || "");
        if (window.roomNameForMobile && typeof window.roomNameForMobile === "string") {
            s.roomName = window.roomNameForMobile;
        } else if (document && document.title && !s.roomName) {
            s.roomName = document.title;
        }
        try {
            if (window.top && window.top !== window && window.top.postMessage) {
                window.top.postMessage({ __lcLiveBootstrapPatch: patch, __lcOrigin: window.location.origin }, "*");
            }
        } catch (e) {}
    }

    if (window.top === window && window.addEventListener) {
        window.addEventListener("message", function(ev) {
            try {
                if (ev && ev.data && ev.data.__lcLiveBootstrapPatch) {
                    if (!ev.data.__lcOrigin || ev.data.__lcOrigin === window.location.origin) {
                        record(ev.data.__lcLiveBootstrapPatch);
                    }
                }
            } catch (e) {}
        });
    }

    function looksLikeSwfParam(val) {
        return typeof val === "string" && (val.indexOf("swfUrl=") !== -1
            || val.indexOf("shell.swf") !== -1
            || (val.indexOf("ticket=") !== -1 && (val.indexOf("appInstance=") !== -1 || val.indexOf("origins=") !== -1)));
    }

    function scanSwfGlobals() {
        try {
            var sp = "";
            if (looksLikeSwfParam(window.swfParam)) {
                sp = window.swfParam;
            } else if (window.location && looksLikeSwfParam(window.location.search)) {
                sp = window.location.search.replace(/^\?/, "");
            } else {
                try {
                    if (window.parent && looksLikeSwfParam(window.parent.swfParam)) {
                        sp = window.parent.swfParam;
                    }
                } catch (e) {}
            }
            if (sp) {
                record({ rawSwfParam: sp });
            }
            if (typeof window.wsConnectionURI === "string" && window.wsConnectionURI.indexOf("ws") === 0) {
                record({ wsUrl: window.wsConnectionURI });
            }
            if (typeof window.ticket === "string" && window.ticket.length >= 12) {
                record({ ticket: window.ticket });
            }
            if (typeof window.appInstance === "string" && window.appInstance.indexOf("/") !== -1) {
                record({ appInstance: window.appInstance });
            }
            if (typeof window.roomNameForMobile === "string" && window.roomNameForMobile) {
                record({ roomName: window.roomNameForMobile });
            }
        } catch (e) {}
    }

    function inspectObj(obj, depth) {
        if (!obj || depth > 4) return;
        if (typeof obj === "string") {
            if (obj.indexOf("meetingas3app") !== -1 || obj.indexOf("ticket") !== -1 || obj.indexOf("wss://") !== -1 || obj.indexOf("ws://") !== -1 || obj.indexOf("appInstance") !== -1) {
                try {
                    var parsed = JSON.parse(obj);
                    inspectObj(parsed, depth + 1);
                } catch (e) {
                    var mRtmp = obj.match(/rtmps?:\/\/[^"'\s]+meetingas3app[^"'\s]*/i);
                    if (mRtmp) record({ rtmpUrl: mRtmp[0] });
                    var mWs = obj.match(/wss?:\/\/[^"'\s]+/i);
                    if (mWs) record({ wsUrl: mWs[0] });
                    if (looksLikeSwfParam(obj)) record({ rawSwfParam: obj });
                }
            }
            return;
        }
        if (typeof obj !== "object") return;
        if (typeof obj.url === "string" && obj.url.indexOf("meetingas3app") !== -1) {
            record({ rtmpUrl: obj.url });
        }
        if (typeof obj.rtmpUrl === "string" && obj.rtmpUrl.indexOf("meetingas3app") !== -1) {
            record({ rtmpUrl: obj.rtmpUrl });
        }
        if (typeof obj.wsConnectionURI === "string" && obj.wsConnectionURI.indexOf("ws") === 0) {
            record({ wsUrl: obj.wsConnectionURI });
        }
        if (typeof obj.wsUrl === "string" && obj.wsUrl.indexOf("ws") === 0) {
            record({ wsUrl: obj.wsUrl });
        }
        if (typeof obj.ticket === "string" && obj.ticket.length >= 12) {
            record({ ticket: obj.ticket });
        }
        if (typeof obj.appInstance === "string" && obj.appInstance.indexOf("/") !== -1) {
            record({ appInstance: obj.appInstance });
        }
        if (typeof obj.swfUrl === "string" && obj.swfUrl.indexOf("http") === 0) {
            record({ swfUrl: obj.swfUrl });
        }
        var keys = Object.keys(obj);
        var limit = Math.min(keys.length, 20);
        for (var i = 0; i < limit; i++) {
            var v = obj[keys[i]];
            if (v && (typeof v === "object" || typeof v === "string")) {
                if (typeof ArrayBuffer !== "undefined" && (v instanceof ArrayBuffer || ArrayBuffer.isView(v))) {
                    continue;
                }
                inspectObj(v, depth + 1);
            }
        }
    }

    if (typeof Worker !== "undefined" && Worker.prototype && Worker.prototype.postMessage) {
        var origPost = Worker.prototype.postMessage;
        Worker.prototype.postMessage = function(msg) {
            try { inspectObj(msg, 0); } catch (e) {}
            return origPost.apply(this, arguments);
        };
    }

    if (typeof WebSocket !== "undefined") {
        var lcWireDebug = __LC_WIRE_DEBUG__;
        function lcRedactWireText(txt) {
            return String(txt)
                .replace(/("(?:ticket|session|sessionToken|sessionId|breezeSession|authToken|token|BREEZESESSION)"\s*:\s*")[^"]*"/gi, '$1<REDACTED>"')
                .replace(/((?:^|[?&;])(?:ticket|session|sessionToken|sessionId|breezeSession|authToken|token|BREEZESESSION)=)[^&\s"']*/gi, '$1<REDACTED>');
        }
        function lcBytesToHex(buf, maxBytes) {
            var u8 = null;
            if (buf instanceof ArrayBuffer) {
                u8 = new Uint8Array(buf, 0, Math.min(buf.byteLength, maxBytes));
            } else if (ArrayBuffer.isView(buf)) {
                u8 = new Uint8Array(buf.buffer, buf.byteOffset, Math.min(buf.byteLength, maxBytes));
            }
            if (!u8) return "";
            var hex = [];
            for (var i = 0; i < u8.length; i++) {
                var h = u8[i].toString(16);
                hex.push(h.length < 2 ? ("0" + h) : h);
            }
            return hex.join(" ");
        }
        var OrigWS = WebSocket;
        var origSend = OrigWS.prototype.send;
        OrigWS.prototype.send = function(data) {
            try { inspectObj(data, 0); } catch (e) {}
            if (lcWireDebug) {
                try {
                    if (typeof data === "string") {
                        console.info("[LiveDebug WSOut Text] " + lcRedactWireText(data).slice(0, 600));
                    } else if (typeof ArrayBuffer !== "undefined" && (data instanceof ArrayBuffer || ArrayBuffer.isView(data))) {
                        var len = data.byteLength || 0;
                        console.info("[LiveDebug WSOut Bin] len=" + len + " hex=" + lcBytesToHex(data, 16));
                    }
                } catch (e) {}
            }
            return origSend.apply(this, arguments);
        };
        var WrappedWS = function(url, protocols) {
            try {
                if (typeof url === "string" && url.indexOf("ws") === 0) {
                    record({ wsUrl: url });
                }
            } catch (e) {}
            return arguments.length > 1 ? new OrigWS(url, protocols) : new OrigWS(url);
        };
        WrappedWS.prototype = OrigWS.prototype;
        WrappedWS.CONNECTING = OrigWS.CONNECTING;
        WrappedWS.OPEN = OrigWS.OPEN;
        WrappedWS.CLOSING = OrigWS.CLOSING;
        WrappedWS.CLOSED = OrigWS.CLOSED;
        window.WebSocket = WrappedWS;
    }

    scanSwfGlobals();
    if (document && document.addEventListener) {
        document.addEventListener("DOMContentLoaded", scanSwfGlobals);
    }
})();
)LC_JS");
    script.replace(QStringLiteral("__LC_WIRE_DEBUG__"),
                   liveDebug ? QStringLiteral("true") : QStringLiteral("false"));
    return script;
}

LiveRoomBootstrapInfo LiveRoomBootstrap::parseSwfParam(const QString &swfParamOrUrl,
                                                       const QString &originUrl,
                                                       const QString &host,
                                                       const QString &roomName)
{
    LiveRoomBootstrapInfo info;
    info.originUrl = originUrl;
    info.host = host.toLower();
    info.swfUrl = originUrl + QStringLiteral("/common/meetinghtml/index.html");
    info.roomName = roomName.trimmed();

    QString raw = unescapeJsString(swfParamOrUrl.trimmed());
    if (raw.isEmpty()) {
        return info;
    }

    // Outer layer may be "swfUrl=<percent-encoded-shell.swf?...>&pacProxyFlag=..."
    QHash<QString, QString> outerParams;
    if (raw.contains(QLatin1String("swfUrl="), Qt::CaseInsensitive)) {
        QString queryPart = raw;
        const qsizetype qIdx = queryPart.indexOf(QLatin1Char('?'));
        if (qIdx >= 0 && !queryPart.left(qIdx).contains(QLatin1Char('='))) {
            queryPart = queryPart.mid(qIdx + 1);
        }
        outerParams = parseKeyValuePairs(queryPart);
        if (outerParams.contains(QStringLiteral("swfUrl"))) {
            raw = outerParams.value(QStringLiteral("swfUrl"));
        }
    }

    if (raw.contains(QLatin1String("%3F"), Qt::CaseInsensitive)
        || raw.contains(QLatin1String("%26"), Qt::CaseInsensitive)
        || raw.contains(QLatin1String("%3D"), Qt::CaseInsensitive)) {
        raw = QUrl::fromPercentEncoding(raw.toUtf8());
    }

    const qsizetype innerQ = raw.indexOf(QLatin1Char('?'));
    const QString innerQuery = innerQ >= 0 ? raw.mid(innerQ + 1) : raw;
    const QHash<QString, QString> params = parseKeyValuePairs(innerQuery);

    if (info.host.isEmpty()) {
        info.host = params.value(QStringLiteral("host")).trimmed().toLower();
        if (info.host.isEmpty() && !originUrl.isEmpty()) {
            info.host = QUrl(originUrl).host().toLower();
        }
    }
    if (info.originUrl.isEmpty() && !info.host.isEmpty()) {
        info.originUrl = QStringLiteral("https://") + info.host;
        info.swfUrl = info.originUrl + QStringLiteral("/common/meetinghtml/index.html");
    }

    const QString ticket = params.value(QStringLiteral("ticket"));
    QString appInstance = params.value(QStringLiteral("appInstance"));
    QString accountId = params.value(QStringLiteral("account_id"));
    QString roomScoId = params.value(QStringLiteral("sco-id"));
    if (roomScoId.isEmpty()) {
        roomScoId = params.value(QStringLiteral("roomScoID"));
    }

    if (!appInstance.isEmpty()) {
        while (appInstance.startsWith(QLatin1Char('/'))) {
            appInstance.remove(0, 1);
        }
        extractAccountAndSco(appInstance, accountId, roomScoId);
    } else if (!accountId.isEmpty() && !roomScoId.isEmpty()) {
        appInstance = QStringLiteral("%1/%2/").arg(accountId, roomScoId);
    }

    if (!appInstance.isEmpty() && !appInstance.endsWith(QLatin1Char('/'))) {
        appInstance.append(QLatin1Char('/'));
    }

    QString rtmpProto;
    QString rtmpPort;
    pickProtoPort(params.value(QStringLiteral("protos")),
                  {QStringLiteral("rtmp"), QStringLiteral("rtmps"), QStringLiteral("rtmpt")},
                  rtmpProto,
                  rtmpPort);
    if (rtmpProto.isEmpty()) {
        rtmpProto = QStringLiteral("rtmp");
    }
    if (rtmpPort.isEmpty()) {
        rtmpPort = (rtmpProto == QLatin1String("rtmps") || rtmpProto == QLatin1String("rtmpt"))
            ? QStringLiteral("443")
            : QStringLiteral("1935");
    }

    const QString edge = firstCommaItem(params.value(QStringLiteral("edges")));
    QString origin = firstCommaItem(params.value(QStringLiteral("origins")));
    if (origin.isEmpty()) {
        origin = QStringLiteral("localhost:8506");
    }

    QString rtmpUrl;
    if (!appInstance.isEmpty()) {
        if (!edge.isEmpty()) {
            rtmpUrl = QStringLiteral("%1://%2:%3/?rtmp://%4/meetingas3app/%5")
                          .arg(rtmpProto, edge, rtmpPort, origin, appInstance);
        } else if (!info.host.isEmpty() && origin.startsWith(QLatin1String("localhost"), Qt::CaseInsensitive)) {
            rtmpUrl = QStringLiteral("%1://%2:%3/?rtmp://%4/meetingas3app/%5")
                          .arg(rtmpProto, info.host, rtmpPort, origin, appInstance);
        } else {
            rtmpUrl = QStringLiteral("%1://%2/meetingas3app/%3")
                          .arg(rtmpProto, origin, appInstance);
        }
    }

    QString wsProto;
    QString wsPort;
    const bool isHttps = QUrl(info.originUrl).scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0;
    pickProtoPort(params.value(QStringLiteral("connector_proto")),
                  isHttps ? QStringList{QStringLiteral("wss"), QStringLiteral("ws")}
                          : QStringList{QStringLiteral("ws"), QStringLiteral("wss")},
                  wsProto,
                  wsPort);
    QString connector = firstCommaItem(params.value(QStringLiteral("connectors")));
    if (connector.isEmpty()) {
        connector = !edge.isEmpty() ? edge : info.host;
    }
    QString wsUrl;
    if (!connector.isEmpty() && !wsProto.isEmpty()) {
        wsUrl = wsPort.isEmpty()
            ? QStringLiteral("%1://%2/").arg(wsProto, connector)
            : QStringLiteral("%1://%2:%3/").arg(wsProto, connector, wsPort);
    } else if (!info.host.isEmpty()) {
        wsUrl = defaultWsUrl(info.originUrl, info.host);
    }

    if (!ticket.isEmpty() && !rtmpUrl.isEmpty() && !wsUrl.isEmpty()) {
        info.valid = true;
        info.ticket = ticket;
        info.rtmpUrl = rtmpUrl;
        info.wsUrl = wsUrl;
        info.accountId = accountId;
        info.roomScoId = roomScoId;
    }
    return info;
}

LiveRoomBootstrapInfo LiveRoomBootstrap::parseHtmlBootstrap(const QString &htmlBody,
                                                            const QString &originUrl,
                                                            const QString &host,
                                                            const QString &finalUrl)
{
    LiveRoomBootstrapInfo info;
    info.originUrl = originUrl;
    info.host = host.toLower();
    info.swfUrl = originUrl + QStringLiteral("/common/meetinghtml/index.html");

    if (htmlBody.isEmpty() || info.host.isEmpty()) {
        info.errorMessage = QCoreApplication::translate(
            "LiveRoomBootstrap",
            "Received an empty response from the class server.");
        return info;
    }

    // Optional room title from HTML or roomNameForMobile JS global
    QString title = firstCapture(htmlBody, QStringLiteral(R"(roomNameForMobile\s*=\s*["']([^"']{1,200})["'])"));
    if (title.isEmpty()) {
        title = firstCapture(htmlBody, QStringLiteral(R"(<title[^>]*>([^<]{1,200})</title>)"));
    }

    // 1. Check final redirected URL (e.g. /common/meetinghtml/index.html?swfUrl=...)
    if (finalUrl.contains(QLatin1String("swfUrl="), Qt::CaseInsensitive)) {
        const auto parsedFinal = parseSwfParam(finalUrl, originUrl, info.host, title);
        if (parsedFinal.valid) {
            return parsedFinal;
        }
    }

    // 2. Check swfParam / swfUrl / shell.swf?... inside raw and JS-unescaped HTML/JS
    const QString unescapedBody = unescapeJsString(htmlBody);
    for (const QString &source : {htmlBody, unescapedBody}) {
        const QStringList swfCandidates = {
            firstCapture(source, QStringLiteral(R"(["']?swfParam["']?\s*[:=]\s*["']([^"']{20,8192})["'])")),
            firstCapture(source, QStringLiteral(R"(["'](swfUrl=[^"']{20,8192})["'])")),
            firstCapture(source, QStringLiteral(R"((https?(?:://|:\\/\\/|%3A%2F%2F)[^"'\s<>]*shell\.swf(?:\?|%3F)[^"'\s<>]{10,8192}))")),
            firstCapture(source, QStringLiteral(R"((/[^"'\s<>]*shell\.swf(?:\?|%3F)[^"'\s<>]{10,8192}))"))
        };
        for (const QString &candidate : swfCandidates) {
            if (candidate.isEmpty()) {
                continue;
            }
            const auto parsedSwf = parseSwfParam(candidate, originUrl, info.host, title);
            if (parsedSwf.valid) {
                return parsedSwf;
            }
        }
    }

    // 3. Generic regex fallback on unescaped + percent-decoded HTML body
    QString normalizedBody = unescapedBody;
    if (normalizedBody.contains(QLatin1String("%3F"), Qt::CaseInsensitive)
        && normalizedBody.contains(QLatin1String("%26ticket%3D"), Qt::CaseInsensitive)) {
        normalizedBody.replace(QStringLiteral("%26"), QStringLiteral("&"), Qt::CaseInsensitive);
        normalizedBody.replace(QStringLiteral("%3D"), QStringLiteral("="), Qt::CaseInsensitive);
        normalizedBody.replace(QStringLiteral("%2F"), QStringLiteral("/"), Qt::CaseInsensitive);
        normalizedBody.replace(QStringLiteral("%3A"), QStringLiteral(":"), Qt::CaseInsensitive);
        normalizedBody.replace(QStringLiteral("%3F"), QStringLiteral("?"), Qt::CaseInsensitive);
    }

    QString ticket = firstCapture(normalizedBody, QStringLiteral(R"(["']?ticket["']?\s*[:=]\s*["']([A-Za-z0-9_\-]{12,128})["'])"));
    if (ticket.isEmpty()) {
        ticket = firstCapture(normalizedBody, QStringLiteral(R"([?&;]ticket=([A-Za-z0-9_\-]{12,128}))"));
    }

    QString rtmpUrl = firstCapture(normalizedBody, QStringLiteral(R"((rtmps?://[^"'\s<>]+meetingas3app[^"'\s<>]*))"));
    QString accountId;
    QString roomScoId;
    if (!rtmpUrl.isEmpty()) {
        const QRegularExpression re(QStringLiteral(R"(meetingas3app/(\d+)/(\d+))"));
        const QRegularExpressionMatch m = re.match(rtmpUrl);
        if (m.hasMatch()) {
            accountId = m.captured(1);
            roomScoId = m.captured(2);
        }
    } else {
        const QString appInst = firstCapture(normalizedBody, QStringLiteral(R"([?&;]appInstance=([0-9]+/[0-9]+/?))"));
        if (!appInst.isEmpty()) {
            extractAccountAndSco(appInst, accountId, roomScoId);
        }
    }

    if (accountId.isEmpty()) {
        accountId = firstCapture(normalizedBody, QStringLiteral(R"(["']?account[_-]?id["']?\s*[:=]\s*["']?(\d+)["']?)"));
    }
    if (roomScoId.isEmpty()) {
        roomScoId = firstCapture(normalizedBody, QStringLiteral(R"(["']?(?:roomScoID|sco[_-]?id)["']?\s*[:=]\s*["']?(\d+)["']?)"));
    }

    if (rtmpUrl.isEmpty() && !accountId.isEmpty() && !roomScoId.isEmpty()) {
        rtmpUrl = QStringLiteral("rtmp://%1:1935/?rtmp://localhost:8506/meetingas3app/%2/%3/")
                      .arg(info.host, accountId, roomScoId);
    }

    QString wsUrl = firstCapture(normalizedBody, QStringLiteral(R"((wss?://[^"'\s<>`\\)]+))"));
    if (wsUrl.isEmpty()) {
        wsUrl = defaultWsUrl(originUrl, info.host);
    }

    if (ticket.isEmpty() || rtmpUrl.isEmpty()) {
        if (looksLikeLoginPage(htmlBody, finalUrl, info.host)) {
            info.loginPageDetected = true;
            info.errorMessage = QCoreApplication::translate(
                "LiveRoomBootstrap",
                "Sign in to this server once in Web View before using Native Live Mode.");
        } else if (FormatUtils::isLikelyLmsWrapperUrl(finalUrl)) {
            info.errorMessage = QCoreApplication::translate(
                "LiveRoomBootstrap",
                "The received page is an LMS/Moodle wrapper rather than an Adobe Connect room. Enter the class from Web View first.");
        } else {
            info.errorMessage = QCoreApplication::translate(
                "LiveRoomBootstrap",
                "No live entry ticket was found in the initial HTML. Open or refresh (↻) the class page in Web View once to capture it automatically.");
        }
        return info;
    }

    info.valid = true;
    info.wsUrl = wsUrl;
    info.rtmpUrl = rtmpUrl;
    info.ticket = ticket;
    info.roomName = title;
    info.accountId = accountId;
    info.roomScoId = roomScoId;
    return info;
}

LiveRoomBootstrapInfo LiveRoomBootstrap::fromCapturedMap(const QVariantMap &bootstrapMap)
{
    QString ticket = bootstrapMap.value(QStringLiteral("ticket")).toString().trimmed();
    QString rtmpUrl = bootstrapMap.value(QStringLiteral("rtmpUrl")).toString().trimmed();
    QString wsUrl = bootstrapMap.value(QStringLiteral("wsUrl")).toString().trimmed();
    if (wsUrl.isEmpty()) {
        wsUrl = bootstrapMap.value(QStringLiteral("wsConnectionURI")).toString().trimmed();
    }
    QString originUrl = bootstrapMap.value(QStringLiteral("originUrl")).toString().trimmed();
    QString host = bootstrapMap.value(QStringLiteral("host")).toString().trimmed().toLower();
    QString swfUrl = bootstrapMap.value(QStringLiteral("swfUrl")).toString().trimmed();
    QString roomName = bootstrapMap.value(QStringLiteral("roomName")).toString().trimmed();
    QString appInstance = bootstrapMap.value(QStringLiteral("appInstance")).toString().trimmed();
    QString accountId = bootstrapMap.value(QStringLiteral("accountId")).toString().trimmed();
    QString roomScoId = bootstrapMap.value(QStringLiteral("roomScoId")).toString().trimmed();
    const QString rawSwfParam = bootstrapMap.value(QStringLiteral("rawSwfParam")).toString().trimmed();
    const QString htmlSnippet = bootstrapMap.value(QStringLiteral("htmlSnippet")).toString();

    if (!rawSwfParam.isEmpty()) {
        const auto swfInfo = parseSwfParam(rawSwfParam, originUrl, host, roomName);
        if (swfInfo.valid) {
            if (ticket.isEmpty()) {
                ticket = swfInfo.ticket;
            }
            if (rtmpUrl.isEmpty()) {
                rtmpUrl = swfInfo.rtmpUrl;
            }
            if (wsUrl.isEmpty()) {
                wsUrl = swfInfo.wsUrl;
            }
            if (originUrl.isEmpty()) {
                originUrl = swfInfo.originUrl;
            }
            if (host.isEmpty()) {
                host = swfInfo.host;
            }
            if (swfUrl.isEmpty()) {
                swfUrl = swfInfo.swfUrl;
            }
            if (roomName.isEmpty()) {
                roomName = swfInfo.roomName;
            }
            if (accountId.isEmpty()) {
                accountId = swfInfo.accountId;
            }
            if (roomScoId.isEmpty()) {
                roomScoId = swfInfo.roomScoId;
            }
        }
    }

    if ((ticket.isEmpty() || rtmpUrl.isEmpty()) && !htmlSnippet.isEmpty()) {
        const QString h = host.isEmpty() ? QUrl(originUrl).host().toLower() : host;
        const QString orig = originUrl.isEmpty() && !h.isEmpty() ? (QStringLiteral("https://") + h) : originUrl;
        const auto htmlInfo = parseHtmlBootstrap(htmlSnippet, orig, h);
        if (htmlInfo.valid) {
            if (ticket.isEmpty()) {
                ticket = htmlInfo.ticket;
            }
            if (rtmpUrl.isEmpty()) {
                rtmpUrl = htmlInfo.rtmpUrl;
            }
            if (wsUrl.isEmpty()) {
                wsUrl = htmlInfo.wsUrl;
            }
            if (originUrl.isEmpty()) {
                originUrl = htmlInfo.originUrl;
            }
            if (host.isEmpty()) {
                host = htmlInfo.host;
            }
            if (swfUrl.isEmpty()) {
                swfUrl = htmlInfo.swfUrl;
            }
            if (roomName.isEmpty()) {
                roomName = htmlInfo.roomName;
            }
            if (accountId.isEmpty()) {
                accountId = htmlInfo.accountId;
            }
            if (roomScoId.isEmpty()) {
                roomScoId = htmlInfo.roomScoId;
            }
        }
    }

    if (host.isEmpty() && !originUrl.isEmpty()) {
        host = QUrl(originUrl).host().toLower();
    }
    if (host.isEmpty() && !wsUrl.isEmpty()) {
        host = QUrl(wsUrl).host().toLower();
    }
    if (originUrl.isEmpty() && !host.isEmpty()) {
        originUrl = QStringLiteral("https://") + host;
    }

    if (rtmpUrl.isEmpty() && !host.isEmpty()) {
        while (appInstance.startsWith(QLatin1Char('/'))) {
            appInstance.remove(0, 1);
        }
        if (!appInstance.isEmpty()) {
            if (!appInstance.endsWith(QLatin1Char('/'))) {
                appInstance.append(QLatin1Char('/'));
            }
            extractAccountAndSco(appInstance, accountId, roomScoId);
            rtmpUrl = QStringLiteral("rtmp://%1:1935/?rtmp://localhost:8506/meetingas3app/%2")
                          .arg(host, appInstance);
        } else if (!accountId.isEmpty() && !roomScoId.isEmpty()) {
            rtmpUrl = QStringLiteral("rtmp://%1:1935/?rtmp://localhost:8506/meetingas3app/%2/%3/")
                          .arg(host, accountId, roomScoId);
        }
    }

    if (wsUrl.isEmpty() && !host.isEmpty()) {
        wsUrl = defaultWsUrl(originUrl, host);
    }
    if (!wsUrl.isEmpty()) {
        QUrl wsParsed(wsUrl);
        if (wsParsed.isValid() && wsParsed.path().isEmpty()) {
            wsParsed.setPath(QStringLiteral("/"));
            wsUrl = wsParsed.toString();
        }
    }
    if (swfUrl.isEmpty() && !originUrl.isEmpty()) {
        swfUrl = originUrl + QStringLiteral("/common/meetinghtml/index.html");
    }

    LiveRoomBootstrapInfo info;
    info.wsUrl = wsUrl;
    info.rtmpUrl = rtmpUrl;
    info.ticket = ticket;
    info.swfUrl = swfUrl;
    info.originUrl = originUrl;
    info.host = host;
    info.roomName = roomName;
    info.accountId = accountId;
    info.roomScoId = roomScoId;
    info.valid = !ticket.isEmpty() && !rtmpUrl.isEmpty() && !wsUrl.isEmpty() && !host.isEmpty();
    if (!info.valid) {
        info.errorMessage = QCoreApplication::translate(
            "LiveRoomBootstrap",
            "Live entry credentials (ticket/rtmpUrl) were incomplete. Open the class page in Web View once and try again.");
    }
    return info;
}

} // namespace LibreConnect
