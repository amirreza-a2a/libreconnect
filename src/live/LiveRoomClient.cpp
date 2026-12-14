#include "LiveRoomClient.h"
#include "DeepLinkParser.h"
#include "LiveFrameDemuxer.h"
#include "WebSessionManager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QNetworkRequest>
#include <QPair>
#include <QTime>
#include <QUrl>

namespace {
constexpr int kBootstrapTimeoutMs = 20000;
constexpr int kMaxLiveChatHistory = 300;
} // namespace

LiveRoomClient::LiveRoomClient(QObject *parent)
    : QObject(parent)
{
    m_statusText = tr("آمادهٔ اتصال نیتیو");
    m_telemetryTimer.setInterval(500);
    connect(&m_telemetryTimer, &QTimer::timeout, this, [this]() {
        if (m_telemetryDirty) {
            m_telemetryDirty = false;
            rebuildStreamsVariant();
            emit telemetryChanged();
        }
    });
}

LiveRoomClient::~LiveRoomClient()
{
    disconnectInternal(false);
}

bool LiveRoomClient::webSocketsSupported() const
{
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    return true;
#else
    return false;
#endif
}

void LiveRoomClient::disconnectFromRoom()
{
    disconnectInternal(true);
}

void LiveRoomClient::disconnectInternal(bool emitSignals)
{
    m_telemetryTimer.stop();
    m_telemetryDirty = false;

    if (m_bootstrapReply) {
        m_bootstrapReply->disconnect(this);
        m_bootstrapReply->abort();
        m_bootstrapReply->deleteLater();
        m_bootstrapReply = nullptr;
    }

#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->close();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
#endif

    m_connecting = false;
    m_connected = false;
    m_handRaised = false;
    m_nextResponderId = 1;
    m_nextNsCounter = 0;
    m_activeChatPodId.clear();
    m_activeChatSoName.clear();
    m_attendeeMap.clear();
    m_streamsByNsId.clear();
    m_pendingPlayByNsId.clear();
    m_chatHistoryResponders.clear();
    m_pendingLocalChatTexts.clear();
    m_subscribedStreamNames.clear();
    m_attendees.clear();
    m_activeStreams.clear();
    m_liveChatMessages.clear();
    m_binaryPacketsCount = 0;
    m_binaryBytesCount = 0;
    m_statusText = tr("اتصال نیتیو قطع است");

    if (emitSignals) {
        emit stateChanged();
        emit roomInfoChanged();
        emit attendeesChanged();
        emit streamsChanged();
        emit chatChanged();
        emit telemetryChanged();
    }
}

void LiveRoomClient::connectToRoom(const QString &roomUrl, QObject *webSessionObj)
{
    disconnectInternal(true);

#ifndef LIBRECONNECT_HAS_WEBSOCKETS
    Q_UNUSED(roomUrl);
    Q_UNUSED(webSessionObj);
    m_lastError = tr("ماژول Qt6::WebSockets در زمان کامپایل فعال نبوده است (بستهٔ qt6-websockets-dev را نصب و دوباره بیلد کنید).");
    m_statusText = tr("نیازمند Qt6::WebSockets");
    emit stateChanged();
    return;
#else
    const ParsedDeepLink parsed = DeepLinkParser::parse(roomUrl);
    if (!parsed.valid) {
        m_lastError = parsed.errorMessage;
        m_statusText = tr("آدرس کلاس معتبر نیست");
        emit stateChanged();
        return;
    }

    // Build HTML5 bootstrap URL (?html-view=true)
    QUrl targetUrl(parsed.roomUrl);
    if (!parsed.roomUrl.contains(QLatin1String("html-view="), Qt::CaseInsensitive)) {
        QString q = targetUrl.query();
        if (!q.isEmpty()) {
            q.append(QLatin1Char('&'));
        }
        q.append(QStringLiteral("html-view=true"));
        targetUrl.setQuery(q);
    }

    // Copy host cookies from WebSessionManager via insertCookie (preserving HttpOnly/session cookies) + Cookie header
    auto *jar = new QNetworkCookieJar(&m_nam);
    QByteArray cookieHeader;
    if (auto *session = qobject_cast<WebSessionManager *>(webSessionObj)) {
        const QList<QNetworkCookie> hostCookies = session->cookiesForHost(parsed.host);
        for (QNetworkCookie c : hostCookies) {
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
            if (c.domain().isEmpty()) {
                c.setDomain(parsed.host);
            }
            jar->insertCookie(c);
        }
        cookieHeader = session->cookieHeaderForHost(parsed.host);
    }
    if (!parsed.sessionToken.isEmpty()) {
        QNetworkCookie tok(QByteArrayLiteral("BREEZESESSION"), parsed.sessionToken.toUtf8());
        tok.setDomain(parsed.host);
        tok.setPath(QStringLiteral("/"));
        tok.setSecure(parsed.useHttps);
        tok.setHttpOnly(true);
        jar->insertCookie(tok);
        if (!cookieHeader.contains("BREEZESESSION=")) {
            if (!cookieHeader.isEmpty()) {
                cookieHeader.append("; ");
            }
            cookieHeader.append("BREEZESESSION=");
            cookieHeader.append(parsed.sessionToken.toUtf8());
        }
    }
    m_nam.setCookieJar(jar);

    m_connecting = true;
    m_connected = false;
    m_lastError.clear();
    m_serverHost = parsed.host;
    m_statusText = tr("در حال دریافت بلیط ورود زنده از %1...").arg(parsed.host);
    emit stateChanged();
    emit roomInfoChanged();

    QNetworkRequest req(targetUrl);
    req.setHeader(QNetworkRequest::UserAgentHeader, LibreConnect::LiveRoomBootstrap::defaultChromeUserAgent());
    if (!cookieHeader.isEmpty()) {
        req.setRawHeader("Cookie", cookieHeader);
    }
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kBootstrapTimeoutMs);

    QNetworkReply *reply = m_nam.get(req);
    m_bootstrapReply = reply;
    const QPointer<QNetworkReply> replyPtr(reply);
    const QString originUrl = parsed.originUrl;
    const QString host = parsed.host;

    connect(reply, &QNetworkReply::finished, this, [this, replyPtr, originUrl, host]() {
        if (!replyPtr || m_bootstrapReply != replyPtr) {
            if (replyPtr) {
                replyPtr->deleteLater();
            }
            return;
        }
        m_bootstrapReply = nullptr;

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const QString finalUrl = replyPtr->url().toString();
        const QByteArray bodyBytes = replyPtr->readAll();
        replyPtr->deleteLater();

        if (netErr != QNetworkReply::NoError && bodyBytes.isEmpty()) {
            m_connecting = false;
            m_lastError = tr("خطا در اتصال به سرور: %1").arg(errStr);
            m_statusText = tr("خطا در دریافت صفحهٔ کلاس");
            emit stateChanged();
            return;
        }

        const auto info = LibreConnect::LiveRoomBootstrap::parseHtmlBootstrap(
            QString::fromUtf8(bodyBytes), originUrl, host, finalUrl);
        if (!info.valid) {
            m_connecting = false;
            m_lastError = info.errorMessage;
            m_statusText = tr("دریافت اطلاعات ورود ناموفق بود");
            emit stateChanged();
            return;
        }

        m_bootstrapInfo = info;
        if (!info.roomName.isEmpty()) {
            m_roomName = info.roomName;
            emit roomInfoChanged();
        }
        startWebSocket(info);
    });
#endif
}

void LiveRoomClient::connectWithBootstrap(const QVariantMap &bootstrapMap)
{
    disconnectInternal(true);

#ifndef LIBRECONNECT_HAS_WEBSOCKETS
    Q_UNUSED(bootstrapMap);
    m_lastError = tr("ماژول Qt6::WebSockets در زمان کامپایل فعال نبوده است (بستهٔ qt6-websockets-dev را نصب و دوباره بیلد کنید).");
    m_statusText = tr("نیازمند Qt6::WebSockets");
    emit stateChanged();
    return;
#else
    QString ticket = bootstrapMap.value(QStringLiteral("ticket")).toString().trimmed();
    QString rtmpUrl = bootstrapMap.value(QStringLiteral("rtmpUrl")).toString().trimmed();
    QString wsUrl = bootstrapMap.value(QStringLiteral("wsUrl")).toString().trimmed();
    QString originUrl = bootstrapMap.value(QStringLiteral("originUrl")).toString().trimmed();
    QString host = bootstrapMap.value(QStringLiteral("host")).toString().trimmed().toLower();
    QString swfUrl = bootstrapMap.value(QStringLiteral("swfUrl")).toString().trimmed();
    QString roomName = bootstrapMap.value(QStringLiteral("roomName")).toString().trimmed();
    const QString rawSwfParam = bootstrapMap.value(QStringLiteral("rawSwfParam")).toString().trimmed();

    if (!rawSwfParam.isEmpty()) {
        const auto swfInfo = LibreConnect::LiveRoomBootstrap::parseSwfParam(rawSwfParam, originUrl, host, roomName);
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
    if (wsUrl.isEmpty() && !host.isEmpty()) {
        const bool isHttps = !originUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive);
        wsUrl = QStringLiteral("%1://%2:%3/")
                    .arg(isHttps ? QStringLiteral("wss") : QStringLiteral("ws"),
                         host,
                         isHttps ? QStringLiteral("1443") : QStringLiteral("1935"));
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

    if (ticket.isEmpty() || rtmpUrl.isEmpty() || wsUrl.isEmpty() || host.isEmpty()) {
        m_lastError = tr("اطلاعات ورود زنده (ticket/rtmpUrl) کامل نبود — لطفاً یک‌بار صفحهٔ کلاس را در نمای وب باز کنید.");
        m_statusText = tr("دریافت اطلاعات ورود ناموفق بود");
        emit stateChanged();
        return;
    }

    LibreConnect::LiveRoomBootstrapInfo info;
    info.valid = true;
    info.wsUrl = wsUrl;
    info.rtmpUrl = rtmpUrl;
    info.ticket = ticket;
    info.swfUrl = swfUrl;
    info.originUrl = originUrl;
    info.host = host;
    info.roomName = roomName;

    m_bootstrapInfo = info;
    m_connecting = true;
    m_connected = false;
    m_lastError.clear();
    m_serverHost = host;
    if (!roomName.isEmpty()) {
        m_roomName = roomName;
    }
    emit stateChanged();
    emit roomInfoChanged();

    startWebSocket(info);
#endif
}

void LiveRoomClient::startWebSocket(const LibreConnect::LiveRoomBootstrapInfo &info)
{
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    m_statusText = tr("در حال اتصال WebSocket به %1...").arg(info.wsUrl);
    emit stateChanged();

    m_socket = new QWebSocket(info.originUrl, QWebSocketProtocol::VersionLatest, this);

    connect(m_socket, &QWebSocket::connected, this, [this]() {
        m_statusText = tr("در حال احراز هویت در اتاق کلاس...");
        emit stateChanged();

        // Exact universal Adobe Connect 10/11/12 HTML5 WebSocket handshake
        sendJson({{QStringLiteral("type"), QStringLiteral("WSFunc")},
                  {QStringLiteral("method"), QStringLiteral("startHeartbeat")},
                  {QStringLiteral("value"), true}});
        sendJson({{QStringLiteral("type"), QStringLiteral("WSFunc")},
                  {QStringLiteral("method"), QStringLiteral("fragmentVideoPacket")},
                  {QStringLiteral("value"), true}});
        sendJson({{QStringLiteral("type"), QStringLiteral("WSFunc")},
                  {QStringLiteral("method"), QStringLiteral("WantPremixedAudio")},
                  {QStringLiteral("value"), true}});

        QJsonObject connectParams;
        connectParams.insert(QStringLiteral("ticket"), m_bootstrapInfo.ticket);
        connectParams.insert(QStringLiteral("reconnection"), false);
        connectParams.insert(QStringLiteral("swfUrl"), m_bootstrapInfo.swfUrl);
        connectParams.insert(QStringLiteral("Recording"), false);

        sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                  {QStringLiteral("method"), QStringLiteral("connect")},
                  {QStringLiteral("url"), m_bootstrapInfo.rtmpUrl},
                  {QStringLiteral("params"), connectParams}});
    });

    connect(m_socket, &QWebSocket::textMessageReceived, this, &LiveRoomClient::handleTextMessage);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &LiveRoomClient::handleBinaryMessage);

    connect(m_socket, &QWebSocket::disconnected, this, [this]() {
        m_telemetryTimer.stop();
        m_connecting = false;
        m_connected = false;
        if (m_lastError.isEmpty()) {
            m_statusText = tr("اتصال زنده بسته شد");
        }
        emit stateChanged();
    });

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(m_socket,
            &QWebSocket::errorOccurred,
            this,
#else
    connect(m_socket,
            qOverload<QAbstractSocket::SocketError>(&QWebSocket::error),
            this,
#endif
            [this](QAbstractSocket::SocketError) {
                if (!m_socket) {
                    return;
                }
                m_connecting = false;
                m_connected = false;
                m_lastError = tr("خطای WebSocket: %1").arg(m_socket->errorString());
                m_statusText = tr("اتصال ناموفق");
                emit stateChanged();
            });

    QNetworkRequest wsReq(QUrl(info.wsUrl));
    wsReq.setRawHeader("Origin", info.originUrl.toUtf8());
    wsReq.setHeader(QNetworkRequest::UserAgentHeader, LibreConnect::LiveRoomBootstrap::defaultChromeUserAgent());
    m_socket->open(wsReq);
#else
    Q_UNUSED(info);
#endif
}

void LiveRoomClient::sendJson(const QJsonObject &obj)
{
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    if (m_socket && m_socket->state() == QAbstractSocket::ConnectedState) {
        m_socket->sendTextMessage(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    }
#else
    Q_UNUSED(obj);
#endif
}

void LiveRoomClient::subscribeCoreSharedObjects()
{
    const QList<QPair<QString, bool>> objects = {
        {QStringLiteral("presenters/all/gShell_users"), false},
        {QStringLiteral("presenters/all/RaiseHandQueue"), false},
        {QStringLiteral("public/all/streamList"), false},
        {QStringLiteral("presenters/all/ContentDb_so"), true},
        {QStringLiteral("presenters/all/gShell_objects"), true},
        {QStringLiteral("public/all/chatPreferences"), true}
    };
    for (const auto &entry : objects) {
        sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                  {QStringLiteral("method"), QStringLiteral("createAndConnectSharedObject")},
                  {QStringLiteral("soName"), entry.first},
                  {QStringLiteral("persistence"), entry.second}});
    }
}

void LiveRoomClient::subscribeStream(const QString &streamName)
{
    if (streamName.isEmpty() || m_subscribedStreamNames.contains(streamName)) {
        return;
    }
    m_subscribedStreamNames.insert(streamName);

    const QString nsId = QStringLiteral("nsID_%1").arg(m_nextNsCounter++);
    StreamStats stats;
    stats.nsId = nsId;
    stats.streamName = streamName;
    if (streamName.contains(QLatin1String("screenshare"), Qt::CaseInsensitive)) {
        stats.kind = QStringLiteral("screenshare");
    } else if (streamName.contains(QLatin1String("Voip"), Qt::CaseInsensitive)
               || streamName.contains(QLatin1String("audio"), Qt::CaseInsensitive)) {
        stats.kind = QStringLiteral("audio");
    } else {
        stats.kind = QStringLiteral("video");
    }
    m_streamsByNsId.insert(nsId, stats);
    m_pendingPlayByNsId.insert(nsId, streamName);
    rebuildStreamsVariant();

    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("createNetStream")},
              {QStringLiteral("nsId"), nsId},
              {QStringLiteral("mediaAvailable"), true},
              {QStringLiteral("streamName"), streamName}});
}

void LiveRoomClient::sendPlayForStream(const QString &nsId, const QString &streamName)
{
    sendJson({{QStringLiteral("type"), QStringLiteral("NSFunc")},
              {QStringLiteral("method"), QStringLiteral("play")},
              {QStringLiteral("nsId"), nsId},
              {QStringLiteral("streamName"), streamName},
              {QStringLiteral("start"), -2},
              {QStringLiteral("length"), -1},
              {QStringLiteral("reset"), 1},
              {QStringLiteral("mediaAvailable"), true}});
}

void LiveRoomClient::appendChatMessage(const QString &sender, const QString &text, bool fromServerEcho)
{
    const QString cleanText = text.trimmed();
    if (cleanText.isEmpty()) {
        return;
    }
    if (fromServerEcho) {
        const qsizetype pendingIdx = m_pendingLocalChatTexts.indexOf(cleanText);
        if (pendingIdx >= 0 && (m_userName.isEmpty() || sender == m_userName)) {
            m_pendingLocalChatTexts.removeAt(pendingIdx);
            return;
        }
    }
    QVariantMap msg;
    msg.insert(QStringLiteral("sender"), sender.isEmpty() ? tr("کاربر") : sender);
    msg.insert(QStringLiteral("text"), cleanText);
    msg.insert(QStringLiteral("time"), QTime::currentTime().toString(QStringLiteral("HH:mm")));
    m_liveChatMessages.append(msg);
    while (m_liveChatMessages.size() > kMaxLiveChatHistory) {
        m_liveChatMessages.removeFirst();
    }
    emit chatChanged();
}

void LiveRoomClient::parseChatMessageObject(const QJsonObject &msgObj)
{
    const int typingStatus = msgObj.value(QStringLiteral("typingStatus")).toInt(-1);
    if (typingStatus == 6 || typingStatus == 7) {
        return;
    }
    QString text = msgObj.value(QStringLiteral("text")).toString().trimmed();
    if (text.isEmpty()) {
        text = msgObj.value(QStringLiteral("msg")).toString().trimmed();
    }
    if (text.isEmpty()) {
        text = msgObj.value(QStringLiteral("message")).toString().trimmed();
    }
    if (text.isEmpty()) {
        return;
    }

    QString sender = msgObj.value(QStringLiteral("fromName")).toString().trimmed();
    if (sender.isEmpty()) {
        sender = msgObj.value(QStringLiteral("userName")).toString().trimmed();
    }
    if (sender.isEmpty()) {
        sender = msgObj.value(QStringLiteral("sender")).toString().trimmed();
    }
    appendChatMessage(sender, text, true);
}

void LiveRoomClient::handleTextMessage(const QString &message)
{
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString msgType = obj.value(QStringLiteral("type")).toString();
    const QString method = obj.value(QStringLiteral("method")).toString();
    const QString command = obj.value(QStringLiteral("command")).toString();

    // 0. NetStream creation status -> send NSFunc play
    if (msgType == QLatin1String("NsSync") && method == QLatin1String("onStatus")) {
        const QString nsId = obj.value(QStringLiteral("nsId")).toString();
        const QJsonObject status = obj.value(QStringLiteral("status")).toObject();
        const QString code = status.value(QStringLiteral("code")).toString();
        if (code == QLatin1String("Success") && m_pendingPlayByNsId.contains(nsId)) {
            const QString streamName = m_pendingPlayByNsId.take(nsId);
            sendPlayForStream(nsId, streamName);
        }
        return;
    }

    // 1. NetConnection status errors (e.g. rejected/failed ticket)
    if (msgType == QLatin1String("NCSink") && method == QLatin1String("onStatus")) {
        const QJsonObject status = obj.value(QStringLiteral("status")).toObject();
        const QString code = status.value(QStringLiteral("code")).toString();
        if (code == QLatin1String("NetConnection.Connect.Rejected")
            || code == QLatin1String("NetConnection.Connect.Failed")
            || (code == QLatin1String("NetConnection.Connect.Closed") && !m_connected)) {
            m_connecting = false;
            m_connected = false;
            m_lastError = tr("سرور اتصال زنده را نپذیرفت (%1) — لطفاً صفحهٔ کلاس را در نمای وب باز یا رفرش کنید.").arg(code);
            m_statusText = tr("اتصال رد شد");
            emit stateChanged();
        }
        return;
    }

    // 2. Responder results (e.g. FtChat getHistory)
    if (msgType == QLatin1String("NCSink") && method == QLatin1String("onResponder")) {
        const int responderId = obj.value(QStringLiteral("responderId")).toInt(-1);
        if (m_chatHistoryResponders.remove(responderId)
            && obj.value(QStringLiteral("responseType")).toString() == QLatin1String("result")) {
            const QJsonObject arg0 = obj.value(QStringLiteral("params")).toObject()
                                         .value(QStringLiteral("arg_0")).toObject();
            const QJsonValue histVal = arg0.contains(QStringLiteral("history"))
                ? arg0.value(QStringLiteral("history"))
                : QJsonValue(arg0);
            if (histVal.isObject()) {
                const QJsonObject histObj = histVal.toObject();
                QList<int> numericKeys;
                QStringList otherKeys;
                for (auto it = histObj.constBegin(); it != histObj.constEnd(); ++it) {
                    bool ok = false;
                    const int idx = it.key().toInt(&ok);
                    if (ok) {
                        numericKeys.append(idx);
                    } else {
                        otherKeys.append(it.key());
                    }
                }
                std::sort(numericKeys.begin(), numericKeys.end());
                for (int idx : numericKeys) {
                    const QJsonValue entry = histObj.value(QString::number(idx));
                    if (entry.isObject()) {
                        parseChatMessageObject(entry.toObject());
                    }
                }
                for (const QString &k : otherKeys) {
                    const QJsonValue entry = histObj.value(k);
                    if (entry.isObject()) {
                        parseChatMessageObject(entry.toObject());
                    }
                }
            } else if (histVal.isArray()) {
                const QJsonArray arr = histVal.toArray();
                for (const QJsonValue &entry : arr) {
                    if (entry.isObject()) {
                        parseChatMessageObject(entry.toObject());
                    }
                }
            }
        }
        return;
    }

    // 3. Login accepted -> subscribe to core SharedObjects
    if (method == QLatin1String("onCommand")
        && (command == QLatin1String("loginHandler") || command == QLatin1String("loginHandler2"))) {
        const QJsonObject arg0 = obj.value(QStringLiteral("params")).toObject()
                                     .value(QStringLiteral("arg_0")).toObject();
        const QString cmdStatus = arg0.value(QStringLiteral("command")).toString();
        const QJsonObject regVals = arg0.value(QStringLiteral("registerMeetingValues")).toObject();
        const QString regName = regVals.value(QStringLiteral("name")).toString();
        if (!regName.isEmpty()) {
            m_roomName = regName;
            emit roomInfoChanged();
        }
        if (cmdStatus == QLatin1String("accepted")) {
            m_connecting = false;
            m_connected = true;
            m_userName = arg0.value(QStringLiteral("userName")).toString();
            m_userRole = arg0.value(QStringLiteral("role")).toString();
            m_userId = QString::number(static_cast<qint64>(arg0.value(QStringLiteral("userID")).toDouble()));
            m_statusText = tr("متصل به کلاس زنده (%1)").arg(m_serverHost);
            m_telemetryTimer.start();
            emit stateChanged();
            emit roomInfoChanged();
            subscribeCoreSharedObjects();
        } else {
            m_connecting = false;
            m_connected = false;
            if (cmdStatus == QLatin1String("namedOrganizerViewer") || cmdStatus == QLatin1String("wait")) {
                m_lastError = tr("میزبان (استاد) هنوز وارد این اتاق نشده است یا کلاس در انتظار شروع است (%1).").arg(cmdStatus);
                m_statusText = tr("در انتظار ورود میزبان");
            } else if (cmdStatus == QLatin1String("onHold")) {
                m_lastError = tr("در صف انتظار ورود به اتاق قرار دارید (%1).").arg(cmdStatus);
                m_statusText = tr("در صف انتظار");
            } else if (cmdStatus == QLatin1String("ended")) {
                m_lastError = tr("این کلاس به پایان رسیده است (%1).").arg(cmdStatus);
                m_statusText = tr("کلاس پایان یافته");
            } else {
                m_lastError = tr("ورود به اتاق پذیرفته نشد (%1)").arg(cmdStatus);
                m_statusText = tr("دسترسی رد شد");
            }
            emit stateChanged();
        }
        return;
    }

    // 4. FtChatClass<podID>.onReceiveMessage server command
    if (method == QLatin1String("onCommand")
        && (command.endsWith(QLatin1String("onReceiveMessage"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("receiveMessage"), Qt::CaseInsensitive))) {
        const QJsonObject params = obj.value(QStringLiteral("params")).toObject();
        const QJsonValue arg0 = params.value(QStringLiteral("arg_0"));
        if (arg0.isObject()) {
            parseChatMessageObject(arg0.toObject());
        } else if (arg0.isArray() && !arg0.toArray().isEmpty() && arg0.toArray().at(0).isObject()) {
            parseChatMessageObject(arg0.toArray().at(0).toObject());
        }
        return;
    }

    // 5. SharedObject changeList sync (attendees, streams, chat pods)
    if (obj.contains(QStringLiteral("changeList"))) {
        QString soName = obj.value(QStringLiteral("name")).toString();
        if (soName.isEmpty()) {
            soName = obj.value(QStringLiteral("soName")).toString();
        }
        const QJsonArray changes = obj.value(QStringLiteral("changeList")).toArray();

        bool attendeesUpdated = false;
        for (const QJsonValue &v : changes) {
            const QJsonObject ch = v.toObject();
            const QString code = ch.value(QStringLiteral("code")).toString();
            const QString key = ch.value(QStringLiteral("name")).toString();
            const QJsonValue newVal = ch.value(QStringLiteral("newValue"));

            // Attendees list (gShell_users)
            if (soName.contains(QLatin1String("gShell_users")) || newVal.toObject().contains(QStringLiteral("fullName"))) {
                if (code == QLatin1String("delete")) {
                    m_attendeeMap.remove(key);
                    attendeesUpdated = true;
                } else if (newVal.isObject()) {
                    const QJsonObject u = newVal.toObject();
                    const QString name = u.value(QStringLiteral("fullName")).toString().trimmed();
                    if (!name.isEmpty()) {
                        QVariantMap row;
                        row.insert(QStringLiteral("id"), key);
                        row.insert(QStringLiteral("name"), name);
                        row.insert(QStringLiteral("role"), u.value(QStringLiteral("role")).toString(QStringLiteral("viewer")));
                        m_attendeeMap.insert(key, row);
                        attendeesUpdated = true;
                    }
                }
            }

            // Active media streams (streamList)
            const QJsonObject newObj = newVal.toObject();
            const QString descStreamName = newObj.value(QStringLiteral("streamName")).toString().trimmed();
            const QString descStreamType = newObj.value(QStringLiteral("streamType")).toString().trimmed();
            if (soName.contains(QLatin1String("streamList"))
                || key.contains(QLatin1String("cameraVoip_"))
                || key.contains(QLatin1String("screenshare_"))
                || descStreamType == QLatin1String("cameraVoip")
                || descStreamType == QLatin1String("screenshare")) {
                if (code != QLatin1String("delete")) {
                    QString sName = !descStreamName.isEmpty() ? descStreamName : key;
                    if (!sName.startsWith(QLatin1String("public/")) && !sName.startsWith(QLatin1String("presenters/"))) {
                        if (sName.contains(QLatin1String("cameraVoip_"))
                            || sName.contains(QLatin1String("screenshare_"))
                            || descStreamType == QLatin1String("cameraVoip")
                            || descStreamType == QLatin1String("screenshare")) {
                            sName = QStringLiteral("public/all/") + sName;
                        }
                    }
                    if (!sName.isEmpty()) {
                        subscribeStream(sName);
                    }
                }
            }

            // Discover Chat SharedObject names from gShell_objects (FtChat -> public/all/<podID>_message)
            if (soName.contains(QLatin1String("gShell_objects")) && newVal.isObject()) {
                const QJsonObject pod = newVal.toObject();
                const QString podType = pod.value(QStringLiteral("type")).toString();
                if ((podType.compare(QLatin1String("FtChat"), Qt::CaseInsensitive) == 0
                     || podType.contains(QLatin1String("Chat"), Qt::CaseInsensitive))
                    && m_activeChatPodId.isEmpty() && !key.isEmpty()) {
                    m_activeChatPodId = key;
                    m_activeChatSoName = QStringLiteral("public/all/%1_message").arg(key);
                    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                              {QStringLiteral("method"), QStringLiteral("createAndConnectSharedObject")},
                              {QStringLiteral("soName"), m_activeChatSoName},
                              {QStringLiteral("persistence"), false}});

                    const int histRespId = m_nextResponderId++;
                    m_chatHistoryResponders.insert(histRespId);
                    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                              {QStringLiteral("method"), QStringLiteral("call")},
                              {QStringLiteral("method-name"), QStringLiteral("clientToServerCall")},
                              {QStringLiteral("params"), QJsonArray{key, QStringLiteral("getHistory"), QJsonArray{}}},
                              {QStringLiteral("responderId"), histRespId}});
                }
            }
        }

        if (attendeesUpdated) {
            rebuildAttendeesVariant();
        }
        return;
    }

    // 6. Incoming chat messages via SharedObject onData (cmdString: "message" / "receiveMessage")
    const QString cmdString = obj.value(QStringLiteral("cmdString")).toString();
    if (cmdString.compare(QLatin1String("message"), Qt::CaseInsensitive) == 0
        || cmdString.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
        || cmdString.contains(QLatin1String("Message"), Qt::CaseInsensitive)) {
        const QJsonObject params = obj.value(QStringLiteral("params")).toObject();
        const QJsonObject arg0 = params.value(QStringLiteral("arg_0")).toObject();
        parseChatMessageObject(arg0);
    }
}

void LiveRoomClient::handleBinaryMessage(const QByteArray &data)
{
    ++m_binaryPacketsCount;
    m_binaryBytesCount += data.size();

    const auto frame = LibreConnect::LiveFrameDemuxer::demux(data);
    if (frame.valid) {
        auto it = m_streamsByNsId.find(frame.nsId);
        if (it != m_streamsByNsId.end()) {
            it->packets += 1;
            it->bytes += frame.payload.size();
        }
    }
    m_telemetryDirty = true;
}

void LiveRoomClient::sendChatMessage(const QString &text)
{
    const QString clean = text.trimmed();
    if (!m_connected || clean.isEmpty()) {
        return;
    }

    if (!m_activeChatPodId.isEmpty()) {
        const QJsonArray chatArgs{0, clean, -1, QStringLiteral("Default"), -1};
        sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                  {QStringLiteral("method"), QStringLiteral("call")},
                  {QStringLiteral("method-name"), QStringLiteral("clientToServerCall")},
                  {QStringLiteral("params"), QJsonArray{m_activeChatPodId, QStringLiteral("sendMessage"), chatArgs}},
                  {QStringLiteral("responderId"), m_nextResponderId++}});
        m_pendingLocalChatTexts.append(clean);
    } else {
        QJsonObject payload;
        payload.insert(QStringLiteral("msg"), clean);
        payload.insert(QStringLiteral("userName"), m_userName);
        sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                  {QStringLiteral("method"), QStringLiteral("call")},
                  {QStringLiteral("method-name"), QStringLiteral("sendChatMessage")},
                  {QStringLiteral("params"), QJsonArray{payload}},
                  {QStringLiteral("responderId"), m_nextResponderId++}});
    }

    appendChatMessage(m_userName.isEmpty() ? tr("شما") : m_userName, clean, false);
}

void LiveRoomClient::toggleRaiseHand()
{
    if (!m_connected) {
        return;
    }
    m_handRaised = !m_handRaised;
    const QJsonArray reqArgs{m_userId.toLongLong(), m_handRaised, m_userName};
    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("call")},
              {QStringLiteral("method-name"), QStringLiteral("userMgrCall")},
              {QStringLiteral("params"), QJsonArray{QStringLiteral("raiseHandQueueRequest"), reqArgs}},
              {QStringLiteral("responderId"), m_nextResponderId++}});
    emit roomInfoChanged();
}

void LiveRoomClient::rebuildAttendeesVariant()
{
    QVariantList list;
    list.reserve(m_attendeeMap.size());
    for (auto it = m_attendeeMap.cbegin(); it != m_attendeeMap.cend(); ++it) {
        list.append(it.value());
    }
    m_attendees = list;
    emit attendeesChanged();
}

void LiveRoomClient::rebuildStreamsVariant()
{
    QVariantList list;
    list.reserve(m_streamsByNsId.size());
    for (auto it = m_streamsByNsId.cbegin(); it != m_streamsByNsId.cend(); ++it) {
        QVariantMap row;
        row.insert(QStringLiteral("nsId"), it->nsId);
        row.insert(QStringLiteral("streamName"), it->streamName);
        row.insert(QStringLiteral("kind"), it->kind);
        row.insert(QStringLiteral("packets"), it->packets);
        row.insert(QStringLiteral("bytes"), it->bytes);
        list.append(row);
    }
    m_activeStreams = list;
    emit streamsChanged();
}
