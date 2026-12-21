#include "LiveRoomClient.h"
#include "DeepLinkParser.h"
#include "FormatUtils.h"
#include "LiveFrameDemuxer.h"
#include "LiveMediaPublisher.h"
#include "LiveProtocolCodec.h"
#include "LiveSessionRecorder.h"
#include "WebSessionManager.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <chrono>
#include <utility>

namespace {

constexpr std::chrono::milliseconds kBootstrapTimeout{20000};
constexpr int kMaxDebugSoSyncLogs = 20;
constexpr int kMaxDebugControlLogs = 10;

bool isLiveDebugEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
}

} // namespace

LiveRoomClient::LiveRoomClient(QObject *parent)
    : QObject(parent)
{
    m_statusText = tr("آمادهٔ اتصال نیتیو");
    m_telemetryTimer.setInterval(500);
    connect(&m_telemetryTimer, &QTimer::timeout, this, [this]() {
        checkStaleWebcamStreams();
        if (m_telemetryDirty) {
            m_telemetryDirty = false;
            rebuildStreamsVariant();
            emit telemetryChanged();
        }
    });

    m_recordingTimer.setInterval(1000);
    connect(&m_recordingTimer, &QTimer::timeout, this, [this]() {
        if (m_recordingState != RecordingActive || !m_recorder) {
            return;
        }
        m_recordingDurationSec = static_cast<int>(m_recordingElapsed.elapsed() / 1000);
        m_recordingBytesWritten = m_recorder->bytesWritten();
        emit recordingTelemetryChanged();
    });

    m_mediaPublisher = new LibreConnect::LiveMediaPublisher(this);
    connect(m_mediaPublisher, &LibreConnect::LiveMediaPublisher::audioTagReady,
            this, &LiveRoomClient::onPublisherAudioTag);
    connect(m_mediaPublisher, &LibreConnect::LiveMediaPublisher::videoTagReady,
            this, &LiveRoomClient::onPublisherVideoTag);
    connect(m_mediaPublisher, &LibreConnect::LiveMediaPublisher::audioError, this, [this](const QString &msg) {
        m_publishError = msg;
        if (m_wantPublishAudio || m_publishingAudio) {
            setPublishAudioEnabled(false);
        } else {
            emit publishStateChanged();
        }
    });
    connect(m_mediaPublisher, &LibreConnect::LiveMediaPublisher::videoError, this, [this](const QString &msg) {
        m_publishError = msg;
        if (m_wantPublishVideo || m_publishingVideo) {
            setPublishVideoEnabled(false);
        } else {
            emit publishStateChanged();
        }
    });
}

LiveRoomClient::~LiveRoomClient()
{
    disconnectInternal(EmitPolicy::Silent, FallbackPolicy::Clear);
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
    disconnectInternal(EmitPolicy::EmitSignals, FallbackPolicy::Clear);
}

void LiveRoomClient::disconnectInternal(EmitPolicy emitPolicy, FallbackPolicy fallbackPolicy)
{
    ++m_connectAttemptId;
    m_telemetryTimer.stop();
    m_telemetryDirty = false;
    m_pendingAutoRecord = false;

    const bool shouldEmit = (emitPolicy == EmitPolicy::EmitSignals);
    if (shouldEmit) {
        stopRecording();
    } else if (m_recorder) {
        m_recordingTimer.stop();
        m_recorder->finalizeSyncOnShutdown();
    }

    // Unpublish & send closeStream/deleteStream while socket is still open
    teardownPublishNetStream(true);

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

    m_mediaRelay.clear();
    m_roomState.reset();

    m_bootstrapInfo = LibreConnect::LiveRoomBootstrapInfo{};
    m_connecting = false;
    m_connected = false;
    m_handRaised = false;
    m_nextResponderId = 1;
    m_nextNsCounter = 0;
    m_debugSoSyncCount = 0;
    m_debugControlCount = 0;
    m_debugChatCmdCount = 0;
    m_debugResponderCount = 0;
    m_debugDumpedUsersEvent = false;
    m_debugDumpedObjectsEvent = false;
    m_debugDumpedChatEvent = false;
    if (fallbackPolicy == FallbackPolicy::Clear) {
        m_usedCapturedBootstrap = false;
        m_didFreshFallback = false;
        m_didWebViewFetchFallback = false;
        m_fallbackRoomUrl.clear();
        m_fallbackWebSession = nullptr;
    }
    m_pendingPlayByNsId.clear();
    m_attendees.clear();
    m_activeStreams.clear();
    m_binaryPacketsCount = 0;
    m_binaryBytesCount = 0;
    m_unsupportedVideoNotice.clear();
    m_unsupportedWebcamNotice.clear();
    m_publishError.clear();
    m_statusText = tr("اتصال نیتیو قطع است");

    if (shouldEmit) {
        emit stateChanged();
        emit roomInfoChanged();
        emit attendeesChanged();
        emit streamsChanged();
        emit chatChanged();
        emit telemetryChanged();
        emit liveMediaUrlsChanged();
        emit publishRightsChanged();
        emit publishStateChanged();
    }
}

void LiveRoomClient::connectToRoom(const QString &roomUrl, QObject *webSessionObj)
{
    disconnectInternal(EmitPolicy::EmitSignals, FallbackPolicy::Clear);
    resetFinishedRecordingState();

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
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Auth] connectToRoom invalid URL=%1 reason=%2")
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(roomUrl),
                                          parsed.errorMessage);
        }
        m_lastError = parsed.errorMessage;
        m_statusText = tr("آدرس کلاس معتبر نیست");
        emit stateChanged();
        return;
    }

    if (LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(parsed.roomUrl)) {
        if (isLiveDebugEnabled()) {
            const QUrl u(parsed.roomUrl);
            qInfo().noquote() << QStringLiteral("[LiveDebug Auth] connectToRoom rejected LMS wrapper origin=%1 path=%2")
                                     .arg(parsed.originUrl, u.path());
        }
        m_lastError = tr("این آدرس یک صفحهٔ واسط سامانهٔ آموزشی (LMS/مودل) است؛ ابتدا از «نمای وب» وارد کلاس شوید تا به سرور ادوبی کانکت منتقل شوید، سپس «نمای نیتیو» را بزنید.");
        m_statusText = tr("آدرس واسط LMS است");
        emit stateChanged();
        return;
    }

    // Fast path: if the URL itself already carries swfUrl=/ticket= (e.g. /common/meetinghtml/index.html?swfUrl=...)
    if (roomUrl.contains(QLatin1String("swfUrl="), Qt::CaseInsensitive)) {
        const auto directSwf = LibreConnect::LiveRoomBootstrap::parseSwfParam(
            roomUrl, parsed.originUrl, parsed.host);
        if (directSwf.valid) {
            m_bootstrapInfo = directSwf;
            m_connecting = true;
            m_connected = false;
            m_lastError.clear();
            m_serverHost = directSwf.host;
            m_roomName = directSwf.roomName;
            emit stateChanged();
            emit roomInfoChanged();
            startWebSocket(directSwf);
            return;
        }
    }

    m_connecting = true;
    m_connected = false;
    m_lastError.clear();
    m_serverHost = parsed.host;
    m_roomName.clear();
    m_statusText = tr("در حال دریافت بلیط ورود زنده از %1...").arg(parsed.host);
    emit stateChanged();
    emit roomInfoChanged();

    auto *session = qobject_cast<WebSessionManager *>(webSessionObj);
    if (session) {
        const int attemptId = m_connectAttemptId;
        const QString roomUrlCopy = parsed.roomUrl;
        const QString originCopy = parsed.originUrl;
        const QString hostCopy = parsed.host;
        const QString tokenCopy = parsed.sessionToken;
        const bool httpsCopy = parsed.useHttps;
        const QPointer<WebSessionManager> sessionPtr(session);

        session->syncCookiesForHost(parsed.host, this, [this, attemptId, roomUrlCopy, originCopy, hostCopy, tokenCopy, httpsCopy, sessionPtr]() {
            if (attemptId != m_connectAttemptId) {
                return;
            }
            startHttpBootstrap(roomUrlCopy, originCopy, hostCopy, tokenCopy, httpsCopy, sessionPtr.data());
        });
    } else {
        startHttpBootstrap(parsed.roomUrl, parsed.originUrl, parsed.host, parsed.sessionToken, parsed.useHttps, nullptr);
    }
#endif
}

void LiveRoomClient::startHttpBootstrap(const QString &roomUrl,
                                        const QString &originUrl,
                                        const QString &host,
                                        const QString &sessionToken,
                                        bool useHttps,
                                        WebSessionManager *session)
{
    QUrl targetUrl(roomUrl);
    if (!roomUrl.contains(QLatin1String("html-view="), Qt::CaseInsensitive)) {
        QString q = targetUrl.query();
        if (!q.isEmpty()) {
            q.append(QLatin1Char('&'));
        }
        q.append(QStringLiteral("html-view=true"));
        targetUrl.setQuery(q);
    }

    auto *jar = new QNetworkCookieJar(&m_nam);
    QByteArray cookieHeader;
    QStringList hostCookieNames;
    qsizetype hostCookieCount = 0;
    bool hasBreezeSession = !sessionToken.isEmpty();

    if (session) {
        hasBreezeSession = hasBreezeSession || session->hasBreezeSessionForHost(host);
        session->syncCookiesIntoJar(jar, host, true);
        const QList<QNetworkCookie> hostCookies = session->cookiesForHost(host);
        hostCookieCount = hostCookies.size();
        for (const QNetworkCookie &c : hostCookies) {
            const QString cName = QString::fromUtf8(c.name()).trimmed();
            if (!cName.isEmpty() && !hostCookieNames.contains(cName)) {
                hostCookieNames.append(cName);
            }
        }
        cookieHeader = session->cookieHeaderForHost(host);
    }
    if (!sessionToken.isEmpty()) {
        QNetworkCookie tok(QByteArrayLiteral("BREEZESESSION"), sessionToken.toUtf8());
        tok.setDomain(host);
        tok.setPath(QStringLiteral("/"));
        tok.setSecure(useHttps);
        tok.setHttpOnly(true);
        jar->insertCookie(tok);
        ++hostCookieCount;
        if (!hostCookieNames.contains(QStringLiteral("BREEZESESSION"))) {
            hostCookieNames.append(QStringLiteral("BREEZESESSION"));
        }
        if (!cookieHeader.contains("BREEZESESSION=")) {
            if (!cookieHeader.isEmpty()) {
                cookieHeader.append("; ");
            }
            cookieHeader.append("BREEZESESSION=");
            cookieHeader.append(sessionToken.toUtf8());
        }
    }
    m_nam.setCookieJar(jar);

    QNetworkRequest req(targetUrl);
    req.setHeader(QNetworkRequest::UserAgentHeader, LibreConnect::LiveRoomBootstrap::defaultChromeUserAgent());
    if (!cookieHeader.isEmpty() && jar->cookiesForUrl(targetUrl).isEmpty()) {
        req.setRawHeader("Cookie", cookieHeader);
    }
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(static_cast<int>(kBootstrapTimeout.count()));

    QNetworkReply *reply = m_nam.get(req);
    m_bootstrapReply = reply;
    const QPointer<QNetworkReply> replyPtr(reply);
    const QString requestUrlStr = targetUrl.toString();
    auto redirectCount = std::make_shared<int>(0);

    connect(reply, &QNetworkReply::redirected, this, [redirectCount](const QUrl &url) {
        ++(*redirectCount);
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Auth] HTTP bootstrap redirect #%1 -> %2")
                                     .arg(*redirectCount)
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(url.toString()));
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, replyPtr, originUrl, host, hasBreezeSession, hostCookieCount, hostCookieNames, requestUrlStr, redirectCount]() {
        if (!replyPtr || m_bootstrapReply != replyPtr) {
            if (replyPtr) {
                replyPtr->deleteLater();
            }
            return;
        }
        m_bootstrapReply = nullptr;

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const int httpStatus = replyPtr->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString finalUrl = replyPtr->url().toString();
        const QByteArray bodyBytes = replyPtr->readAll();
        replyPtr->deleteLater();

        const QUrl reqParsed(requestUrlStr);
        const QString targetPath = reqParsed.path().isEmpty() ? QStringLiteral("/") : reqParsed.path();

        if (netErr != QNetworkReply::NoError && bodyBytes.isEmpty()) {
            const bool isNotFound = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
            const bool isAuthErr = (httpStatus == 401 || httpStatus == 403
                                    || netErr == QNetworkReply::AuthenticationRequiredError
                                    || netErr == QNetworkReply::ContentAccessDenied);
            if (isLiveDebugEnabled()) {
                qInfo().noquote() << QStringLiteral(
                    "[LiveDebug Auth] HTTP bootstrap failed: targetOrigin=%1 targetPath=%2 reqUrl=%3 httpStatus=%4 redirects=%5 cookies=%6 names=[%7] hasBreezeSession=%8 finalUrl=%9 loginPageDetected=0 netErr=%10 reason=%11")
                    .arg(originUrl, targetPath, LibreConnect::FormatUtils::redactUrlForDebug(requestUrlStr))
                    .arg(httpStatus)
                    .arg(*redirectCount)
                    .arg(hostCookieCount)
                    .arg(hostCookieNames.join(QLatin1Char(',')))
                    .arg(hasBreezeSession ? 1 : 0)
                    .arg(LibreConnect::FormatUtils::redactUrlForDebug(finalUrl))
                    .arg(static_cast<int>(netErr))
                    .arg(errStr);
            }
            if (isAuthErr && !m_didWebViewFetchFallback) {
                m_didWebViewFetchFallback = true;
                m_connecting = true;
                m_connected = false;
                m_lastError.clear();
                m_statusText = tr("در حال دریافت بلیط تازه از نشست نمای وب...");
                emit stateChanged();
                emit freshBootstrapFromWebViewRequested(requestUrlStr);
                return;
            }
            m_connecting = false;
            if (isNotFound) {
                m_lastError = tr("صفحهٔ کلاس روی این سرور پیدا نشد (کد ۴۰۴) — آدرس اتاق کلاس یا سرور را بررسی کنید.");
            } else if (isAuthErr) {
                m_lastError = tr("نشست کلاس منقضی شده یا دسترسی مجاز نیست (کد %1) — لطفاً یک‌بار در «نمای وب» وارد کلاس شوید.")
                                  .arg(httpStatus > 0 ? QString::number(httpStatus) : QStringLiteral("۴۰۱/۴۰۳"));
            } else {
                m_lastError = tr("خطا در اتصال به سرور: %1").arg(errStr);
            }
            m_statusText = tr("خطا در دریافت صفحهٔ کلاس");
            emit stateChanged();
            return;
        }

        if (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError) {
            if (isLiveDebugEnabled()) {
                qInfo().noquote() << QStringLiteral(
                    "[LiveDebug Auth] HTTP bootstrap 404: targetOrigin=%1 targetPath=%2 reqUrl=%3 httpStatus=%4 redirects=%5 cookies=%6 names=[%7] hasBreezeSession=%8 finalUrl=%9")
                    .arg(originUrl, targetPath, LibreConnect::FormatUtils::redactUrlForDebug(requestUrlStr))
                    .arg(httpStatus)
                    .arg(*redirectCount)
                    .arg(hostCookieCount)
                    .arg(hostCookieNames.join(QLatin1Char(',')))
                    .arg(hasBreezeSession ? 1 : 0)
                    .arg(LibreConnect::FormatUtils::redactUrlForDebug(finalUrl));
            }
            m_connecting = false;
            m_lastError = tr("صفحهٔ کلاس روی این سرور پیدا نشد (کد ۴۰۴) — آدرس اتاق کلاس یا سرور را بررسی کنید.");
            m_statusText = tr("صفحهٔ کلاس پیدا نشد (۴۰۴)");
            emit stateChanged();
            return;
        }

        auto info = LibreConnect::LiveRoomBootstrap::parseHtmlBootstrap(
            QString::fromUtf8(bodyBytes), originUrl, host, finalUrl);
        if (!info.valid && (httpStatus == 401 || httpStatus == 403)) {
            info.loginPageDetected = true;
        }
        if (!info.valid) {
            if (isLiveDebugEnabled()) {
                qInfo().noquote() << QStringLiteral(
                    "[LiveDebug Auth] HTTP bootstrap invalid: targetOrigin=%1 targetPath=%2 reqUrl=%3 httpStatus=%4 redirects=%5 cookies=%6 names=[%7] hasBreezeSession=%8 finalUrl=%9 loginPageDetected=%10 netErr=%11 reason=%12")
                    .arg(originUrl, targetPath, LibreConnect::FormatUtils::redactUrlForDebug(requestUrlStr))
                    .arg(httpStatus)
                    .arg(*redirectCount)
                    .arg(hostCookieCount)
                    .arg(hostCookieNames.join(QLatin1Char(',')))
                    .arg(hasBreezeSession ? 1 : 0)
                    .arg(LibreConnect::FormatUtils::redactUrlForDebug(finalUrl))
                    .arg(info.loginPageDetected ? 1 : 0)
                    .arg(static_cast<int>(netErr))
                    .arg(info.errorMessage);
            }
            if (info.loginPageDetected && !m_didWebViewFetchFallback) {
                m_didWebViewFetchFallback = true;
                m_connecting = true;
                m_connected = false;
                m_lastError.clear();
                m_statusText = tr("در حال دریافت بلیط تازه از نشست نمای وب...");
                emit stateChanged();
                emit freshBootstrapFromWebViewRequested(requestUrlStr);
                return;
            }
            m_connecting = false;
            if (info.loginPageDetected && hasBreezeSession) {
                m_lastError = tr("نشست کلاس نیاز به تازه‌سازی دارد — لطفاً صفحهٔ کلاس را در «نمای وب» یک‌بار رفرش (↻) کنید تا بلیط زنده ثبت شود.");
            } else {
                m_lastError = info.errorMessage;
            }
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
}

bool LiveRoomClient::connectWithBootstrap(const QVariantMap &bootstrapMap,
                                          const QString &fallbackRoomUrl,
                                          QObject *webSessionObj)
{
    const LibreConnect::LiveRoomBootstrapInfo info =
        LibreConnect::LiveRoomBootstrap::fromCapturedMap(bootstrapMap);
    if (!info.valid) {
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Auth] captured bootstrap incomplete: fallbackUrl=%1 reason=%2")
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(fallbackRoomUrl),
                                          info.errorMessage);
        }
        return false;
    }

    disconnectInternal(EmitPolicy::EmitSignals, FallbackPolicy::Clear);
    resetFinishedRecordingState();
    m_usedCapturedBootstrap = true;
    m_didFreshFallback = false;
    m_didWebViewFetchFallback = false;
    m_fallbackRoomUrl = fallbackRoomUrl.trimmed();
    m_fallbackWebSession = webSessionObj;

#ifndef LIBRECONNECT_HAS_WEBSOCKETS
    m_lastError = tr("ماژول Qt6::WebSockets در زمان کامپایل فعال نبوده است (بستهٔ qt6-websockets-dev را نصب و دوباره بیلد کنید).");
    m_statusText = tr("نیازمند Qt6::WebSockets");
    emit stateChanged();
    return true;
#else
    m_bootstrapInfo = info;
    m_connecting = true;
    m_connected = false;
    m_lastError.clear();
    m_serverHost = info.host;
    m_roomName = info.roomName;
    emit stateChanged();
    emit roomInfoChanged();

    startWebSocket(info);
    return true;
#endif
}

bool LiveRoomClient::connectWithBootstrapHtml(const QString &htmlBody,
                                              const QString &finalUrl,
                                              const QString &roomUrl)
{
    const QString cleanFinal = finalUrl.trimmed();
    const QString cleanRoom = roomUrl.trimmed();

    QString originUrl;
    QString host;
    const ParsedDeepLink parsedFinal = DeepLinkParser::parse(cleanFinal);
    if (parsedFinal.valid) {
        originUrl = parsedFinal.originUrl;
        host = parsedFinal.host;
    } else {
        const ParsedDeepLink parsedRoom = DeepLinkParser::parse(cleanRoom.isEmpty() ? m_fallbackRoomUrl : cleanRoom);
        if (parsedRoom.valid) {
            originUrl = parsedRoom.originUrl;
            host = parsedRoom.host;
        }
    }

    const LibreConnect::LiveRoomBootstrapInfo info =
        LibreConnect::LiveRoomBootstrap::parseHtmlBootstrap(htmlBody, originUrl, host, cleanFinal);

    disconnectInternal(EmitPolicy::Silent, FallbackPolicy::Preserve);
    resetFinishedRecordingState();
    m_didFreshFallback = true;
    m_didWebViewFetchFallback = true;

    if (!info.valid) {
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Auth] WebView HTML bootstrap invalid: finalUrl=%1 roomUrl=%2 loginPageDetected=%3 reason=%4")
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(cleanFinal),
                                          LibreConnect::FormatUtils::redactUrlForDebug(cleanRoom),
                                          info.loginPageDetected ? QStringLiteral("1") : QStringLiteral("0"),
                                          info.errorMessage);
        }
        m_connecting = false;
        m_connected = false;
        m_lastError = info.errorMessage.isEmpty()
            ? tr("برای ورود نیتیو ابتدا یک‌بار در «نمای وب» وارد حساب کاربری خود روی این سرور شوید.")
            : info.errorMessage;
        m_statusText = tr("دریافت اطلاعات ورود ناموفق بود");
        emit stateChanged();
        return false;
    }

#ifndef LIBRECONNECT_HAS_WEBSOCKETS
    m_lastError = tr("ماژول Qt6::WebSockets در زمان کامپایل فعال نبوده است (بستهٔ qt6-websockets-dev را نصب و دوباره بیلد کنید).");
    m_statusText = tr("نیازمند Qt6::WebSockets");
    emit stateChanged();
    return false;
#else
    m_bootstrapInfo = info;
    m_connecting = true;
    m_connected = false;
    m_lastError.clear();
    m_serverHost = info.host;
    m_roomName = info.roomName;
    emit stateChanged();
    emit roomInfoChanged();

    startWebSocket(info);
    return true;
#endif
}

bool LiveRoomClient::tryFallbackFreshBootstrap()
{
    if (!m_usedCapturedBootstrap || m_didFreshFallback || m_didWebViewFetchFallback || m_fallbackRoomUrl.isEmpty()) {
        return false;
    }
    const QString url = m_fallbackRoomUrl;
    m_didFreshFallback = true;
    m_didWebViewFetchFallback = true;
    if (isLiveDebugEnabled()) {
        qInfo().noquote() << QStringLiteral("[LiveDebug Auth] Captured ticket rejected; requesting fresh bootstrap from WebView for %1")
                                 .arg(LibreConnect::FormatUtils::redactUrlForDebug(url));
    }
    disconnectInternal(EmitPolicy::Silent, FallbackPolicy::Preserve);
    m_connecting = true;
    m_connected = false;
    m_lastError.clear();
    m_statusText = tr("در حال دریافت بلیط تازه از نشست نمای وب...");
    emit stateChanged();
    emit freshBootstrapFromWebViewRequested(url);
    return true;
}

void LiveRoomClient::startWebSocket(const LibreConnect::LiveRoomBootstrapInfo &info)
{
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    m_statusText = tr("در حال اتصال WebSocket به %1...").arg(info.wsUrl);
    emit stateChanged();

    if (isLiveDebugEnabled()) {
        qInfo().noquote() << QStringLiteral("[LiveDebug Auth] startWebSocket: origin=%1 host=%2 wsUrl=%3")
                                 .arg(info.originUrl,
                                      info.host,
                                      LibreConnect::FormatUtils::redactUrlForDebug(info.wsUrl));
    }

    m_socket = new QWebSocket(info.originUrl, QWebSocketProtocol::VersionLatest, this);

    connect(m_socket, &QWebSocket::connected, this, [this]() {
        m_statusText = tr("در حال احراز هویت در اتاق کلاس...");
        emit stateChanged();

        const QList<QJsonObject> handshake = LibreConnect::LiveProtocolCodec::makeHandshakeCommands();
        for (const QJsonObject &cmd : handshake) {
            sendJson(cmd);
        }
        sendJson(LibreConnect::LiveProtocolCodec::makeConnectCommand(
            m_bootstrapInfo.rtmpUrl,
            m_bootstrapInfo.ticket,
            m_bootstrapInfo.swfUrl));
    });

    connect(m_socket, &QWebSocket::textMessageReceived, this, &LiveRoomClient::handleTextMessage);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &LiveRoomClient::handleBinaryMessage);

    connect(m_socket, &QWebSocket::disconnected, this, [this]() {
        m_telemetryTimer.stop();
        stopRecording();
        teardownPublishNetStream(false);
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
                if (isLiveDebugEnabled()) {
                    qInfo().noquote() << QStringLiteral("[LiveDebug Auth] WebSocket error: wsUrl=%1 origin=%2 err=%3")
                                             .arg(LibreConnect::FormatUtils::redactUrlForDebug(m_bootstrapInfo.wsUrl),
                                                  m_bootstrapInfo.originUrl,
                                                  m_socket->errorString());
                }
                stopRecording();
                teardownPublishNetStream(false);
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
    if (m_testOutgoingHook) {
        m_testOutgoingHook(obj);
    }
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    if (m_socket && m_socket->state() == QAbstractSocket::ConnectedState) {
        m_socket->sendTextMessage(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    }
#endif
}

void LiveRoomClient::subscribeSharedObject(const QString &soName, PersistPolicy persistence)
{
    if (!m_roomState.markSoSubscribed(soName)) {
        return;
    }
    sendJson(LibreConnect::LiveProtocolCodec::makeSubscribeSoCommand(
        soName.trimmed(),
        persistence == PersistPolicy::Persistent));
}

void LiveRoomClient::subscribeCoreSharedObjects()
{
    const QList<std::pair<QString, PersistPolicy>> objects = {
        {QStringLiteral("public/all/userList"), PersistPolicy::Volatile},
        {QStringLiteral("userList"), PersistPolicy::Volatile},
        {QStringLiteral("public/all/gShell_users"), PersistPolicy::Volatile},
        {QStringLiteral("presenters/all/gShell_users"), PersistPolicy::Volatile},
        {QStringLiteral("public/all/roomInfo"), PersistPolicy::Volatile},
        {QStringLiteral("roomInfo"), PersistPolicy::Volatile},
        {QStringLiteral("public/all/podList"), PersistPolicy::Volatile},
        {QStringLiteral("podList"), PersistPolicy::Volatile},
        {QStringLiteral("public/all/layoutList"), PersistPolicy::Volatile},
        {QStringLiteral("layoutList"), PersistPolicy::Volatile},
        {QStringLiteral("public/all/gShell_objects"), PersistPolicy::Persistent},
        {QStringLiteral("presenters/all/gShell_objects"), PersistPolicy::Persistent},
        {QStringLiteral("public/all/streamList"), PersistPolicy::Volatile},
        {QStringLiteral("presenters/all/RaiseHandQueue"), PersistPolicy::Volatile},
        {QStringLiteral("presenters/all/ContentDb_so"), PersistPolicy::Persistent},
        {QStringLiteral("public/all/chatPreferences"), PersistPolicy::Persistent}
    };
    for (const auto &entry : objects) {
        subscribeSharedObject(entry.first, entry.second);
    }
}

void LiveRoomClient::subscribeChatPod(const QString &podId, const QString &explicitSoName)
{
    const QString cleanPodId = podId.trimmed();
    if (cleanPodId.isEmpty()) {
        return;
    }
    const QString msgSo = explicitSoName.trimmed().isEmpty()
        ? QStringLiteral("public/all/%1_message").arg(cleanPodId)
        : explicitSoName.trimmed();

    if (!m_roomState.markChatPodSubscribed(cleanPodId, msgSo)) {
        return;
    }

    subscribeSharedObject(msgSo, PersistPolicy::Volatile);

    const int histRespId = m_nextResponderId++;
    m_roomState.trackChatHistoryResponder(histRespId);
    sendJson(LibreConnect::LiveProtocolCodec::makeGetChatHistoryCommand(cleanPodId, histRespId));
}

void LiveRoomClient::discoverAndSubscribePods(const QString &key, const QJsonValue &val)
{
    const auto discovered = LibreConnect::LiveRoomState::discoverPodsFromValue(
        key, val, isLiveDebugEnabled());
    for (const auto &chatPod : discovered.chatPods) {
        subscribeChatPod(chatPod.podId, chatPod.explicitSoName);
    }
    for (int i = 0; i < discovered.stageSharedObjects.size(); ++i) {
        const QString &stageSo = discovered.stageSharedObjects.at(i);
        subscribeSharedObject(stageSo, PersistPolicy::Volatile);
        subscribeSharedObject(QStringLiteral("public/all/FtStage"), PersistPolicy::Volatile);
        if (i < discovered.stageRightObjects.size()) {
            handleRightsUpdate(m_roomState.updatePublishRightsFromRoomOrStage(
                discovered.stageRightObjects.at(i), true));
        }
    }
}

void LiveRoomClient::subscribeStream(const QString &streamName,
                                     const QString &speakerId,
                                     const QString &speakerName)
{
    const auto res = m_mediaRelay.subscribeStream(streamName, m_nextNsCounter, speakerId, speakerName);
    if (res.metadataUpdated) {
        rebuildStreamsVariant();
        rebuildMediaUrls();
        return;
    }
    if (!res.isNew) {
        return;
    }
    m_pendingPlayByNsId.insert(res.nsId, streamName);
    rebuildStreamsVariant();
    sendJson(LibreConnect::LiveProtocolCodec::makeCreateNetStreamCommand(res.nsId, streamName));
}

void LiveRoomClient::checkStaleWebcamStreams(qint64 nowMs)
{
    if (m_mediaRelay.checkStaleWebcamStreams(nowMs)) {
        rebuildStreamsVariant();
        rebuildMediaUrls();
    }
}

void LiveRoomClient::unsubscribeStream(const QString &streamNameOrKey)
{
    const auto removed = m_mediaRelay.unsubscribeStream(streamNameOrKey);
    if (!removed.removed) {
        return;
    }
    if (m_recorder && m_recordingState == RecordingActive) {
        m_recorder->closeStream(removed.nsId);
    }
    m_pendingPlayByNsId.remove(removed.nsId);

    bool noticeChanged = false;
    if (removed.removedKind == QLatin1String("screenshare") && !m_unsupportedVideoNotice.isEmpty()) {
        m_unsupportedVideoNotice.clear();
        noticeChanged = true;
    } else if (removed.removedKind != QLatin1String("screenshare") && !m_unsupportedWebcamNotice.isEmpty()) {
        m_unsupportedWebcamNotice.clear();
        noticeChanged = true;
    }

    rebuildStreamsVariant();
    const QString prevVideo = m_mediaRelay.liveVideoUrl();
    const QString prevWebcam = m_mediaRelay.liveWebcamUrl();
    const QStringList prevAudio = m_mediaRelay.liveAudioUrls();
    const QVariantList prevWebcams = m_mediaRelay.liveWebcamStreams();
    rebuildMediaUrls();
    if (noticeChanged
        && prevVideo == m_mediaRelay.liveVideoUrl()
        && prevWebcam == m_mediaRelay.liveWebcamUrl()
        && prevAudio == m_mediaRelay.liveAudioUrls()
        && prevWebcams == m_mediaRelay.liveWebcamStreams()) {
        emit liveMediaUrlsChanged();
    }
}

void LiveRoomClient::appendChatMessage(const QString &sender,
                                       const QString &text,
                                       bool fromServerEcho,
                                       const QString &dedupKey,
                                       qint64 whenMs,
                                       bool hasWhen,
                                       const QString &fromPid,
                                       const QString &toName,
                                       const QString &color,
                                       int msgType)
{
    const auto res = m_roomState.appendChatMessage(sender,
                                                   tr("کاربر"),
                                                   text,
                                                   fromServerEcho,
                                                   dedupKey,
                                                   whenMs,
                                                   hasWhen,
                                                   fromPid,
                                                   toName,
                                                   color,
                                                   msgType);
    if (!res.appended) {
        return;
    }
    if (m_recorder && m_recordingState == RecordingActive) {
        m_recorder->pushChatMessage(res.effectiveSender,
                                    res.cleanText,
                                    fromPid,
                                    color,
                                    whenMs,
                                    hasWhen);
    }
    emit chatChanged();
}

void LiveRoomClient::processChatPayload(const QJsonValue &val, const QString &keyPrefix)
{
    const QList<LibreConnect::LiveProtocolCodec::ParsedChatMessage> msgs =
        LibreConnect::LiveProtocolCodec::parseChatPayload(val, keyPrefix);
    for (const auto &m : msgs) {
        appendChatMessage(m.sender,
                          m.text,
                          true,
                          m.dedupKey,
                          m.whenMs,
                          m.hasWhen,
                          m.fromPid,
                          m.toName,
                          m.color,
                          m.msgType);
    }
}

void LiveRoomClient::applyCodecNotice(LibreConnect::LiveMediaRelay::CodecNoticeKind kind)
{
    using Kind = LibreConnect::LiveMediaRelay::CodecNoticeKind;
    switch (kind) {
    case Kind::None:
        return;
    case Kind::ScreenshareF0V0V: {
        const QString notice = tr("این کلاس از فرمت اختصاصی اشتراک صفحه (F0V0V) استفاده می‌کند که در پخش‌کنندهٔ نیتیو پشتیبانی نمی‌شود — برای دیدن تصویر، «بازگشت به نمای وب» را بزنید.");
        if (m_unsupportedVideoNotice != notice) {
            m_unsupportedVideoNotice = notice;
            emit liveMediaUrlsChanged();
        }
        return;
    }
    case Kind::ScreenshareUnsupported: {
        const QString notice = tr("فرمت اشتراک صفحه در این کلاس توسط پخش‌کنندهٔ FLV قابل رمزگشایی نیست — برای دیدن تصویر، «بازگشت به نمای وب» را بزنید.");
        if (m_unsupportedVideoNotice != notice) {
            m_unsupportedVideoNotice = notice;
            emit liveMediaUrlsChanged();
        }
        return;
    }
    case Kind::WebcamF0V0V: {
        const QString webcamNotice = tr("ویدیوی وب‌کم از فرمت اختصاصی F0V0V استفاده می‌کند که در پخش‌کنندهٔ نیتیو پشتیبانی نمی‌شود.");
        if (m_unsupportedWebcamNotice != webcamNotice) {
            m_unsupportedWebcamNotice = webcamNotice;
            emit liveMediaUrlsChanged();
        }
        return;
    }
    case Kind::WebcamUnsupported: {
        const QString webcamNotice = tr("فرمت ویدیوی وب‌کم در پخش‌کنندهٔ نیتیو قابل رمزگشایی نیست.");
        if (m_unsupportedWebcamNotice != webcamNotice) {
            m_unsupportedWebcamNotice = webcamNotice;
            emit liveMediaUrlsChanged();
        }
        return;
    }
    }
}

void LiveRoomClient::handleSoSync(const QJsonObject &obj)
{
    namespace Codec = LibreConnect::LiveProtocolCodec;

    const QString msgType = obj.value(QStringLiteral("type")).toString();
    QString soName = obj.value(QStringLiteral("soName")).toString().trimmed();
    if (soName.isEmpty()) {
        soName = obj.value(QStringLiteral("name")).toString().trimmed();
    }
    if (soName.isEmpty()) {
        soName = obj.value(QStringLiteral("sharedObjectName")).toString().trimmed();
    }
    if (soName.isEmpty()) {
        soName = obj.value(QStringLiteral("so")).toString().trimmed();
    }

    const QList<Codec::SyncEventItem> events = Codec::extractSyncEvents(obj, msgType);

    if (isLiveDebugEnabled() && m_debugSoSyncCount < kMaxDebugSoSyncLogs) {
        ++m_debugSoSyncCount;
        QString firstEvtSummary = QStringLiteral("-");
        if (!events.isEmpty()) {
            const Codec::SyncEventItem &first = events.constFirst();
            const QStringList valKeys = first.newValue.isObject()
                ? first.newValue.toObject().keys()
                : QStringList{};
            firstEvtSummary = QStringLiteral("op=%1 key=%2 valKeys=[%3]")
                                  .arg(first.opcode, first.key, valKeys.join(QLatin1Char(',')));
        }
        qInfo().noquote() << QStringLiteral("[LiveDebug SOSync #%1/%2] type=%3 soName=%4 keys=[%5] events=%6 first={%7}")
                                 .arg(m_debugSoSyncCount)
                                 .arg(kMaxDebugSoSyncLogs)
                                 .arg(msgType, soName, obj.keys().join(QLatin1Char(',')))
                                 .arg(events.size())
                                 .arg(firstEvtSummary);
    }

    const QString cmdString = obj.value(QStringLiteral("cmdString")).toString().trimmed();
    if (!cmdString.isEmpty() || (events.isEmpty() && obj.contains(QStringLiteral("params")))) {
        if (isLiveDebugEnabled() && m_debugChatCmdCount < 3) {
            ++m_debugChatCmdCount;
            const QString rawJson = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
            qInfo().noquote() << QStringLiteral("[LiveDebug Sample ChatCmd #%1 soName=%2] %3")
                                     .arg(m_debugChatCmdCount)
                                     .arg(soName, rawJson.left(600));
        }
        if (Codec::isChatMessageSoName(soName)
            || cmdString.compare(QLatin1String("message"), Qt::CaseInsensitive) == 0
            || cmdString.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
            || cmdString.contains(QLatin1String("Message"), Qt::CaseInsensitive)
            || cmdString.contains(QLatin1String("History"), Qt::CaseInsensitive)) {
            const QString prefix = !soName.isEmpty()
                ? (soName + QLatin1Char(':') + cmdString)
                : cmdString;
            processChatPayload(obj.value(QStringLiteral("params")), prefix);
        }
    }

    bool attendeesUpdated = false;
    bool roomInfoUpdated = false;

    for (const Codec::SyncEventItem &ev : events) {
        const QString &code = ev.opcode;
        const QString &key = ev.key;
        const QJsonValue &newVal = ev.newValue;

        if (code == QLatin1String("clear")) {
            if (Codec::isUserListSoName(soName) && m_roomState.clearAttendeesBySourceSo(soName)) {
                attendeesUpdated = true;
            }
            continue;
        }

        if (isLiveDebugEnabled() && !ev.rawEvent.isEmpty()) {
            const auto dumpSample = [&](const QString &tag) {
                const QString rawJson = QString::fromUtf8(QJsonDocument(ev.rawEvent).toJson(QJsonDocument::Compact));
                qInfo().noquote() << QStringLiteral("[LiveDebug Sample %1 soName=%2] %3")
                                         .arg(tag, soName, rawJson.left(600));
            };
            if (!m_debugDumpedUsersEvent && Codec::isUserListSoName(soName)) {
                m_debugDumpedUsersEvent = true;
                dumpSample(QStringLiteral("Users"));
            } else if (!m_debugDumpedObjectsEvent && Codec::isPodListSoName(soName)) {
                m_debugDumpedObjectsEvent = true;
                dumpSample(QStringLiteral("Objects"));
            } else if (!m_debugDumpedChatEvent && Codec::isChatMessageSoName(soName)) {
                m_debugDumpedChatEvent = true;
                dumpSample(QStringLiteral("Chat"));
            }
        }

        // 1. Room Info
        if (Codec::isRoomInfoSoName(soName)) {
            QString rName;
            if (newVal.isObject()) {
                const QJsonObject roomObj = newVal.toObject();
                rName = Codec::firstNonEmptyString(
                    roomObj,
                    {QStringLiteral("roomName"), QStringLiteral("name"), QStringLiteral("title")});
                handleRightsUpdate(m_roomState.updatePublishRightsFromRoomOrStage(roomObj, false));
            } else {
                if (newVal.isString()
                    && (key.compare(QLatin1String("name"), Qt::CaseInsensitive) == 0
                        || key.compare(QLatin1String("roomName"), Qt::CaseInsensitive) == 0
                        || key.compare(QLatin1String("title"), Qt::CaseInsensitive) == 0)) {
                    rName = newVal.toString().trimmed();
                }
                if (!key.isEmpty()) {
                    QJsonObject synth;
                    synth.insert(key, newVal);
                    handleRightsUpdate(m_roomState.updatePublishRightsFromRoomOrStage(synth, false));
                }
            }
            if (!rName.isEmpty() && rName != m_roomName) {
                m_roomName = rName;
                if (m_recorder && m_recordingState == RecordingActive) {
                    m_recorder->setRoomName(m_roomName);
                }
                roomInfoUpdated = true;
            }
        }

        // 2. Attendees (userList / gShell_users / users)
        QJsonObject userObj = newVal.toObject();
        if (userObj.value(QStringLiteral("user")).isObject()) {
            userObj = userObj.value(QStringLiteral("user")).toObject();
        } else if (userObj.value(QStringLiteral("info")).isObject() && Codec::isUserListSoName(soName)) {
            userObj = userObj.value(QStringLiteral("info")).toObject();
        }

        if (Codec::isUserListSoName(soName) || (!userObj.isEmpty() && Codec::looksLikeUserObject(userObj))) {
            if (code == QLatin1String("delete") || code == QLatin1String("remove")) {
                if (m_roomState.removeAttendee(key, soName)) {
                    attendeesUpdated = true;
                }
            } else if (!userObj.isEmpty()) {
                const auto upsertRes = m_roomState.upsertAttendee(userObj, key, soName);
                if (upsertRes.attendeeUpdated) {
                    attendeesUpdated = true;
                }
                if (upsertRes.selfRoleChanged) {
                    roomInfoUpdated = true;
                }
                if (upsertRes.isSelf) {
                    handleRightsUpdate(m_roomState.updatePublishRightsFromUserObj(userObj));
                }
            }
        }

        // 3. Active media streams (streamList)
        const QJsonObject newObj = newVal.toObject();
        const QString descStreamName = newObj.value(QStringLiteral("streamName")).toString().trimmed();
        const QString descStreamType = Codec::firstNonEmptyString(
            newObj, {QStringLiteral("streamType"), QStringLiteral("type")});
        const QString speakerId = Codec::firstNonEmptyString(
            newObj,
            {QStringLiteral("userID"), QStringLiteral("userId"),
             QStringLiteral("speakerID"), QStringLiteral("speakerId"),
             QStringLiteral("publisherID"), QStringLiteral("publisherId"),
             QStringLiteral("ownerID"), QStringLiteral("ownerId")});
        const QString speakerName = Codec::firstNonEmptyString(
            newObj,
            {QStringLiteral("speakerName"), QStringLiteral("fullName"),
             QStringLiteral("userName"), QStringLiteral("displayName")});
        if (Codec::isStreamListSoName(soName)
            || key.contains(QLatin1String("cameraVoip_"))
            || key.contains(QLatin1String("screenshare_"))
            || descStreamType == QLatin1String("cameraVoip")
            || descStreamType == QLatin1String("screenshare")) {
            QString sName = !descStreamName.isEmpty() ? descStreamName : key;
            if (!sName.startsWith(QLatin1String("public/")) && !sName.startsWith(QLatin1String("presenters/"))) {
                if (sName.contains(QLatin1String("cameraVoip_"))
                    || sName.contains(QLatin1String("screenshare_"))
                    || descStreamType == QLatin1String("cameraVoip")
                    || descStreamType == QLatin1String("screenshare")) {
                    sName = QStringLiteral("public/all/") + sName;
                }
            }
            const bool isOwnPublishStream = (m_publishingAudio || m_publishingVideo || !m_publishNsId.isEmpty())
                && !sName.isEmpty()
                && ((!m_publishStreamName.isEmpty()
                     && (sName == m_publishStreamName
                         || sName.endsWith(QLatin1Char('/') + m_publishStreamName)
                         || m_publishStreamName.endsWith(QLatin1Char('/') + sName)))
                    || Codec::streamNameMatchesUserId(sName, m_roomState.userId()));

            if (code == QLatin1String("delete") || code == QLatin1String("remove")) {
                if (!isOwnPublishStream) {
                    unsubscribeStream(sName.isEmpty() ? key : sName);
                }
            } else if (!sName.isEmpty() && !isOwnPublishStream) {
                subscribeStream(sName, speakerId, speakerName);
                const bool explicitVideoOff =
                    (newObj.contains(QStringLiteral("hasVideo")) && !newObj.value(QStringLiteral("hasVideo")).toBool(true))
                    || (newObj.contains(QStringLiteral("video")) && newObj.value(QStringLiteral("video")).isBool() && !newObj.value(QStringLiteral("video")).toBool())
                    || (newObj.contains(QStringLiteral("camera")) && newObj.value(QStringLiteral("camera")).isBool() && !newObj.value(QStringLiteral("camera")).toBool());
                if (explicitVideoOff) {
                    const bool stopped = m_mediaRelay.stopVideoForStreamMatch(
                        [&sName, &key](const LibreConnect::LiveMediaRelay::StreamEntry &st) {
                            return st.streamName == sName || st.streamName.endsWith(QLatin1Char('/') + key);
                        });
                    if (stopped) {
                        rebuildStreamsVariant();
                        rebuildMediaUrls();
                    }
                }
            }
        }

        // 3b. FtStage / Video pod video-stop & publish-rights updates
        if (soName.contains(QLatin1String("FtStage"), Qt::CaseInsensitive)
            || soName.contains(QLatin1String("Video"), Qt::CaseInsensitive)) {
            if (newVal.isObject() && code != QLatin1String("delete") && code != QLatin1String("remove")) {
                const QString selfId = m_roomState.userId();
                const bool targetIsSelf = !selfId.isEmpty()
                    && (key == selfId || speakerId == selfId);
                if (targetIsSelf) {
                    handleRightsUpdate(m_roomState.updatePublishRightsFromUserObj(newObj));
                } else if (speakerId.isEmpty() && descStreamName.isEmpty()) {
                    handleRightsUpdate(m_roomState.updatePublishRightsFromRoomOrStage(newObj, true));
                }
            }
            const bool isStageStop = (code == QLatin1String("delete") || code == QLatin1String("remove"))
                || (newObj.contains(QStringLiteral("hasVideo")) && !newObj.value(QStringLiteral("hasVideo")).toBool(true))
                || (newObj.contains(QStringLiteral("video")) && newObj.value(QStringLiteral("video")).isBool() && !newObj.value(QStringLiteral("video")).toBool())
                || (newObj.contains(QStringLiteral("playing")) && newObj.value(QStringLiteral("playing")).isBool() && !newObj.value(QStringLiteral("playing")).toBool())
                || (newObj.contains(QStringLiteral("camera")) && newObj.value(QStringLiteral("camera")).isBool() && !newObj.value(QStringLiteral("camera")).toBool());
            if (isStageStop) {
                const bool stopped = m_mediaRelay.stopVideoForStreamMatch(
                    [&descStreamName, &key, &speakerId](const LibreConnect::LiveMediaRelay::StreamEntry &st) {
                        return (!descStreamName.isEmpty()
                                && (st.streamName == descStreamName
                                    || st.streamName.endsWith(QLatin1Char('/') + descStreamName)))
                            || (!key.isEmpty()
                                && (st.streamName == key
                                    || st.streamName.endsWith(QLatin1Char('/') + key)
                                    || st.speakerId == key))
                            || (!speakerId.isEmpty() && st.speakerId == speakerId);
                    });
                if (stopped) {
                    rebuildStreamsVariant();
                    rebuildMediaUrls();
                }
            }
        }

        // 4. Discover Chat & FtStage Pods from podList / layoutList / gShell_objects
        if (Codec::isPodListSoName(soName) && code != QLatin1String("delete") && code != QLatin1String("remove")) {
            discoverAndSubscribePods(key, newVal);
        }

        // 5. Chat messages arriving via <podID>_message SharedObject or SO send/sendMessage
        const bool isSendOpcode = (code == QLatin1String("send")
                                   || code == QLatin1String("sendmessage")
                                   || code == QLatin1String("onmessage"));
        if ((Codec::isChatMessageSoName(soName) || isSendOpcode)
            && code != QLatin1String("delete")
            && code != QLatin1String("remove")) {
            const QString slotPrefix = (!soName.isEmpty() && !key.isEmpty())
                ? (soName + QLatin1Char(':') + key)
                : QString();
            processChatPayload(newVal, slotPrefix);
        }
    }

    if (roomInfoUpdated) {
        emit roomInfoChanged();
    }
    if (attendeesUpdated) {
        rebuildAttendeesVariant();
        if (!m_mediaRelay.liveWebcamStreams().isEmpty()) {
            rebuildMediaUrls();
        }
    }
}

void LiveRoomClient::handleTextMessage(const QString &message)
{
    namespace Codec = LibreConnect::LiveProtocolCodec;

    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString msgType = obj.value(QStringLiteral("type")).toString();
    const QString method = obj.value(QStringLiteral("method")).toString();
    const QString command = obj.value(QStringLiteral("command")).toString();

    if (isLiveDebugEnabled()
        && msgType != QLatin1String("SOSync")
        && !obj.contains(QStringLiteral("changeList"))
        && !obj.contains(QStringLiteral("syncEvents"))
        && m_debugControlCount < kMaxDebugControlLogs) {
        ++m_debugControlCount;
        qInfo().noquote() << QStringLiteral("[LiveDebug Ctrl #%1/%2] type=%3 method=%4 command=%5 keys=[%6]")
                                 .arg(m_debugControlCount)
                                 .arg(kMaxDebugControlLogs)
                                 .arg(msgType, method, command, obj.keys().join(QLatin1Char(',')));
        if (msgType == QLatin1String("WSFunc")) {
            qInfo().noquote() << QStringLiteral("[LiveDebug WSFunc] %1")
                                     .arg(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)).left(400));
        }
    }

    // 0. NetStream creation/publish status -> send NSFunc play or start publishing
    if (msgType == QLatin1String("NsSync") && method == QLatin1String("onStatus")) {
        const QString nsId = obj.value(QStringLiteral("nsId")).toString();
        const QJsonObject status = obj.value(QStringLiteral("status")).toObject();
        const QString code = status.value(QStringLiteral("code")).toString();
        if (!nsId.isEmpty() && nsId == m_publishNsId) {
            const bool isFailure = code.contains(QLatin1String("Rejected"), Qt::CaseInsensitive)
                || code.contains(QLatin1String("Denied"), Qt::CaseInsensitive)
                || code.contains(QLatin1String("BadName"), Qt::CaseInsensitive)
                || code.contains(QLatin1String("Failed"), Qt::CaseInsensitive);
            if (isFailure) {
                m_publishError = tr("امکان ارسال صدا یا تصویر در این اتاق رد شد (%1).").arg(code);
                teardownPublishNetStream(false);
                emit publishStateChanged();
            } else if (code == QLatin1String("Success") && m_publishStreamState == PublishStreamState::Creating) {
                m_publishStreamState = PublishStreamState::Active;
                m_publishError.clear();
                sendJson(Codec::makePublishCommand(m_publishNsId, m_publishStreamName));
                syncPublisherPipelines();
            }
            return;
        }
        if (code == QLatin1String("Success") && m_pendingPlayByNsId.contains(nsId)) {
            const QString streamName = m_pendingPlayByNsId.take(nsId);
            sendJson(Codec::makePlayCommand(nsId, streamName));
        }
        return;
    }

    // 1. NetConnection status errors (e.g. rejected/failed/expired ticket)
    if (msgType == QLatin1String("NCSink") && method == QLatin1String("onStatus")) {
        const QJsonObject status = obj.value(QStringLiteral("status")).toObject();
        const QString code = status.value(QStringLiteral("code")).toString();
        if (code == QLatin1String("NetConnection.Connect.Rejected")
            || code == QLatin1String("NetConnection.Connect.Failed")
            || (code == QLatin1String("NetConnection.Connect.Closed") && !m_connected)) {
            if (isLiveDebugEnabled()) {
                qInfo().noquote() << QStringLiteral("[LiveDebug Auth] NetConnection status=%1 origin=%2 wsUrl=%3")
                                         .arg(code,
                                              m_bootstrapInfo.originUrl,
                                              LibreConnect::FormatUtils::redactUrlForDebug(m_bootstrapInfo.wsUrl));
            }
            if (tryFallbackFreshBootstrap()) {
                return;
            }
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
        if (isLiveDebugEnabled() && m_debugResponderCount < 3) {
            ++m_debugResponderCount;
            const QString rawJson = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
            qInfo().noquote() << QStringLiteral("[LiveDebug Sample Responder #%1] %2")
                                     .arg(m_debugResponderCount)
                                     .arg(rawJson.left(600));
        }
        int responderId = -1;
        const QJsonValue respIdVal = obj.value(QStringLiteral("responderId"));
        if (respIdVal.isDouble()) {
            responderId = respIdVal.toInt(-1);
        } else if (respIdVal.isString()) {
            bool okId = false;
            const int parsedId = respIdVal.toString().trimmed().toInt(&okId);
            if (okId) {
                responderId = parsedId;
            }
        }
        const QString respType = obj.value(QStringLiteral("responseType")).toString();
        const bool isSuccessResp = (respType == QLatin1String("result")
                                    || respType == QLatin1String("_result")
                                    || (respType.isEmpty() && !obj.contains(QStringLiteral("error"))));
        const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
        const QJsonObject paramsObj = paramsVal.toObject();
        const QJsonObject arg0Obj = paramsObj.value(QStringLiteral("arg_0")).toObject();
        const bool hasHistoryPayload = paramsObj.contains(QStringLiteral("history"))
            || arg0Obj.contains(QStringLiteral("history"))
            || paramsObj.contains(QStringLiteral("messages"))
            || arg0Obj.contains(QStringLiteral("messages"));
        const bool isTrackedChatResponder = m_roomState.takeChatHistoryResponder(responderId);
        if (isSuccessResp && (isTrackedChatResponder || hasHistoryPayload)) {
            processChatPayload(paramsVal, QStringLiteral("hist"));
        }
        return;
    }

    // 2b. server-remoting-error command (often caused by stale single-use ticket)
    if (method == QLatin1String("onCommand")
        && command.contains(QLatin1String("remoting-error"), Qt::CaseInsensitive)) {
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Auth] server remoting error command=%1 origin=%2")
                                     .arg(command, m_bootstrapInfo.originUrl);
        }
        if (tryFallbackFreshBootstrap()) {
            return;
        }
        m_connecting = false;
        m_connected = false;
        m_lastError = tr("خطای نشست سرور (%1) — لطفاً صفحهٔ کلاس را در نمای وب باز یا رفرش کنید.").arg(command);
        m_statusText = tr("اتصال رد شد");
        emit stateChanged();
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
            const QString loginUserName = arg0.value(QStringLiteral("userName")).toString();
            const QString loginRole = arg0.value(QStringLiteral("role")).toString();
            const QString loginUserId = QString::number(static_cast<qint64>(arg0.value(QStringLiteral("userID")).toDouble()));
            m_roomState.setUserIdentity(loginUserId, loginUserName, loginRole);
            m_statusText = tr("متصل به کلاس زنده (%1)").arg(m_serverHost);
            m_telemetryTimer.start();
            m_roomState.applyLoginRights(arg0);
            handleRightsUpdate(m_roomState.recomputePublishRights());
            emit stateChanged();
            emit roomInfoChanged();
            resetFinishedRecordingState();
            if (m_autoRecordLiveSessions) {
                if (m_recordingState == RecordingFinalizing) {
                    m_pendingAutoRecord = true;
                } else if (m_recordingState != RecordingActive) {
                    m_pendingAutoRecord = false;
                    startRecording();
                }
            }
            subscribeCoreSharedObjects();
        } else {
            if (tryFallbackFreshBootstrap()) {
                return;
            }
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

    // 4. FtChatClass<podID>.onReceiveMessage / setHistory6 server command
    if (method == QLatin1String("onCommand")
        && (command.endsWith(QLatin1String("onReceiveMessage"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("receiveMessage"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("setHistory"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("sendMessage"), Qt::CaseInsensitive))) {
        const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
        if (paramsVal.isObject()) {
            const QJsonObject paramsObj = paramsVal.toObject();
            const QJsonValue arg0 = paramsObj.contains(QStringLiteral("arg_0"))
                ? paramsObj.value(QStringLiteral("arg_0"))
                : QJsonValue(paramsObj);
            processChatPayload(arg0);
        } else if (paramsVal.isArray()) {
            processChatPayload(paramsVal);
        }
        return;
    }

    // 4b. Server onCommand rights / role updates
    if (method == QLatin1String("onCommand")
        && (command.contains(QLatin1String("right"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("permission"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("audio"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("video"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("role"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("microphone"), Qt::CaseInsensitive)
            || command.contains(QLatin1String("camera"), Qt::CaseInsensitive))) {
        const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
        QJsonObject targetObj;
        if (paramsVal.isObject()) {
            const QJsonObject pObj = paramsVal.toObject();
            targetObj = Codec::unwrapArg0(pObj, 1);
        } else if (paramsVal.isArray() && !paramsVal.toArray().isEmpty() && paramsVal.toArray().first().isObject()) {
            targetObj = paramsVal.toArray().first().toObject();
        }
        if (!targetObj.isEmpty()
            && !targetObj.contains(QStringLiteral("streamName"))
            && !targetObj.contains(QStringLiteral("podID"))) {
            const QString targetUid = Codec::firstNonEmptyString(
                targetObj, {QStringLiteral("userID"), QStringLiteral("userId"), QStringLiteral("id")});
            if (targetUid.isEmpty() || targetUid == m_roomState.userId()) {
                const QString newRole = Codec::firstNonEmptyString(
                    targetObj, {QStringLiteral("role"), QStringLiteral("userRole")});
                if (m_roomState.setUserRole(newRole)) {
                    emit roomInfoChanged();
                }
                if (targetUid.isEmpty()) {
                    const bool isStage = command.contains(QLatin1String("FtStage"), Qt::CaseInsensitive)
                        || command.contains(QLatin1String("Video"), Qt::CaseInsensitive);
                    handleRightsUpdate(m_roomState.updatePublishRightsFromRoomOrStage(targetObj, isStage));
                    if (command.contains(QLatin1String("right"), Qt::CaseInsensitive)
                        || command.contains(QLatin1String("permission"), Qt::CaseInsensitive)) {
                        handleRightsUpdate(m_roomState.updatePublishRightsFromUserObj(targetObj));
                    }
                } else {
                    handleRightsUpdate(m_roomState.updatePublishRightsFromUserObj(targetObj));
                }
                handleRightsUpdate(m_roomState.recomputePublishRights());
            }
        }
        return;
    }

    // 5. SharedObject SOSync (changeList / syncEvents / events / slots)
    if (msgType == QLatin1String("SOSync")
        || obj.contains(QStringLiteral("changeList"))
        || obj.contains(QStringLiteral("syncEvents"))
        || obj.contains(QStringLiteral("events"))
        || obj.contains(QStringLiteral("slots"))) {
        handleSoSync(obj);
        return;
    }

    // 6. Incoming chat messages via SharedObject onData (cmdString: "message" / "receiveMessage")
    const QString cmdString = obj.value(QStringLiteral("cmdString")).toString();
    if (cmdString.compare(QLatin1String("message"), Qt::CaseInsensitive) == 0
        || cmdString.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
        || cmdString.contains(QLatin1String("Message"), Qt::CaseInsensitive)) {
        const QJsonValue paramsVal = obj.value(QStringLiteral("params"));
        if (paramsVal.isObject()) {
            const QJsonObject paramsObj = paramsVal.toObject();
            const QJsonValue arg0 = paramsObj.contains(QStringLiteral("arg_0"))
                ? paramsObj.value(QStringLiteral("arg_0"))
                : QJsonValue(paramsObj);
            processChatPayload(arg0);
        } else if (paramsVal.isArray()) {
            processChatPayload(paramsVal);
        }
    }
}

void LiveRoomClient::handleBinaryMessage(const QByteArray &data)
{
    ++m_binaryPacketsCount;
    m_binaryBytesCount += data.size();

    const auto res = m_mediaRelay.handleBinaryFrame(
        data,
        m_recorder,
        m_recordingState == RecordingActive,
        isLiveDebugEnabled());

    if (res.matchedStream) {
        if (res.clearScreenshareNotice && !m_unsupportedVideoNotice.isEmpty()) {
            m_unsupportedVideoNotice.clear();
            emit liveMediaUrlsChanged();
        }
        if (res.clearWebcamNotice && !m_unsupportedWebcamNotice.isEmpty()) {
            m_unsupportedWebcamNotice.clear();
            emit liveMediaUrlsChanged();
        }
        applyCodecNotice(res.codecNotice);
        if (res.streamsChanged) {
            rebuildStreamsVariant();
        }
        if (res.mediaUrlsChanged) {
            rebuildMediaUrls();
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

    const QString activePod = m_roomState.activeChatPodId();
    const QString selfName = m_roomState.userName();
    sendJson(LibreConnect::LiveProtocolCodec::makeSendChatCommand(
        activePod, clean, selfName, m_nextResponderId++));
    if (!activePod.isEmpty()) {
        m_roomState.recordPendingLocalChat(clean);
    }

    appendChatMessage(selfName.isEmpty() ? tr("شما") : selfName, clean, false);
}

void LiveRoomClient::toggleRaiseHand()
{
    if (!m_connected) {
        return;
    }
    m_handRaised = !m_handRaised;
    sendJson(LibreConnect::LiveProtocolCodec::makeRaiseHandCommand(
        m_roomState.userId(), m_handRaised, m_roomState.userName(), m_nextResponderId++));
    emit roomInfoChanged();
}

void LiveRoomClient::rebuildAttendeesVariant()
{
    m_attendees = m_roomState.attendeesVariant();
    emit attendeesChanged();
}

void LiveRoomClient::rebuildStreamsVariant()
{
    m_activeStreams = m_mediaRelay.rebuildStreamsVariant(m_roomState);
    emit streamsChanged();
}

void LiveRoomClient::rebuildMediaUrls()
{
    const auto snapshot = m_mediaRelay.rebuildMediaUrls(m_roomState);
    if (snapshot.changed) {
        emit liveMediaUrlsChanged();
    }
}

void LiveRoomClient::sendBinaryFrame(const QByteArray &frame)
{
    if (frame.isEmpty()) {
        return;
    }
    if (m_testOutgoingBinaryHook) {
        m_testOutgoingBinaryHook(frame);
    }
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    if (m_socket && m_socket->state() == QAbstractSocket::ConnectedState) {
        m_socket->sendBinaryMessage(frame);
    }
#endif
}

qint64 LiveRoomClient::currentSocketBytesToWrite() const
{
    if (m_testSocketBytesToWrite >= 0) {
        return m_testSocketBytesToWrite;
    }
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    if (m_socket) {
        return m_socket->bytesToWrite();
    }
#endif
    return 0;
}

QList<QByteArray> LiveRoomClient::buildOutboundVideoPayloads(const QByteArray &flvVideoPayload,
                                                             qsizetype maxChunkPayloadBytes)
{
    return LibreConnect::LiveProtocolCodec::buildOutboundVideoPayloads(flvVideoPayload, maxChunkPayloadBytes);
}

void LiveRoomClient::handleRightsUpdate(const LibreConnect::LiveRoomState::RightsUpdateResult &res)
{
    if (res.changed) {
        emit publishRightsChanged();
    }
    if (!res.canPublishAudio && (m_wantPublishAudio || m_publishingAudio)) {
        setPublishAudioEnabled(false);
    }
    if (!res.canPublishVideo && (m_wantPublishVideo || m_publishingVideo)) {
        setPublishVideoEnabled(false);
    }
}

void LiveRoomClient::loadMediaDevicesInternal(bool refresh)
{
    m_mediaDevicesLoaded = true;
    const auto audioDevs = LibreConnect::LiveMediaPublisher::enumerateAudioDevices(QString(), refresh);
    const auto videoDevs = LibreConnect::LiveMediaPublisher::enumerateVideoDevices(QString(), refresh);

    QVariantList audioList;
    audioList.reserve(audioDevs.size());
    for (const auto &d : audioDevs) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), d.id);
        m.insert(QStringLiteral("label"), d.label);
        m.insert(QStringLiteral("format"), d.format);
        m.insert(QStringLiteral("isDefault"), d.isDefault);
        audioList.append(m);
    }

    QVariantList videoList;
    videoList.reserve(videoDevs.size());
    for (const auto &d : videoDevs) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), d.id);
        m.insert(QStringLiteral("label"), d.label);
        m.insert(QStringLiteral("format"), d.format);
        m.insert(QStringLiteral("isDefault"), d.isDefault);
        m.insert(QStringLiteral("supportsMjpeg"), d.supportsMjpeg);
        videoList.append(m);
    }

    m_audioInputDevices = audioList;
    m_videoInputDevices = videoList;

    auto matchAudio = std::find_if(audioDevs.cbegin(), audioDevs.cend(),
                                   [this](const LibreConnect::MediaDeviceInfo &d) {
                                       return d.id == m_selectedAudioDeviceId;
                                   });
    if (matchAudio == audioDevs.cend()) {
        if (!audioDevs.isEmpty()) {
            m_selectedAudioDeviceId = audioDevs.constFirst().id;
            m_selectedAudioInputFormat = audioDevs.constFirst().format;
        } else {
            m_selectedAudioDeviceId.clear();
            m_selectedAudioInputFormat.clear();
        }
    } else {
        m_selectedAudioInputFormat = matchAudio->format;
    }

    auto matchVideo = std::find_if(videoDevs.cbegin(), videoDevs.cend(),
                                   [this](const LibreConnect::MediaDeviceInfo &d) {
                                       return d.id == m_selectedVideoDeviceId;
                                   });
    if (matchVideo == videoDevs.cend()) {
        if (!videoDevs.isEmpty()) {
            m_selectedVideoDeviceId = videoDevs.constFirst().id;
            m_selectedVideoInputFormat = videoDevs.constFirst().format;
            m_selectedVideoSupportsMjpeg = videoDevs.constFirst().supportsMjpeg;
        } else {
            m_selectedVideoDeviceId.clear();
            m_selectedVideoInputFormat.clear();
            m_selectedVideoSupportsMjpeg = true;
        }
    } else {
        m_selectedVideoInputFormat = matchVideo->format;
        m_selectedVideoSupportsMjpeg = matchVideo->supportsMjpeg;
    }

    emit mediaDevicesChanged();
}

void LiveRoomClient::refreshMediaDevices()
{
    loadMediaDevicesInternal(true);
}

void LiveRoomClient::setSelectedAudioDeviceId(const QString &deviceId)
{
    const QString clean = deviceId.trimmed();
    if (clean == m_selectedAudioDeviceId) {
        return;
    }
    m_selectedAudioDeviceId = clean;
    m_selectedAudioInputFormat.clear();
    for (const QVariant &v : std::as_const(m_audioInputDevices)) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == clean) {
            m_selectedAudioInputFormat = m.value(QStringLiteral("format")).toString();
            break;
        }
    }
    emit mediaDevicesChanged();

    if (m_publishingAudio && !m_micMuted && m_publishStreamState == PublishStreamState::Active && m_mediaPublisher) {
        m_mediaPublisher->startAudio(m_selectedAudioDeviceId, m_selectedAudioInputFormat, true);
    }
}

void LiveRoomClient::setSelectedVideoDeviceId(const QString &deviceId)
{
    const QString clean = deviceId.trimmed();
    if (clean == m_selectedVideoDeviceId) {
        return;
    }
    m_selectedVideoDeviceId = clean;
    m_selectedVideoInputFormat.clear();
    m_selectedVideoSupportsMjpeg = true;
    for (const QVariant &v : std::as_const(m_videoInputDevices)) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == clean) {
            m_selectedVideoInputFormat = m.value(QStringLiteral("format")).toString();
            m_selectedVideoSupportsMjpeg = m.value(QStringLiteral("supportsMjpeg")).toBool();
            break;
        }
    }
    emit mediaDevicesChanged();

    if (m_publishingVideo && m_publishStreamState == PublishStreamState::Active && m_mediaPublisher) {
        m_mediaPublisher->startVideo(m_selectedVideoDeviceId, m_selectedVideoInputFormat, m_selectedVideoSupportsMjpeg);
    }
}

void LiveRoomClient::ensurePublishNetStream()
{
    if (m_publishStreamState == PublishStreamState::Active) {
        syncPublisherPipelines();
        return;
    }
    if (m_publishStreamState == PublishStreamState::Creating) {
        return;
    }

    m_publishNsId = QStringLiteral("nsID_%1").arg(m_nextNsCounter++);
    const QString uid = m_roomState.userId();
    const QString uidPart = uid.isEmpty() ? QStringLiteral("0") : uid;
    m_publishStreamName = QStringLiteral("public/v1/cameraVoip_%1").arg(uidPart);
    m_publishStreamState = PublishStreamState::Creating;
    emit publishStateChanged();

    sendJson(LibreConnect::LiveProtocolCodec::makeCreateNetStreamCommand(m_publishNsId, m_publishStreamName));
}

void LiveRoomClient::teardownPublishNetStream(bool sendCloseDelete)
{
    const QString oldNsId = m_publishNsId;
    const bool hadStream = !oldNsId.isEmpty() && m_publishStreamState != PublishStreamState::Idle;

    if (m_mediaPublisher) {
        m_mediaPublisher->stopAll(true);
    }

    m_wantPublishAudio = false;
    m_wantPublishVideo = false;
    m_publishingAudio = false;
    m_publishingVideo = false;
    m_micMuted = false;
    m_publishStreamState = PublishStreamState::Idle;
    m_publishNsId.clear();
    m_publishStreamName.clear();

    if (sendCloseDelete && hadStream) {
        sendJson(LibreConnect::LiveProtocolCodec::makeCloseStreamCommand(oldNsId));
        sendJson(LibreConnect::LiveProtocolCodec::makeDeleteStreamCommand(oldNsId));
    }
    emit publishStateChanged();
}

void LiveRoomClient::syncPublisherPipelines()
{
    if (m_publishStreamState != PublishStreamState::Active || !m_mediaPublisher) {
        return;
    }

    if (m_wantPublishAudio) {
        m_publishingAudio = true;
        if (m_micMuted) {
            m_mediaPublisher->stopAudio();
        } else if (!m_mediaPublisher->isAudioRunning()) {
            if (!m_mediaPublisher->startAudio(m_selectedAudioDeviceId, m_selectedAudioInputFormat, true)) {
                m_wantPublishAudio = false;
                m_publishingAudio = false;
            }
        }
    } else {
        m_publishingAudio = false;
        m_micMuted = false;
        m_mediaPublisher->stopAudio();
    }

    if (m_wantPublishVideo) {
        m_publishingVideo = true;
        if (!m_mediaPublisher->isVideoRunning()) {
            if (!m_mediaPublisher->startVideo(m_selectedVideoDeviceId,
                                              m_selectedVideoInputFormat,
                                              m_selectedVideoSupportsMjpeg)) {
                m_wantPublishVideo = false;
                m_publishingVideo = false;
            }
        }
    } else {
        m_publishingVideo = false;
        m_mediaPublisher->stopVideo();
    }

    if (!m_wantPublishAudio && !m_wantPublishVideo) {
        teardownPublishNetStream(true);
        return;
    }
    emit publishStateChanged();
}

void LiveRoomClient::togglePublishAudio()
{
    setPublishAudioEnabled(!m_wantPublishAudio);
}

void LiveRoomClient::setPublishAudioEnabled(bool enabled)
{
    if (enabled == m_wantPublishAudio && (!enabled || m_publishingAudio)) {
        return;
    }
    if (enabled) {
        if (!m_connected) {
            return;
        }
        if (!m_roomState.canPublishAudio()) {
            m_publishError = tr("هنوز مجوز فعال‌سازی میکروفون توسط استاد صادر نشده است.");
            emit publishStateChanged();
            return;
        }
        if (!m_mediaDevicesLoaded) {
            loadMediaDevicesInternal(false);
        }
        m_publishError.clear();
        m_wantPublishAudio = true;
        m_micMuted = false;
        ensurePublishNetStream();
        emit publishStateChanged();
        return;
    }

    m_wantPublishAudio = false;
    m_publishingAudio = false;
    m_micMuted = false;
    if (m_mediaPublisher) {
        m_mediaPublisher->stopAudio();
    }
    if (!m_wantPublishVideo) {
        teardownPublishNetStream(true);
    } else {
        emit publishStateChanged();
    }
}

void LiveRoomClient::toggleMicMute()
{
    setMicMuted(!m_micMuted);
}

void LiveRoomClient::setMicMuted(bool muted)
{
    if (!m_wantPublishAudio || m_micMuted == muted) {
        return;
    }
    m_micMuted = muted;
    if (m_publishStreamState == PublishStreamState::Active) {
        syncPublisherPipelines();
    } else {
        emit publishStateChanged();
    }
}

void LiveRoomClient::togglePublishVideo()
{
    setPublishVideoEnabled(!m_wantPublishVideo);
}

void LiveRoomClient::setPublishVideoEnabled(bool enabled)
{
    if (enabled == m_wantPublishVideo && (!enabled || m_publishingVideo)) {
        return;
    }
    if (enabled) {
        if (!m_connected) {
            return;
        }
        if (!m_roomState.canPublishVideo()) {
            m_publishError = tr("هنوز مجوز فعال‌سازی وب‌کم توسط استاد صادر نشده است.");
            emit publishStateChanged();
            return;
        }
        if (!m_mediaDevicesLoaded) {
            loadMediaDevicesInternal(false);
        }
        m_publishError.clear();
        m_wantPublishVideo = true;
        ensurePublishNetStream();
        emit publishStateChanged();
        return;
    }

    m_wantPublishVideo = false;
    m_publishingVideo = false;
    if (m_mediaPublisher) {
        m_mediaPublisher->stopVideo();
    }
    if (!m_wantPublishAudio) {
        teardownPublishNetStream(true);
    } else {
        emit publishStateChanged();
    }
}

void LiveRoomClient::stopPublishing()
{
    teardownPublishNetStream(true);
}

void LiveRoomClient::onPublisherAudioTag(quint32 timestampMs, const QByteArray &payload)
{
    if (!m_publishingAudio || m_micMuted || m_publishStreamState != PublishStreamState::Active
        || m_publishNsId.isEmpty() || payload.isEmpty()) {
        return;
    }
    const QByteArray frame = LibreConnect::LiveFrameDemuxer::mux(0x03, timestampMs, m_publishNsId, payload);
    if (!frame.isEmpty()) {
        sendBinaryFrame(frame);
    }
}

void LiveRoomClient::onPublisherVideoTag(quint32 timestampMs, const QByteArray &payload)
{
    if (!m_publishingVideo || m_publishStreamState != PublishStreamState::Active
        || m_publishNsId.isEmpty() || payload.isEmpty()) {
        return;
    }

    const bool isSeqHdr = LibreConnect::LiveProtocolCodec::isAvcSeqHeader(payload);
    const bool isKeyframe = LibreConnect::LiveProtocolCodec::isFlvVideoKeyframe(payload);

    constexpr qint64 kMaxOutboundWsBacklogBytes = 524288;
    if (currentSocketBytesToWrite() > kMaxOutboundWsBacklogBytes && !isSeqHdr && !isKeyframe) {
        return;
    }

    const QList<QByteArray> chunks = buildOutboundVideoPayloads(payload);
    for (const QByteArray &chunk : chunks) {
        const QByteArray frame = LibreConnect::LiveFrameDemuxer::mux(0x04, timestampMs, m_publishNsId, chunk);
        if (!frame.isEmpty()) {
            sendBinaryFrame(frame);
        }
    }
}

void LiveRoomClient::setAutoRecordLiveSessions(bool enabled)
{
    if (m_autoRecordLiveSessions == enabled) {
        return;
    }
    m_autoRecordLiveSessions = enabled;
    emit autoRecordConfigChanged();
}

void LiveRoomClient::setRecordingOutputDir(const QString &dir)
{
    const QString clean = QDir::cleanPath(dir.trimmed());
    if (m_recordingOutputDir == clean) {
        return;
    }
    m_recordingOutputDir = clean;
    emit autoRecordConfigChanged();
}

qint64 LiveRoomClient::recordingBytesWritten() const
{
    if (m_recordingState == RecordingActive && m_recorder) {
        return m_recorder->bytesWritten();
    }
    return m_recordingBytesWritten;
}

void LiveRoomClient::resetFinishedRecordingState()
{
    if (m_recordingState == RecordingSaved || m_recordingState == RecordingError) {
        m_recordingState = RecordingIdle;
        m_recordingError.clear();
        m_lastRecordedZipPath.clear();
        m_recordingDurationSec = 0;
        m_recordingBytesWritten = 0;
        emit recordingStateChanged();
        emit recordingTelemetryChanged();
    }
}

bool LiveRoomClient::startRecording(const QString &outputDir)
{
    if (!m_connected) {
        return false;
    }
    if (m_recordingState == RecordingActive || m_recordingState == RecordingFinalizing) {
        return m_recordingState == RecordingActive;
    }

    QString targetDir = QDir::cleanPath(outputDir.trimmed());
    if (targetDir.isEmpty()) {
        targetDir = m_recordingOutputDir;
    }
    if (targetDir.isEmpty()) {
        const QString dlBase = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        targetDir = QDir(dlBase.isEmpty() ? QDir::homePath() : dlBase).filePath(QStringLiteral("LibreConnect"));
    }

    if (!m_recorder) {
        m_recorder = new LibreConnect::LiveSessionRecorder(this);
        connect(m_recorder, &LibreConnect::LiveSessionRecorder::finishedSaved,
                this, [this](const QString &zipPath) {
                    m_recordingTimer.stop();
                    m_lastRecordedZipPath = zipPath;
                    m_recordingError.clear();
                    m_recordingState = RecordingSaved;
                    emit recordingStateChanged();
                    emit recordingSaved(zipPath);
                    if (m_pendingAutoRecord && m_connected && m_autoRecordLiveSessions) {
                        m_pendingAutoRecord = false;
                        startRecording();
                    }
                });
        connect(m_recorder, &LibreConnect::LiveSessionRecorder::finishedEmpty,
                this, [this]() {
                    m_recordingTimer.stop();
                    m_recordingDurationSec = 0;
                    m_recordingBytesWritten = 0;
                    m_recordingError.clear();
                    m_recordingState = RecordingIdle;
                    emit recordingTelemetryChanged();
                    emit recordingStateChanged();
                    if (m_pendingAutoRecord && m_connected && m_autoRecordLiveSessions) {
                        m_pendingAutoRecord = false;
                        startRecording();
                    }
                });
        connect(m_recorder, &LibreConnect::LiveSessionRecorder::finishedError,
                this, [this](const QString &err) {
                    m_recordingTimer.stop();
                    m_recordingError = err;
                    m_recordingState = RecordingError;
                    emit recordingStateChanged();
                    if (m_pendingAutoRecord && m_connected && m_autoRecordLiveSessions) {
                        m_pendingAutoRecord = false;
                        startRecording();
                    }
                });
    }

    const QString effectiveRoom = !m_roomName.trimmed().isEmpty() ? m_roomName.trimmed() : m_serverHost;
    QString errMsg;
    if (!m_recorder->start(targetDir, effectiveRoom, &errMsg)) {
        m_recordingError = errMsg.isEmpty() ? tr("شروع ضبط کلاس ناموفق بود.") : errMsg;
        m_recordingState = RecordingError;
        emit recordingStateChanged();
        return false;
    }

    m_recordingError.clear();
    m_lastRecordedZipPath.clear();
    m_recordingDurationSec = 0;
    m_recordingBytesWritten = 0;
    m_recordingElapsed.restart();
    m_recordingState = RecordingActive;
    m_recordingTimer.start();

    emit recordingTelemetryChanged();
    emit recordingStateChanged();
    return true;
}

void LiveRoomClient::stopRecording()
{
    if (m_recordingState != RecordingActive || !m_recorder) {
        return;
    }

    m_recordingTimer.stop();
    m_recordingDurationSec = static_cast<int>(m_recordingElapsed.elapsed() / 1000);
    m_recordingBytesWritten = m_recorder->bytesWritten();
    m_recordingState = RecordingFinalizing;
    emit recordingTelemetryChanged();
    emit recordingStateChanged();

    m_recorder->stopAsync();
}
