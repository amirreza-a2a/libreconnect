#include "LiveRoomClient.h"
#include "DeepLinkParser.h"
#include "LiveFrameDemuxer.h"
#include "WebSessionManager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
    m_activeChatSoName.clear();
    m_attendeeMap.clear();
    m_streamsByNsId.clear();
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

    // Copy host cookies from WebSessionManager properly via setCookiesFromUrl + explicit Cookie header
    auto *jar = new QNetworkCookieJar(&m_nam);
    QByteArray cookieHeader;
    if (auto *session = qobject_cast<WebSessionManager *>(webSessionObj)) {
        QList<QNetworkCookie> hostCookies = session->cookiesForHost(parsed.host);
        for (QNetworkCookie &c : hostCookies) {
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
        }
        jar->setCookiesFromUrl(hostCookies, targetUrl);
        cookieHeader = session->cookieHeaderForHost(parsed.host);
    }
    if (!parsed.sessionToken.isEmpty()) {
        QNetworkCookie tok(QByteArrayLiteral("BREEZESESSION"), parsed.sessionToken.toUtf8());
        tok.setDomain(parsed.host);
        tok.setPath(QStringLiteral("/"));
        jar->setCookiesFromUrl({tok}, targetUrl);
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
            QString::fromUtf8(bodyBytes), originUrl, host);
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
    const QString ticket = bootstrapMap.value(QStringLiteral("ticket")).toString().trimmed();
    const QString rtmpUrl = bootstrapMap.value(QStringLiteral("rtmpUrl")).toString().trimmed();
    QString wsUrl = bootstrapMap.value(QStringLiteral("wsUrl")).toString().trimmed();
    QString originUrl = bootstrapMap.value(QStringLiteral("originUrl")).toString().trimmed();
    QString host = bootstrapMap.value(QStringLiteral("host")).toString().trimmed().toLower();
    QString swfUrl = bootstrapMap.value(QStringLiteral("swfUrl")).toString().trimmed();
    const QString roomName = bootstrapMap.value(QStringLiteral("roomName")).toString().trimmed();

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
    rebuildStreamsVariant();

    sendJson({{QStringLiteral("type"), QStringLiteral("NSFunc")},
              {QStringLiteral("method"), QStringLiteral("play")},
              {QStringLiteral("nsId"), nsId},
              {QStringLiteral("streamName"), streamName},
              {QStringLiteral("start"), -1},
              {QStringLiteral("length"), -1},
              {QStringLiteral("reset"), 1},
              {QStringLiteral("mediaAvailable"), true}});
}

void LiveRoomClient::handleTextMessage(const QString &message)
{
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString method = obj.value(QStringLiteral("method")).toString();
    const QString command = obj.value(QStringLiteral("command")).toString();

    // 1. Login accepted -> subscribe to core SharedObjects
    if (method == QLatin1String("onCommand") && command == QLatin1String("loginHandler")) {
        const QJsonObject arg0 = obj.value(QStringLiteral("params")).toObject()
                                    .value(QStringLiteral("arg_0")).toObject();
        const QString cmdStatus = arg0.value(QStringLiteral("command")).toString();
        if (cmdStatus == QLatin1String("accepted")) {
            m_connecting = false;
            m_connected = true;
            m_userName = arg0.value(QStringLiteral("userName")).toString();
            m_userRole = arg0.value(QStringLiteral("role")).toString();
            m_userId = QString::number(static_cast<qint64>(arg0.value(QStringLiteral("userID")).toDouble()));
            const QJsonObject regVals = arg0.value(QStringLiteral("registerMeetingValues")).toObject();
            const QString regName = regVals.value(QStringLiteral("name")).toString();
            if (!regName.isEmpty()) {
                m_roomName = regName;
            }
            m_statusText = tr("متصل به کلاس زنده (%1)").arg(m_serverHost);
            m_telemetryTimer.start();
            emit stateChanged();
            emit roomInfoChanged();
            subscribeCoreSharedObjects();
        } else {
            m_connecting = false;
            m_connected = false;
            m_lastError = tr("ورود به اتاق پذیرفته نشد (%1)").arg(cmdStatus);
            m_statusText = tr("دسترسی رد شد");
            emit stateChanged();
        }
        return;
    }

    // 2. SharedObject changeList sync (attendees, streams, chat pods)
    if (obj.contains(QStringLiteral("changeList"))) {
        const QString soName = obj.value(QStringLiteral("soName")).toString();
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
            if (soName.contains(QLatin1String("streamList"))
                || key.contains(QLatin1String("cameraVoip_"))
                || key.contains(QLatin1String("screenshare_"))) {
                if (code != QLatin1String("delete")) {
                    QString sName = key;
                    if (!sName.startsWith(QLatin1String("public/")) && !sName.startsWith(QLatin1String("presenters/"))) {
                        if (sName.contains(QLatin1String("cameraVoip_")) || sName.contains(QLatin1String("screenshare_"))) {
                            sName = QStringLiteral("public/all/") + sName;
                        }
                    }
                    if (sName.contains(QLatin1String("cameraVoip_")) || sName.contains(QLatin1String("screenshare_"))) {
                        subscribeStream(sName);
                    }
                }
            }

            // Discover Chat SharedObject names from gShell_objects
            if (soName.contains(QLatin1String("gShell_objects")) && newVal.isObject()) {
                const QJsonObject pod = newVal.toObject();
                const QString podType = pod.value(QStringLiteral("type")).toString();
                if (podType.contains(QLatin1String("Chat"), Qt::CaseInsensitive) && m_activeChatSoName.isEmpty()) {
                    const QString chatSo = QStringLiteral("public/all/%1_chat").arg(key);
                    m_activeChatSoName = chatSo;
                    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                              {QStringLiteral("method"), QStringLiteral("createAndConnectSharedObject")},
                              {QStringLiteral("soName"), chatSo},
                              {QStringLiteral("persistence"), false}});
                }
            }
        }

        if (attendeesUpdated) {
            rebuildAttendeesVariant();
        }
        return;
    }

    // 3. Incoming chat messages (onData / sendChatMessage / receiveMessage)
    const QString cmdString = obj.value(QStringLiteral("cmdString")).toString();
    if (cmdString.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
        || cmdString.contains(QLatin1String("Message"), Qt::CaseInsensitive)) {
        const QJsonObject params = obj.value(QStringLiteral("params")).toObject();
        const QJsonObject arg0 = params.value(QStringLiteral("arg_0")).toObject();
        const QString text = arg0.value(QStringLiteral("msg")).toString().trimmed().isEmpty()
            ? arg0.value(QStringLiteral("text")).toString().trimmed()
            : arg0.value(QStringLiteral("msg")).toString().trimmed();
        if (!text.isEmpty()) {
            QVariantMap msg;
            msg.insert(QStringLiteral("sender"),
                       arg0.value(QStringLiteral("userName")).toString(
                           arg0.value(QStringLiteral("sender")).toString(tr("کاربر"))));
            msg.insert(QStringLiteral("text"), text);
            msg.insert(QStringLiteral("time"), QTime::currentTime().toString(QStringLiteral("HH:mm")));
            m_liveChatMessages.append(msg);
            while (m_liveChatMessages.size() > kMaxLiveChatHistory) {
                m_liveChatMessages.removeFirst();
            }
            emit chatChanged();
        }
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

    QJsonObject payload;
    payload.insert(QStringLiteral("msg"), clean);
    payload.insert(QStringLiteral("userName"), m_userName);

    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("call")},
              {QStringLiteral("method-name"), QStringLiteral("sendChatMessage")},
              {QStringLiteral("params"), QJsonArray{payload}},
              {QStringLiteral("responderId"), m_nextResponderId++}});

    QVariantMap localMsg;
    localMsg.insert(QStringLiteral("sender"), m_userName.isEmpty() ? tr("شما") : m_userName);
    localMsg.insert(QStringLiteral("text"), clean);
    localMsg.insert(QStringLiteral("time"), QTime::currentTime().toString(QStringLiteral("HH:mm")));
    m_liveChatMessages.append(localMsg);
    while (m_liveChatMessages.size() > kMaxLiveChatHistory) {
        m_liveChatMessages.removeFirst();
    }
    emit chatChanged();
}

void LiveRoomClient::toggleRaiseHand()
{
    if (!m_connected) {
        return;
    }
    m_handRaised = !m_handRaised;
    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("call")},
              {QStringLiteral("method-name"), QStringLiteral("setUserStatus")},
              {QStringLiteral("params"), QJsonArray{m_handRaised ? QStringLiteral("raiseHand") : QStringLiteral("clearStatus")}},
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
