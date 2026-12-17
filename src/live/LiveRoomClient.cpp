#include "LiveRoomClient.h"
#include "DeepLinkParser.h"
#include "FormatUtils.h"
#include "LiveFlvMuxer.h"
#include "LiveFrameDemuxer.h"
#include "LiveMediaPublisher.h"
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
#include <QPair>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTime>
#include <QUrl>

#include <algorithm>
#include <optional>

namespace {

constexpr int kBootstrapTimeoutMs = 20000;
constexpr int kMaxLiveChatHistory = 300;
constexpr int kMaxDebugSoSyncLogs = 20;
constexpr int kMaxDebugControlLogs = 10;
constexpr int kMaxDebugUnknownBinaryLogs = 10;

bool isLiveDebugEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
}

QString jsonValueToString(const QJsonValue &val)
{
    if (val.isString()) {
        return val.toString().trimmed();
    }
    if (val.isDouble()) {
        return QString::number(static_cast<qint64>(val.toDouble()));
    }
    if (val.isBool()) {
        return val.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    return {};
}

QString firstNonEmptyString(const QJsonObject &obj, const QStringList &keys)
{
    for (const QString &k : keys) {
        const QString s = jsonValueToString(obj.value(k));
        if (!s.isEmpty()) {
            return s;
        }
    }
    return {};
}

QString normalizeRole(const QString &rawRole)
{
    const QString r = rawRole.trimmed().toLower();
    if (r == QLatin1String("host") || r == QLatin1String("hosts") || r == QLatin1String("owner")) {
        return QStringLiteral("host");
    }
    if (r == QLatin1String("presenter") || r == QLatin1String("presenters")) {
        return QStringLiteral("presenter");
    }
    if (r.isEmpty()) {
        return QStringLiteral("viewer");
    }
    return r;
}

int roleSortRank(const QString &role)
{
    if (role == QLatin1String("host")) {
        return 0;
    }
    if (role == QLatin1String("presenter")) {
        return 1;
    }
    return 2;
}

QString cleanChatText(QString text)
{
    text = text.trimmed();
    if (text.contains(QLatin1Char('<')) && text.contains(QLatin1Char('>'))) {
        static const QRegularExpression brRe(QStringLiteral(R"(<br\s*/?>|</p>)"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression tagRe(QStringLiteral(R"(<[^>]+>)"));
        text.replace(brRe, QStringLiteral("\n"));
        text.remove(tagRe);
        text.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
        text.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        text.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
        text.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
        text.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
        text.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
        text = text.trimmed();
    }
    return text;
}

qint64 extractWhenMs(const QJsonObject &obj, bool *hasWhen = nullptr)
{
    if (hasWhen) {
        *hasWhen = false;
    }
    const QJsonValue v = obj.value(QStringLiteral("when"));
    if (v.isDouble()) {
        if (hasWhen) {
            *hasWhen = true;
        }
        return static_cast<qint64>(v.toDouble());
    }
    if (v.isString()) {
        bool ok = false;
        const qint64 parsed = v.toString().trimmed().toLongLong(&ok);
        if (ok) {
            if (hasWhen) {
                *hasWhen = true;
            }
            return parsed;
        }
    }
    return 0;
}

bool isUserListSoName(const QString &soName)
{
    return soName.contains(QLatin1String("userList"), Qt::CaseInsensitive)
        || soName.contains(QLatin1String("gShell_users"), Qt::CaseInsensitive)
        || soName.endsWith(QLatin1String("/users"), Qt::CaseInsensitive)
        || soName.compare(QLatin1String("users"), Qt::CaseInsensitive) == 0;
}

bool isRoomInfoSoName(const QString &soName)
{
    return soName.contains(QLatin1String("roomInfo"), Qt::CaseInsensitive);
}

std::optional<bool> jsonValueToOptionalBool(const QJsonValue &val)
{
    if (val.isBool()) {
        return val.toBool();
    }
    if (val.isDouble()) {
        return val.toDouble() != 0.0;
    }
    if (val.isString()) {
        const QString s = val.toString().trimmed().toLower();
        if (s == QLatin1String("true") || s == QLatin1String("1")
            || s == QLatin1String("yes") || s == QLatin1String("allow")
            || s == QLatin1String("allowed") || s == QLatin1String("grant")
            || s == QLatin1String("granted") || s == QLatin1String("enabled")
            || s == QLatin1String("on")) {
            return true;
        }
        if (s == QLatin1String("false") || s == QLatin1String("0")
            || s == QLatin1String("no") || s == QLatin1String("deny")
            || s == QLatin1String("denied") || s == QLatin1String("revoke")
            || s == QLatin1String("revoked") || s == QLatin1String("disabled")
            || s == QLatin1String("off")) {
            return false;
        }
    }
    return std::nullopt;
}

std::optional<bool> firstOptionalBool(const QJsonObject &obj, const QStringList &keys)
{
    for (const QString &k : keys) {
        if (!obj.contains(k)) {
            continue;
        }
        const auto parsed = jsonValueToOptionalBool(obj.value(k));
        if (parsed.has_value()) {
            return parsed;
        }
    }
    return std::nullopt;
}

void extractRightsFlags(const QJsonObject &obj,
                        std::optional<bool> &audioOut,
                        std::optional<bool> &videoOut,
                        bool includeRoomKeys,
                        bool includeBareMediaKeys)
{
    QStringList audioKeys{
        QStringLiteral("canPublishAudio"), QStringLiteral("audioRights"),
        QStringLiteral("hasAudioRights"), QStringLiteral("micRights"),
        QStringLiteral("allowAudio"), QStringLiteral("enableAudio"),
        QStringLiteral("canSpeak"),
        QStringLiteral("audioEnabled"), QStringLiteral("micEnabled")
    };
    QStringList videoKeys{
        QStringLiteral("canPublishVideo"), QStringLiteral("videoRights"),
        QStringLiteral("hasVideoRights"), QStringLiteral("camRights"),
        QStringLiteral("cameraRights"), QStringLiteral("allowVideo"),
        QStringLiteral("enableVideo"), QStringLiteral("canShareCamera"),
        QStringLiteral("cameraEnabled"), QStringLiteral("videoEnabled")
    };
    if (includeBareMediaKeys) {
        audioKeys << QStringLiteral("microphone")
                  << QStringLiteral("audio");
        videoKeys << QStringLiteral("camera")
                  << QStringLiteral("video");
    }
    if (includeRoomKeys) {
        audioKeys << QStringLiteral("allParticipantsAudio")
                  << QStringLiteral("participantsAudio")
                  << QStringLiteral("allowParticipantAudio")
                  << QStringLiteral("enableParticipantAudio")
                  << QStringLiteral("allAudio");
        videoKeys << QStringLiteral("allParticipantsVideo")
                  << QStringLiteral("participantsVideo")
                  << QStringLiteral("allowParticipantVideo")
                  << QStringLiteral("enableParticipantVideo")
                  << QStringLiteral("allVideo");
    }

    if (!audioOut.has_value()) {
        audioOut = firstOptionalBool(obj, audioKeys);
    }
    if (!videoOut.has_value()) {
        videoOut = firstOptionalBool(obj, videoKeys);
    }

    for (const QString &nestedKey : {QStringLiteral("rights"), QStringLiteral("permissions")}) {
        const QJsonValue nested = obj.value(nestedKey);
        if (nested.isObject()) {
            extractRightsFlags(nested.toObject(), audioOut, videoOut, includeRoomKeys, includeBareMediaKeys);
        }
    }
}

bool streamNameMatchesUserId(const QString &streamName, const QString &userId)
{
    if (streamName.isEmpty() || userId.isEmpty()) {
        return false;
    }
    const QString needle = QStringLiteral("cameraVoip_") + userId;
    const qsizetype idx = streamName.indexOf(needle);
    if (idx < 0) {
        return false;
    }
    if (idx > 0 && streamName.at(idx - 1) != QLatin1Char('/')) {
        return false;
    }
    const qsizetype afterIdx = idx + needle.size();
    return afterIdx == streamName.size() || !streamName.at(afterIdx).isDigit();
}

bool isStreamListSoName(const QString &soName)
{
    return soName.contains(QLatin1String("streamList"), Qt::CaseInsensitive);
}

bool isPodListSoName(const QString &soName)
{
    return soName.contains(QLatin1String("gShell_objects"), Qt::CaseInsensitive)
        || soName.contains(QLatin1String("podList"), Qt::CaseInsensitive)
        || soName.contains(QLatin1String("layoutList"), Qt::CaseInsensitive);
}

bool isChatMessageSoName(const QString &soName)
{
    if (soName.contains(QLatin1String("chatPreferences"), Qt::CaseInsensitive)) {
        return false;
    }
    return soName.endsWith(QLatin1String("_message"), Qt::CaseInsensitive)
        || soName.endsWith(QLatin1String("_messages"), Qt::CaseInsensitive)
        || soName.contains(QLatin1String("FtChat"), Qt::CaseInsensitive);
}

bool looksLikeUserObject(const QJsonObject &obj)
{
    if (obj.contains(QStringLiteral("streamName")) || obj.contains(QStringLiteral("streamType"))) {
        return false;
    }
    if (obj.contains(QStringLiteral("fullName"))) {
        return true;
    }
    const bool hasNameField = obj.contains(QStringLiteral("name"))
        || obj.contains(QStringLiteral("userName"))
        || obj.contains(QStringLiteral("login"))
        || obj.contains(QStringLiteral("displayName"));
    const bool hasUserMeta = obj.contains(QStringLiteral("role"))
        || obj.contains(QStringLiteral("userID"))
        || obj.contains(QStringLiteral("id"));
    return hasNameField && hasUserMeta && !obj.contains(QStringLiteral("podType")) && !obj.contains(QStringLiteral("text"));
}

struct SyncEventItem
{
    QString opcode;
    QString key;
    QJsonValue newValue;
    QJsonObject rawEvent;
};

QList<SyncEventItem> extractSyncEvents(const QJsonObject &obj, const QString &msgType)
{
    QList<SyncEventItem> out;

    QJsonValue container;
    QString containerKey;
    const QStringList candidateKeys = {
        QStringLiteral("changeList"),
        QStringLiteral("syncEvents"),
        QStringLiteral("events"),
        QStringLiteral("slots")
    };
    for (const QString &k : candidateKeys) {
        if (obj.contains(k)) {
            container = obj.value(k);
            containerKey = k;
            break;
        }
    }
    if (container.isUndefined() && msgType == QLatin1String("SOSync") && obj.contains(QStringLiteral("data"))) {
        container = obj.value(QStringLiteral("data"));
        containerKey = QStringLiteral("data");
    }

    const QJsonObject topLevelDataObj = (containerKey != QLatin1String("data") && obj.value(QStringLiteral("data")).isObject())
        ? obj.value(QStringLiteral("data")).toObject()
        : QJsonObject();

    auto isPresentNonNull = [](const QJsonObject &o, const QString &k) {
        if (!o.contains(k)) {
            return false;
        }
        const QJsonValue v = o.value(k);
        return !v.isNull() && !v.isUndefined();
    };

    auto parseEventObj = [&](const QJsonObject &ch, const QString &fallbackKey) -> SyncEventItem {
        SyncEventItem item;
        item.rawEvent = ch;
        item.opcode = firstNonEmptyString(
            ch,
            {QStringLiteral("code"), QStringLiteral("type"), QStringLiteral("op"),
             QStringLiteral("action"), QStringLiteral("method")}).toLower();
        if (item.opcode.isEmpty()) {
            item.opcode = QStringLiteral("change");
        }

        item.key = firstNonEmptyString(
            ch,
            {QStringLiteral("name"), QStringLiteral("key"), QStringLiteral("slot"),
             QStringLiteral("id"), QStringLiteral("userID"), QStringLiteral("podID")});
        if (item.key.isEmpty()) {
            item.key = fallbackKey;
        }

        if (isPresentNonNull(ch, QStringLiteral("newValue"))) {
            item.newValue = ch.value(QStringLiteral("newValue"));
        } else if (isPresentNonNull(ch, QStringLiteral("value"))) {
            item.newValue = ch.value(QStringLiteral("value"));
        } else if (isPresentNonNull(ch, QStringLiteral("data"))) {
            item.newValue = ch.value(QStringLiteral("data"));
        } else if (isPresentNonNull(ch, QStringLiteral("payload"))) {
            item.newValue = ch.value(QStringLiteral("payload"));
        } else if (isPresentNonNull(ch, QStringLiteral("args"))) {
            item.newValue = ch.value(QStringLiteral("args"));
        } else if (isPresentNonNull(ch, QStringLiteral("params"))) {
            item.newValue = ch.value(QStringLiteral("params"));
        } else if (!item.key.isEmpty() && isPresentNonNull(topLevelDataObj, item.key)) {
            item.newValue = topLevelDataObj.value(item.key);
        } else if (isPresentNonNull(ch, QStringLiteral("oldValue"))) {
            // Adobe Connect HTML5 wss://:1443 SOSync changeList puts the slot object in oldValue
            item.newValue = ch.value(QStringLiteral("oldValue"));
        } else if (ch.contains(QStringLiteral("code")) || ch.contains(QStringLiteral("oldValue"))) {
            // Wrapper item with null/absent payload: do not fall back to wrapper {code, name}
            item.newValue = QJsonValue();
        } else {
            item.newValue = QJsonValue(ch);
        }

        // Adobe Connect SOSync slots commonly wrap the actual payload inside "arg_0"
        for (int depth = 0; depth < 3 && item.newValue.isObject(); ++depth) {
            const QJsonObject valObj = item.newValue.toObject();
            if (!valObj.contains(QStringLiteral("arg_0"))) {
                break;
            }
            item.newValue = valObj.value(QStringLiteral("arg_0"));
        }
        return item;
    };

    if (container.isArray()) {
        const QJsonArray arr = container.toArray();
        out.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (v.isObject()) {
                out.append(parseEventObj(v.toObject(), QString()));
            }
        }
    } else if (container.isObject()) {
        const QJsonObject mapObj = container.toObject();
        out.reserve(mapObj.size());
        for (auto it = mapObj.constBegin(); it != mapObj.constEnd(); ++it) {
            const QJsonValue val = it.value();
            if (val.isObject()) {
                const QJsonObject vo = val.toObject();
                if (vo.contains(QStringLiteral("code")) || vo.contains(QStringLiteral("newValue"))) {
                    out.append(parseEventObj(vo, it.key()));
                    continue;
                }
            }
            SyncEventItem item;
            item.opcode = QStringLiteral("change");
            item.key = it.key();
            item.newValue = val;
            out.append(item);
        }
    }

    return out;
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
    disconnectInternal(true, true);
}

void LiveRoomClient::disconnectInternal(bool emitSignals, bool clearFallback)
{
    ++m_connectAttemptId;
    m_telemetryTimer.stop();
    m_telemetryDirty = false;
    m_pendingAutoRecord = false;

    if (emitSignals) {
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

    for (auto it = m_streamsByNsId.begin(); it != m_streamsByNsId.end(); ++it) {
        if (it->muxer) {
            it->muxer->stop();
            delete it->muxer;
            it->muxer = nullptr;
        }
        if (it->videoMuxer) {
            it->videoMuxer->stop();
            delete it->videoMuxer;
            it->videoMuxer = nullptr;
        }
    }

    m_bootstrapInfo = LibreConnect::LiveRoomBootstrapInfo{};
    m_connecting = false;
    m_connected = false;
    m_handRaised = false;
    m_nextResponderId = 1;
    m_nextNsCounter = 0;
    m_debugSoSyncCount = 0;
    m_debugControlCount = 0;
    m_debugUnknownBinaryCount = 0;
    m_debugAudioBinaryCount = 0;
    m_debugReassembledVideoCount = 0;
    m_debugChatCmdCount = 0;
    m_debugResponderCount = 0;
    m_debugDumpedUsersEvent = false;
    m_debugDumpedObjectsEvent = false;
    m_debugDumpedChatEvent = false;
    if (clearFallback) {
        m_usedCapturedBootstrap = false;
        m_didFreshFallback = false;
        m_didWebViewFetchFallback = false;
        m_fallbackRoomUrl.clear();
        m_fallbackWebSession = nullptr;
    }
    m_debugBinaryPerStream.clear();
    m_videoChunkBuffers.clear();
    m_activeChatPodId.clear();
    m_activeChatSoName.clear();
    m_attendeeMap.clear();
    m_streamsByNsId.clear();
    m_pendingPlayByNsId.clear();
    m_chatHistoryResponders.clear();
    m_seenChatKeys.clear();
    m_pendingLocalChatTexts.clear();
    m_subscribedSoNames.clear();
    m_subscribedChatPods.clear();
    m_subscribedStreamNames.clear();
    m_attendees.clear();
    m_activeStreams.clear();
    m_liveChatMessages.clear();
    m_binaryPacketsCount = 0;
    m_binaryBytesCount = 0;
    m_liveVideoUrl.clear();
    m_liveAudioUrls.clear();
    m_liveWebcamUrl.clear();
    m_liveWebcamStreams.clear();
    m_unsupportedVideoNotice.clear();
    m_unsupportedWebcamNotice.clear();
    m_userName.clear();
    m_userRole.clear();
    m_userId.clear();
    m_canPublishAudio = false;
    m_canPublishVideo = false;
    m_roomAllowsAudio = false;
    m_roomAllowsVideo = false;
    m_hasUserAudioOverride = false;
    m_userAudioAllowed = false;
    m_hasUserVideoOverride = false;
    m_userVideoAllowed = false;
    m_publishError.clear();
    m_statusText = tr("اتصال نیتیو قطع است");

    if (emitSignals) {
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
    disconnectInternal(true, true);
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
    // Build HTML5 bootstrap URL (?html-view=true)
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
        const QList<QNetworkCookie> allSessionCookies = session->allCookies();
        for (QNetworkCookie c : allSessionCookies) {
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
            if (c.domain().isEmpty()) {
                c.setDomain(host);
            }
            jar->insertCookie(c);
        }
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
    req.setTransferTimeout(kBootstrapTimeoutMs);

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

    disconnectInternal(true, true);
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

    disconnectInternal(false, false);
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
    disconnectInternal(false, false);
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

        // Exact universal Adobe Connect 10/11/12 HTML5 WebSocket handshake
        sendJson({{QStringLiteral("type"), QStringLiteral("WSFunc")},
                  {QStringLiteral("method"), QStringLiteral("startHeartbeat")},
                  {QStringLiteral("value"), true}});
        sendJson({{QStringLiteral("type"), QStringLiteral("WSFunc")},
                  {QStringLiteral("method"), QStringLiteral("fragmentVideoPacket")},
                  {QStringLiteral("value"), true}});
        // Request standard per-stream FLV audio (Nellymoser/Speex/AAC) rather than premixed browser audio
        sendJson({{QStringLiteral("type"), QStringLiteral("WSFunc")},
                  {QStringLiteral("method"), QStringLiteral("WantPremixedAudio")},
                  {QStringLiteral("value"), false}});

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

void LiveRoomClient::subscribeSharedObject(const QString &soName, bool persistence)
{
    const QString clean = soName.trimmed();
    if (clean.isEmpty() || m_subscribedSoNames.contains(clean)) {
        return;
    }
    m_subscribedSoNames.insert(clean);
    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("createAndConnectSharedObject")},
              {QStringLiteral("soName"), clean},
              {QStringLiteral("persistence"), persistence}});
}

void LiveRoomClient::subscribeCoreSharedObjects()
{
    const QList<QPair<QString, bool>> objects = {
        {QStringLiteral("public/all/userList"), false},
        {QStringLiteral("userList"), false},
        {QStringLiteral("public/all/gShell_users"), false},
        {QStringLiteral("presenters/all/gShell_users"), false},
        {QStringLiteral("public/all/roomInfo"), false},
        {QStringLiteral("roomInfo"), false},
        {QStringLiteral("public/all/podList"), false},
        {QStringLiteral("podList"), false},
        {QStringLiteral("public/all/layoutList"), false},
        {QStringLiteral("layoutList"), false},
        {QStringLiteral("public/all/gShell_objects"), true},
        {QStringLiteral("presenters/all/gShell_objects"), true},
        {QStringLiteral("public/all/streamList"), false},
        {QStringLiteral("presenters/all/RaiseHandQueue"), false},
        {QStringLiteral("presenters/all/ContentDb_so"), true},
        {QStringLiteral("public/all/chatPreferences"), true}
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

    QString msgSo = explicitSoName.trimmed();
    if (msgSo.isEmpty()) {
        msgSo = QStringLiteral("public/all/%1_message").arg(cleanPodId);
    }

    if (m_activeChatPodId.isEmpty()) {
        m_activeChatPodId = cleanPodId;
        m_activeChatSoName = msgSo;
    }

    if (m_subscribedChatPods.contains(cleanPodId)) {
        return;
    }
    m_subscribedChatPods.insert(cleanPodId);

    subscribeSharedObject(msgSo, false);

    const int histRespId = m_nextResponderId++;
    m_chatHistoryResponders.insert(histRespId);
    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("call")},
              {QStringLiteral("method-name"), QStringLiteral("clientToServerCall")},
              {QStringLiteral("params"), QJsonArray{cleanPodId, QStringLiteral("getHistory"), QJsonArray{}}},
              {QStringLiteral("responderId"), histRespId}});
}

void LiveRoomClient::discoverPodsFromValue(const QString &key, const QJsonValue &val)
{
    if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (const QJsonValue &entry : arr) {
            discoverPodsFromValue(key, entry);
        }
        return;
    }
    if (!val.isObject()) {
        return;
    }

    const QJsonObject obj = val.toObject();
    const QString podType = firstNonEmptyString(
        obj,
        {QStringLiteral("type"), QStringLiteral("podType"), QStringLiteral("className"), QStringLiteral("component")});
    const QString podId = firstNonEmptyString(
        obj,
        {QStringLiteral("podID"), QStringLiteral("podId"), QStringLiteral("id")});
    const QString effectiveId = !podId.isEmpty() ? podId : key;
    const QString explicitMsgSo = firstNonEmptyString(
        obj,
        {QStringLiteral("messageSoName"), QStringLiteral("soName"),
         QStringLiteral("sharedObjectName"), QStringLiteral("messageSO"),
         QStringLiteral("stageSoName")});

    if (isLiveDebugEnabled() && !podType.isEmpty()) {
        qInfo().noquote() << QStringLiteral("[LiveDebug Pod] key=%1 id=%2 type=%3 name=%4")
                                 .arg(key, effectiveId, podType, obj.value(QStringLiteral("name")).toString());
    }

    const bool isChatPodType = podType.compare(QLatin1String("FtChat"), Qt::CaseInsensitive) == 0
        || podType.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
        || (effectiveId.contains(QLatin1String("chat"), Qt::CaseInsensitive)
            && !effectiveId.contains(QLatin1String("chatPreferences"), Qt::CaseInsensitive)
            && !obj.contains(QStringLiteral("pods")));

    if (isChatPodType && !effectiveId.isEmpty()) {
        subscribeChatPod(effectiveId, explicitMsgSo);
    }

    const bool isVideoPodType = podType.compare(QLatin1String("FtStage"), Qt::CaseInsensitive) == 0
        || podType.contains(QLatin1String("FtStage"), Qt::CaseInsensitive)
        || podType.contains(QLatin1String("Video"), Qt::CaseInsensitive)
        || podType.contains(QLatin1String("Camera"), Qt::CaseInsensitive)
        || effectiveId.contains(QLatin1String("FtStage"), Qt::CaseInsensitive);

    if (isVideoPodType && !effectiveId.isEmpty()) {
        const QString stageSo = !explicitMsgSo.isEmpty()
            ? explicitMsgSo
            : QStringLiteral("public/all/%1").arg(effectiveId);
        subscribeSharedObject(stageSo, false);
        subscribeSharedObject(QStringLiteral("public/all/FtStage"), false);
        updatePublishRightsFromRoomOrStage(obj, stageSo);
    }

    // Layouts in layoutList often nest pod descriptors under "pods" or "podList"
    for (const QString &nestedKey : {QStringLiteral("pods"), QStringLiteral("podList"), QStringLiteral("objects")}) {
        if (!obj.contains(nestedKey)) {
            continue;
        }
        const QJsonValue nested = obj.value(nestedKey);
        if (nested.isObject()) {
            const QJsonObject nestedObj = nested.toObject();
            for (auto it = nestedObj.constBegin(); it != nestedObj.constEnd(); ++it) {
                discoverPodsFromValue(it.key(), it.value());
            }
        } else if (nested.isArray()) {
            discoverPodsFromValue(QString(), nested);
        }
    }
}

void LiveRoomClient::subscribeStream(const QString &streamName,
                                     const QString &speakerId,
                                     const QString &speakerName)
{
    if (streamName.isEmpty()) {
        return;
    }
    if (m_subscribedStreamNames.contains(streamName)) {
        bool metadataUpdated = false;
        for (auto it = m_streamsByNsId.begin(); it != m_streamsByNsId.end(); ++it) {
            if (it->streamName == streamName) {
                if (!speakerId.isEmpty() && it->speakerId.isEmpty()) {
                    it->speakerId = speakerId;
                    metadataUpdated = true;
                }
                if (!speakerName.isEmpty() && it->speakerName.isEmpty()) {
                    it->speakerName = speakerName;
                    metadataUpdated = true;
                }
                break;
            }
        }
        if (metadataUpdated) {
            rebuildStreamsVariant();
            rebuildMediaUrls();
        }
        return;
    }
    m_subscribedStreamNames.insert(streamName);

    const QString nsId = QStringLiteral("nsID_%1").arg(m_nextNsCounter++);
    StreamStats stats;
    stats.nsId = nsId;
    stats.streamName = streamName;
    stats.speakerId = speakerId.trimmed();
    stats.speakerName = speakerName.trimmed();
    if (streamName.contains(QLatin1String("screenshare"), Qt::CaseInsensitive)) {
        stats.kind = QStringLiteral("screenshare");
    } else if (streamName.contains(QLatin1String("Voip"), Qt::CaseInsensitive)
               || streamName.contains(QLatin1String("audio"), Qt::CaseInsensitive)) {
        stats.kind = QStringLiteral("audio");
    } else {
        stats.kind = QStringLiteral("video");
    }

    const bool hasAudio = (stats.kind == QLatin1String("audio") || stats.kind == QLatin1String("video"));
    const bool hasVideo = (stats.kind == QLatin1String("screenshare") || stats.kind == QLatin1String("video"));
    auto *muxer = new LibreConnect::LiveFlvMuxer(streamName, hasAudio, hasVideo, this);
    if (muxer->start()) {
        stats.muxer = muxer;
    } else {
        delete muxer;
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

void LiveRoomClient::stopStreamVideoMuxer(StreamStats &st)
{
    if (st.videoMuxer) {
        st.videoMuxer->stop();
        delete st.videoMuxer;
        st.videoMuxer = nullptr;
    }
    st.hasVideoMedia = false;
    st.lastVideoPacketMs = 0;
    st.hasMedia = st.hasAudioMedia || (st.kind != QLatin1String("audio") && st.hasVideoMedia);
}

void LiveRoomClient::checkStaleWebcamStreams(qint64 nowMs)
{
    constexpr qint64 kWebcamInactivityMs = 11000;
    const qint64 effectiveNow = (nowMs > 0) ? nowMs : QDateTime::currentMSecsSinceEpoch();
    bool changed = false;
    for (auto it = m_streamsByNsId.begin(); it != m_streamsByNsId.end(); ++it) {
        if (it->videoMuxer && it->hasVideoMedia && it->lastVideoPacketMs > 0
            && (effectiveNow - it->lastVideoPacketMs) >= kWebcamInactivityMs) {
            stopStreamVideoMuxer(*it);
            m_videoChunkBuffers.remove(it.key());
            changed = true;
        }
    }
    if (changed) {
        rebuildStreamsVariant();
        rebuildMediaUrls();
    }
}

QString LiveRoomClient::resolveSpeakerName(const StreamStats &st) const
{
    if (!st.speakerName.isEmpty()) {
        return st.speakerName;
    }
    if (!st.speakerId.isEmpty() && m_attendeeMap.contains(st.speakerId)) {
        const QString n = m_attendeeMap.value(st.speakerId).value(QStringLiteral("name")).toString().trimmed();
        if (!n.isEmpty()) {
            return n;
        }
    }
    static const QRegularExpression voipIdRe(QStringLiteral(R"(cameraVoip_(\d+))"));
    const QRegularExpressionMatch m = voipIdRe.match(st.streamName);
    if (m.hasMatch()) {
        const QString candidateId = m.captured(1);
        if (m_attendeeMap.contains(candidateId)) {
            const QString n = m_attendeeMap.value(candidateId).value(QStringLiteral("name")).toString().trimmed();
            if (!n.isEmpty()) {
                return n;
            }
        }
    }
    return {};
}

QString LiveRoomClient::resolveSpeakerRole(const StreamStats &st) const
{
    if (!st.speakerId.isEmpty() && m_attendeeMap.contains(st.speakerId)) {
        return m_attendeeMap.value(st.speakerId).value(QStringLiteral("role")).toString();
    }
    static const QRegularExpression voipIdRe(QStringLiteral(R"(cameraVoip_(\d+))"));
    const QRegularExpressionMatch m = voipIdRe.match(st.streamName);
    if (m.hasMatch()) {
        const QString candidateId = m.captured(1);
        if (m_attendeeMap.contains(candidateId)) {
            return m_attendeeMap.value(candidateId).value(QStringLiteral("role")).toString();
        }
    }
    if (!st.speakerName.isEmpty()) {
        for (auto it = m_attendeeMap.cbegin(); it != m_attendeeMap.cend(); ++it) {
            if (it.value().value(QStringLiteral("name")).toString() == st.speakerName) {
                return it.value().value(QStringLiteral("role")).toString();
            }
        }
    }
    return {};
}

void LiveRoomClient::unsubscribeStream(const QString &streamNameOrKey)
{
    if (streamNameOrKey.isEmpty()) {
        return;
    }

    QString targetNsId;
    for (auto it = m_streamsByNsId.constBegin(); it != m_streamsByNsId.constEnd(); ++it) {
        if (it->streamName == streamNameOrKey
            || it->streamName.endsWith(QLatin1Char('/') + streamNameOrKey)
            || it.key() == streamNameOrKey) {
            targetNsId = it.key();
            break;
        }
    }
    if (targetNsId.isEmpty()) {
        return;
    }

    StreamStats removed = m_streamsByNsId.take(targetNsId);
    if (m_recorder && m_recordingState == RecordingActive) {
        m_recorder->closeStream(targetNsId);
    }
    m_videoChunkBuffers.remove(targetNsId);
    m_pendingPlayByNsId.remove(targetNsId);
    m_subscribedStreamNames.remove(removed.streamName);
    if (removed.muxer) {
        removed.muxer->stop();
        delete removed.muxer;
        removed.muxer = nullptr;
    }
    if (removed.videoMuxer) {
        removed.videoMuxer->stop();
        delete removed.videoMuxer;
        removed.videoMuxer = nullptr;
    }

    bool noticeChanged = false;
    if (removed.kind == QLatin1String("screenshare") && !m_unsupportedVideoNotice.isEmpty()) {
        m_unsupportedVideoNotice.clear();
        noticeChanged = true;
    } else if (removed.kind != QLatin1String("screenshare") && !m_unsupportedWebcamNotice.isEmpty()) {
        m_unsupportedWebcamNotice.clear();
        noticeChanged = true;
    }

    rebuildStreamsVariant();
    const QString prevVideo = m_liveVideoUrl;
    const QString prevWebcam = m_liveWebcamUrl;
    const QStringList prevAudio = m_liveAudioUrls;
    const QVariantList prevWebcams = m_liveWebcamStreams;
    rebuildMediaUrls();
    if (noticeChanged
        && prevVideo == m_liveVideoUrl
        && prevWebcam == m_liveWebcamUrl
        && prevAudio == m_liveAudioUrls
        && prevWebcams == m_liveWebcamStreams) {
        emit liveMediaUrlsChanged();
    }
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
    const QString cleanText = cleanChatText(text);
    if (cleanText.isEmpty()) {
        return;
    }
    if (!dedupKey.isEmpty()) {
        if (m_seenChatKeys.contains(dedupKey)) {
            return;
        }
        m_seenChatKeys.insert(dedupKey);
    }
    if (fromServerEcho) {
        const qsizetype pendingIdx = m_pendingLocalChatTexts.indexOf(cleanText);
        if (pendingIdx >= 0 && (m_userName.isEmpty() || sender == m_userName)) {
            m_pendingLocalChatTexts.removeAt(pendingIdx);
            return;
        }
    }
    const QString timeStr = (hasWhen && whenMs > 0)
        ? QDateTime::fromMSecsSinceEpoch(whenMs).toLocalTime().toString(QStringLiteral("HH:mm"))
        : QTime::currentTime().toString(QStringLiteral("HH:mm"));
    QVariantMap msg;
    msg.insert(QStringLiteral("sender"), sender.isEmpty() ? tr("کاربر") : sender);
    msg.insert(QStringLiteral("text"), cleanText);
    msg.insert(QStringLiteral("time"), timeStr);
    if (hasWhen) {
        msg.insert(QStringLiteral("when"), whenMs);
    }
    if (!fromPid.isEmpty()) {
        msg.insert(QStringLiteral("fromPID"), fromPid);
    }
    if (!toName.isEmpty()) {
        msg.insert(QStringLiteral("toName"), toName);
    }
    if (!color.isEmpty()) {
        msg.insert(QStringLiteral("color"), color);
    }
    if (msgType >= 0) {
        msg.insert(QStringLiteral("type"), msgType);
    }
    m_liveChatMessages.append(msg);
    while (m_liveChatMessages.size() > kMaxLiveChatHistory) {
        m_liveChatMessages.removeFirst();
    }
    if (m_recorder && m_recordingState == RecordingActive) {
        m_recorder->pushChatMessage(sender.isEmpty() ? tr("کاربر") : sender,
                                    cleanText,
                                    fromPid,
                                    color,
                                    whenMs,
                                    hasWhen);
    }
    emit chatChanged();
}

void LiveRoomClient::parseChatMessageObject(const QJsonObject &rawMsgObj, const QString &fallbackKey)
{
    QJsonObject msgObj = rawMsgObj;
    for (int depth = 0; depth < 3 && msgObj.value(QStringLiteral("arg_0")).isObject(); ++depth) {
        msgObj = msgObj.value(QStringLiteral("arg_0")).toObject();
    }

    const int typingStatus = msgObj.value(QStringLiteral("typingStatus")).toInt(-1);
    if (typingStatus == 6 || typingStatus == 7) {
        return;
    }

    const QString text = firstNonEmptyString(
        msgObj,
        {QStringLiteral("text"), QStringLiteral("msg"), QStringLiteral("message"),
         QStringLiteral("body"), QStringLiteral("htmlText"), QStringLiteral("plainText")});
    const QString cleanText = cleanChatText(text);
    if (cleanText.isEmpty()) {
        return;
    }

    QString sender = firstNonEmptyString(
        msgObj,
        {QStringLiteral("fromName"), QStringLiteral("userName"), QStringLiteral("sender"),
         QStringLiteral("senderName"), QStringLiteral("name"), QStringLiteral("fullName"),
         QStringLiteral("login")});
    if (sender.isEmpty() && msgObj.value(QStringLiteral("from")).isObject()) {
        sender = firstNonEmptyString(
            msgObj.value(QStringLiteral("from")).toObject(),
            {QStringLiteral("fullName"), QStringLiteral("name"), QStringLiteral("userName"), QStringLiteral("login")});
    }

    bool hasWhen = false;
    const qint64 whenMs = extractWhenMs(msgObj, &hasWhen);
    const QString fromPid = firstNonEmptyString(
        msgObj,
        {QStringLiteral("fromPID"), QStringLiteral("fromPid"), QStringLiteral("fromID")});
    const QString toName = jsonValueToString(msgObj.value(QStringLiteral("toName")));
    const QString color = jsonValueToString(msgObj.value(QStringLiteral("color")));
    int msgType = -1;
    if (msgObj.contains(QStringLiteral("type"))) {
        const QJsonValue typeVal = msgObj.value(QStringLiteral("type"));
        if (typeVal.isDouble()) {
            msgType = typeVal.toInt(-1);
        } else if (typeVal.isString()) {
            bool okType = false;
            const int parsedType = typeVal.toString().trimmed().toInt(&okType);
            if (okType) {
                msgType = parsedType;
            }
        }
    }

    QString dedupKey;
    if (hasWhen) {
        dedupKey = QStringLiteral("when:%1|%2|%3").arg(QString::number(whenMs), fromPid, cleanText);
    } else {
        const QString msgId = firstNonEmptyString(
            msgObj,
            {QStringLiteral("msgID"), QStringLiteral("id"), QStringLiteral("seq"),
             QStringLiteral("timeStamp"), QStringLiteral("timestamp"), QStringLiteral("time")});
        if (!msgId.isEmpty()) {
            dedupKey = msgId + QLatin1Char('|') + sender + QLatin1Char('|') + cleanText;
        } else if (!fallbackKey.isEmpty()) {
            dedupKey = fallbackKey + QLatin1Char('|') + sender + QLatin1Char('|') + cleanText;
        }
    }

    appendChatMessage(sender, text, true, dedupKey, whenMs, hasWhen, fromPid, toName, color, msgType);
}

void LiveRoomClient::parseChatHistory(const QJsonValue &historyVal, const QString &keyPrefix)
{
    struct HistoryEntry {
        QJsonObject obj;
        QString rawKey;
        qint64 numericKey = 0;
        bool hasNumericKey = false;
        qint64 whenMs = 0;
        bool hasWhen = false;
    };

    auto unwrapArg0 = [](QJsonObject obj) {
        for (int depth = 0; depth < 3 && obj.value(QStringLiteral("arg_0")).isObject(); ++depth) {
            obj = obj.value(QStringLiteral("arg_0")).toObject();
        }
        return obj;
    };

    QList<HistoryEntry> entries;
    if (historyVal.isArray()) {
        const QJsonArray arr = historyVal.toArray();
        entries.reserve(arr.size());
        for (int i = 0; i < arr.size(); ++i) {
            if (!arr.at(i).isObject()) {
                continue;
            }
            HistoryEntry entry;
            entry.obj = unwrapArg0(arr.at(i).toObject());
            entry.rawKey = QString::number(i);
            entry.numericKey = i;
            entry.hasNumericKey = true;
            entry.whenMs = extractWhenMs(entry.obj, &entry.hasWhen);
            entries.append(std::move(entry));
        }
    } else if (historyVal.isObject()) {
        const QJsonObject histObj = historyVal.toObject();
        if (histObj.value(QStringLiteral("text")).isString()
            || histObj.value(QStringLiteral("msg")).isString()
            || histObj.value(QStringLiteral("message")).isString()
            || histObj.value(QStringLiteral("body")).isString()) {
            parseChatMessageObject(histObj, keyPrefix);
            return;
        }

        entries.reserve(histObj.size());
        for (auto it = histObj.constBegin(); it != histObj.constEnd(); ++it) {
            if (!it.value().isObject()) {
                continue;
            }
            HistoryEntry entry;
            entry.obj = unwrapArg0(it.value().toObject());
            entry.rawKey = it.key();
            bool okNum = false;
            const qint64 numKey = it.key().trimmed().toLongLong(&okNum);
            if (okNum) {
                entry.numericKey = numKey;
                entry.hasNumericKey = true;
            }
            entry.whenMs = extractWhenMs(entry.obj, &entry.hasWhen);
            entries.append(std::move(entry));
        }
    } else {
        return;
    }

    std::stable_sort(entries.begin(), entries.end(), [](const HistoryEntry &a, const HistoryEntry &b) {
        if (a.hasWhen && b.hasWhen && a.whenMs != b.whenMs) {
            return a.whenMs < b.whenMs;
        }
        if (a.hasWhen != b.hasWhen) {
            return a.hasWhen;
        }
        if (a.hasNumericKey && b.hasNumericKey && a.numericKey != b.numericKey) {
            return a.numericKey < b.numericKey;
        }
        if (a.hasNumericKey != b.hasNumericKey) {
            return a.hasNumericKey;
        }
        return a.rawKey < b.rawKey;
    });

    for (const HistoryEntry &entry : entries) {
        const QString itemKey = keyPrefix.isEmpty()
            ? entry.rawKey
            : (keyPrefix + QLatin1Char(':') + entry.rawKey);
        parseChatMessageObject(entry.obj, itemKey);
    }
}

bool LiveRoomClient::isValidFlvVideoPayload(const QByteArray &payload)
{
    if (payload.size() < 2) {
        return false;
    }
    if (payload.left(16).contains(QByteArrayLiteral("F0V0V"))) {
        return false;
    }
    const std::uint8_t b0 = static_cast<std::uint8_t>(payload.at(0));
    const std::uint8_t frameTypeNibble = (b0 >> 4) & 0x0F;
    const std::uint8_t codecId = b0 & 0x0F;
    return frameTypeNibble >= 1 && frameTypeNibble <= 5 && codecId >= 2 && codecId <= 7;
}

bool LiveRoomClient::isValidFlvAudioPayload(const QByteArray &payload)
{
    if (payload.size() < 2) {
        return false;
    }
    const std::uint8_t b0 = static_cast<std::uint8_t>(payload.at(0));
    const std::uint8_t soundFormat = (b0 >> 4) & 0x0F;
    return soundFormat != 9 && soundFormat != 12 && soundFormat != 13;
}

void LiveRoomClient::parseChatPayload(const QJsonValue &val, const QString &keyPrefix)
{
    if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (int i = 0; i < arr.size(); ++i) {
            parseChatPayload(arr.at(i), keyPrefix.isEmpty() ? QString() : QStringLiteral("%1#%2").arg(keyPrefix).arg(i));
        }
        return;
    }
    if (!val.isObject()) {
        return;
    }

    const QJsonObject obj = val.toObject();
    if (obj.contains(QStringLiteral("arg_0"))) {
        const QJsonValue a0 = obj.value(QStringLiteral("arg_0"));
        if (a0.isObject() || a0.isArray()) {
            parseChatPayload(a0, keyPrefix);
            return;
        }
    }
    if (obj.contains(QStringLiteral("history"))) {
        parseChatHistory(obj.value(QStringLiteral("history")), keyPrefix);
        return;
    }
    if (obj.contains(QStringLiteral("messages"))) {
        parseChatHistory(obj.value(QStringLiteral("messages")), keyPrefix);
        return;
    }

    // Check direct chat message object first
    if (obj.contains(QStringLiteral("text"))
        || obj.contains(QStringLiteral("msg"))
        || obj.contains(QStringLiteral("message"))
        || obj.contains(QStringLiteral("body"))) {
        parseChatMessageObject(obj, keyPrefix);
        return;
    }

    // Otherwise handle numbered/keyed history map: { "0": {...}, "1": {...} }
    QList<int> numericKeys;
    QStringList otherKeys;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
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
        const QString k = QString::number(idx);
        parseChatPayload(obj.value(k), keyPrefix.isEmpty() ? k : (keyPrefix + QLatin1Char(':') + k));
    }
    for (const QString &k : otherKeys) {
        parseChatPayload(obj.value(k), keyPrefix.isEmpty() ? k : (keyPrefix + QLatin1Char(':') + k));
    }
}

void LiveRoomClient::handleSoSync(const QJsonObject &obj)
{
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

    const QList<SyncEventItem> events = extractSyncEvents(obj, msgType);

    if (isLiveDebugEnabled() && m_debugSoSyncCount < kMaxDebugSoSyncLogs) {
        ++m_debugSoSyncCount;
        QString firstEvtSummary = QStringLiteral("-");
        if (!events.isEmpty()) {
            const SyncEventItem &first = events.constFirst();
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
        if (isChatMessageSoName(soName)
            || cmdString.compare(QLatin1String("message"), Qt::CaseInsensitive) == 0
            || cmdString.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
            || cmdString.contains(QLatin1String("Message"), Qt::CaseInsensitive)
            || cmdString.contains(QLatin1String("History"), Qt::CaseInsensitive)) {
            const QString prefix = !soName.isEmpty()
                ? (soName + QLatin1Char(':') + cmdString)
                : cmdString;
            parseChatPayload(obj.value(QStringLiteral("params")), prefix);
        }
    }

    bool attendeesUpdated = false;
    bool roomInfoUpdated = false;

    for (const SyncEventItem &ev : events) {
        const QString &code = ev.opcode;
        const QString &key = ev.key;
        const QJsonValue &newVal = ev.newValue;

        if (code == QLatin1String("clear")) {
            if (isUserListSoName(soName)) {
                for (auto it = m_attendeeMap.begin(); it != m_attendeeMap.end(); ) {
                    if (it.value().value(QStringLiteral("_sourceSo")).toString() == soName) {
                        it = m_attendeeMap.erase(it);
                        attendeesUpdated = true;
                    } else {
                        ++it;
                    }
                }
            }
            continue;
        }

        if (isLiveDebugEnabled() && !ev.rawEvent.isEmpty()) {
            const auto dumpSample = [&](const QString &tag) {
                const QString rawJson = QString::fromUtf8(QJsonDocument(ev.rawEvent).toJson(QJsonDocument::Compact));
                qInfo().noquote() << QStringLiteral("[LiveDebug Sample %1 soName=%2] %3")
                                         .arg(tag, soName, rawJson.left(600));
            };
            if (!m_debugDumpedUsersEvent && isUserListSoName(soName)) {
                m_debugDumpedUsersEvent = true;
                dumpSample(QStringLiteral("Users"));
            } else if (!m_debugDumpedObjectsEvent && isPodListSoName(soName)) {
                m_debugDumpedObjectsEvent = true;
                dumpSample(QStringLiteral("Objects"));
            } else if (!m_debugDumpedChatEvent && isChatMessageSoName(soName)) {
                m_debugDumpedChatEvent = true;
                dumpSample(QStringLiteral("Chat"));
            }
        }

        // 1. Room Info
        if (isRoomInfoSoName(soName)) {
            QString rName;
            if (newVal.isObject()) {
                const QJsonObject roomObj = newVal.toObject();
                rName = firstNonEmptyString(
                    roomObj,
                    {QStringLiteral("roomName"), QStringLiteral("name"), QStringLiteral("title")});
                updatePublishRightsFromRoomOrStage(roomObj, soName);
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
                    updatePublishRightsFromRoomOrStage(synth, soName);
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
        } else if (userObj.value(QStringLiteral("info")).isObject() && isUserListSoName(soName)) {
            userObj = userObj.value(QStringLiteral("info")).toObject();
        }

        if (isUserListSoName(soName) || (!userObj.isEmpty() && looksLikeUserObject(userObj))) {
            if (code == QLatin1String("delete") || code == QLatin1String("remove")) {
                if (!key.isEmpty()) {
                    m_attendeeMap.remove(key);
                    for (auto it = m_attendeeMap.begin(); it != m_attendeeMap.end(); ) {
                        if (it.value().value(QStringLiteral("_rawKey")).toString() == key
                            && it.value().value(QStringLiteral("_sourceSo")).toString() == soName) {
                            it = m_attendeeMap.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    attendeesUpdated = true;
                }
            } else if (!userObj.isEmpty()) {
                const QString displayName = firstNonEmptyString(
                    userObj,
                    {QStringLiteral("fullName"), QStringLiteral("name"),
                     QStringLiteral("displayName"), QStringLiteral("userName"),
                     QStringLiteral("login")});
                if (!displayName.isEmpty()) {
                    QString canonicalId = firstNonEmptyString(
                        userObj,
                        {QStringLiteral("userID"), QStringLiteral("id")});
                    if (canonicalId.isEmpty()) {
                        canonicalId = key;
                    }
                    if (canonicalId.isEmpty()) {
                        canonicalId = displayName;
                    }
                    const QString rawRole = firstNonEmptyString(
                        userObj,
                        {QStringLiteral("role"), QStringLiteral("type"), QStringLiteral("userRole")});
                    const QString normRole = normalizeRole(rawRole);
                    QVariantMap row;
                    row.insert(QStringLiteral("id"), canonicalId);
                    row.insert(QStringLiteral("name"), displayName);
                    row.insert(QStringLiteral("role"), normRole);
                    row.insert(QStringLiteral("_rawKey"), key);
                    row.insert(QStringLiteral("_sourceSo"), soName);
                    m_attendeeMap.insert(canonicalId, row);
                    attendeesUpdated = true;

                    const bool isSelf = (!m_userId.isEmpty()
                                         && (canonicalId == m_userId || key == m_userId))
                        || (!m_userName.isEmpty() && displayName == m_userName);
                    if (isSelf) {
                        if (!rawRole.isEmpty() && normRole != m_userRole) {
                            m_userRole = normRole;
                            roomInfoUpdated = true;
                        }
                        updatePublishRightsFromUserObj(userObj, key, soName);
                    }
                }
            }
        }

        // 3. Active media streams (streamList)
        const QJsonObject newObj = newVal.toObject();
        const QString descStreamName = newObj.value(QStringLiteral("streamName")).toString().trimmed();
        const QString descStreamType = firstNonEmptyString(
            newObj, {QStringLiteral("streamType"), QStringLiteral("type")});
        const QString speakerId = firstNonEmptyString(
            newObj,
            {QStringLiteral("userID"), QStringLiteral("userId"),
             QStringLiteral("speakerID"), QStringLiteral("speakerId"),
             QStringLiteral("publisherID"), QStringLiteral("publisherId"),
             QStringLiteral("ownerID"), QStringLiteral("ownerId")});
        const QString speakerName = firstNonEmptyString(
            newObj,
            {QStringLiteral("speakerName"), QStringLiteral("fullName"),
             QStringLiteral("userName"), QStringLiteral("displayName")});
        if (isStreamListSoName(soName)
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
                    || streamNameMatchesUserId(sName, m_userId));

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
                    bool stopped = false;
                    for (auto stIt = m_streamsByNsId.begin(); stIt != m_streamsByNsId.end(); ++stIt) {
                        if ((stIt->streamName == sName || stIt->streamName.endsWith(QLatin1Char('/') + key))
                            && stIt->videoMuxer) {
                            stopStreamVideoMuxer(*stIt);
                            m_videoChunkBuffers.remove(stIt.key());
                            stopped = true;
                        }
                    }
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
                const bool targetIsSelf = !m_userId.isEmpty()
                    && (key == m_userId || speakerId == m_userId);
                if (targetIsSelf) {
                    updatePublishRightsFromUserObj(newObj, key, soName);
                } else if (speakerId.isEmpty() && descStreamName.isEmpty()) {
                    updatePublishRightsFromRoomOrStage(newObj, soName);
                }
            }
            const bool isStageStop = (code == QLatin1String("delete") || code == QLatin1String("remove"))
                || (newObj.contains(QStringLiteral("hasVideo")) && !newObj.value(QStringLiteral("hasVideo")).toBool(true))
                || (newObj.contains(QStringLiteral("video")) && newObj.value(QStringLiteral("video")).isBool() && !newObj.value(QStringLiteral("video")).toBool())
                || (newObj.contains(QStringLiteral("playing")) && newObj.value(QStringLiteral("playing")).isBool() && !newObj.value(QStringLiteral("playing")).toBool())
                || (newObj.contains(QStringLiteral("camera")) && newObj.value(QStringLiteral("camera")).isBool() && !newObj.value(QStringLiteral("camera")).toBool());
            if (isStageStop) {
                bool stopped = false;
                for (auto stIt = m_streamsByNsId.begin(); stIt != m_streamsByNsId.end(); ++stIt) {
                    if (!stIt->videoMuxer) {
                        continue;
                    }
                    const bool matchStream = (!descStreamName.isEmpty()
                                              && (stIt->streamName == descStreamName
                                                  || stIt->streamName.endsWith(QLatin1Char('/') + descStreamName)))
                        || (!key.isEmpty()
                            && (stIt->streamName == key
                                || stIt->streamName.endsWith(QLatin1Char('/') + key)
                                || stIt->speakerId == key))
                        || (!speakerId.isEmpty() && stIt->speakerId == speakerId);
                    if (matchStream) {
                        stopStreamVideoMuxer(*stIt);
                        m_videoChunkBuffers.remove(stIt.key());
                        stopped = true;
                    }
                }
                if (stopped) {
                    rebuildStreamsVariant();
                    rebuildMediaUrls();
                }
            }
        }

        // 4. Discover Chat & FtStage Pods from podList / layoutList / gShell_objects
        if (isPodListSoName(soName) && code != QLatin1String("delete") && code != QLatin1String("remove")) {
            discoverPodsFromValue(key, newVal);
        }

        // 5. Chat messages arriving via <podID>_message SharedObject or SO send/sendMessage
        const bool isSendOpcode = (code == QLatin1String("send")
                                   || code == QLatin1String("sendmessage")
                                   || code == QLatin1String("onmessage"));
        if ((isChatMessageSoName(soName) || isSendOpcode)
            && code != QLatin1String("delete")
            && code != QLatin1String("remove")) {
            const QString slotPrefix = (!soName.isEmpty() && !key.isEmpty())
                ? (soName + QLatin1Char(':') + key)
                : QString();
            parseChatPayload(newVal, slotPrefix);
        }
    }

    if (roomInfoUpdated) {
        emit roomInfoChanged();
    }
    if (attendeesUpdated) {
        rebuildAttendeesVariant();
        if (!m_liveWebcamStreams.isEmpty()) {
            rebuildMediaUrls();
        }
    }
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
                sendPublishOnStream(m_publishNsId, m_publishStreamName);
                syncPublisherPipelines();
            }
            return;
        }
        if (code == QLatin1String("Success") && m_pendingPlayByNsId.contains(nsId)) {
            const QString streamName = m_pendingPlayByNsId.take(nsId);
            sendPlayForStream(nsId, streamName);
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
        const bool isTrackedChatResponder = (responderId >= 0) && m_chatHistoryResponders.remove(responderId);
        if (isSuccessResp && (isTrackedChatResponder || hasHistoryPayload)) {
            parseChatPayload(paramsVal, QStringLiteral("hist"));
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
            m_userName = arg0.value(QStringLiteral("userName")).toString();
            const QString normLoginRole = normalizeRole(arg0.value(QStringLiteral("role")).toString());
            m_userRole = normLoginRole;
            m_userId = QString::number(static_cast<qint64>(arg0.value(QStringLiteral("userID")).toDouble()));
            m_statusText = tr("متصل به کلاس زنده (%1)").arg(m_serverHost);
            m_telemetryTimer.start();
            {
                std::optional<bool> initAudio;
                std::optional<bool> initVideo;
                extractRightsFlags(arg0, initAudio, initVideo, false, true);
                if (initAudio.has_value() && *initAudio) {
                    m_hasUserAudioOverride = true;
                    m_userAudioAllowed = true;
                }
                if (initVideo.has_value() && *initVideo) {
                    m_hasUserVideoOverride = true;
                    m_userVideoAllowed = true;
                }
            }
            recomputePublishRights();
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
            parseChatPayload(arg0);
        } else if (paramsVal.isArray()) {
            parseChatPayload(paramsVal);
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
            targetObj = pObj.value(QStringLiteral("arg_0")).isObject()
                ? pObj.value(QStringLiteral("arg_0")).toObject()
                : pObj;
        } else if (paramsVal.isArray() && !paramsVal.toArray().isEmpty() && paramsVal.toArray().first().isObject()) {
            targetObj = paramsVal.toArray().first().toObject();
        }
        if (!targetObj.isEmpty()
            && !targetObj.contains(QStringLiteral("streamName"))
            && !targetObj.contains(QStringLiteral("podID"))) {
            const QString targetUid = firstNonEmptyString(
                targetObj, {QStringLiteral("userID"), QStringLiteral("userId"), QStringLiteral("id")});
            if (targetUid.isEmpty() || targetUid == m_userId) {
                const QString newRole = firstNonEmptyString(
                    targetObj, {QStringLiteral("role"), QStringLiteral("userRole")});
                if (!newRole.isEmpty()) {
                    const QString normRole = normalizeRole(newRole);
                    if (normRole != m_userRole) {
                        m_userRole = normRole;
                        emit roomInfoChanged();
                    }
                }
                if (targetUid.isEmpty()) {
                    updatePublishRightsFromRoomOrStage(targetObj, command);
                    if (command.contains(QLatin1String("right"), Qt::CaseInsensitive)
                        || command.contains(QLatin1String("permission"), Qt::CaseInsensitive)) {
                        updatePublishRightsFromUserObj(targetObj, targetUid, command);
                    }
                } else {
                    updatePublishRightsFromUserObj(targetObj, targetUid, command);
                }
                recomputePublishRights();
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
            parseChatPayload(arg0);
        } else if (paramsVal.isArray()) {
            parseChatPayload(paramsVal);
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

            const bool isAudioStream = (it->kind == QLatin1String("audio"));
            const bool isVideoStream = (it->kind == QLatin1String("screenshare") || it->kind == QLatin1String("video"));
            const bool isAudioPacket = (frame.frameType == 0x08 || frame.frameType == 0x03)
                || (isAudioStream
                    && frame.frameType != 0x09
                    && frame.frameType != 0x04
                    && frame.frameType != 0x12
                    && isValidFlvAudioPayload(frame.payload));
            const bool isVideoPacket = !isAudioPacket
                && (frame.frameType == 0x09 || frame.frameType == 0x04
                    || (isVideoStream && frame.frameType != 0x12));

            if (isLiveDebugEnabled() && isAudioStream && isAudioPacket && m_debugAudioBinaryCount < 3) {
                ++m_debugAudioBinaryCount;
                qInfo().noquote() << QStringLiteral("[LiveDebug BinAudio #%1] nsId=%2 stream=%3 frameType=0x%4 ts=%5 payloadSize=%6 payloadHex=%7 rawHex=%8")
                                         .arg(m_debugAudioBinaryCount)
                                         .arg(frame.nsId, it->streamName)
                                         .arg(frame.frameType, 2, 16, QLatin1Char('0'))
                                         .arg(frame.timestampMs)
                                         .arg(frame.payload.size())
                                         .arg(QString::fromLatin1(frame.payload.left(24).toHex(' ')),
                                              QString::fromLatin1(data.left(32).toHex(' ')));
            } else if (isLiveDebugEnabled() && m_debugBinaryPerStream.value(frame.nsId) < 3) {
                const int idx = m_debugBinaryPerStream.value(frame.nsId) + 1;
                m_debugBinaryPerStream.insert(frame.nsId, idx);
                qInfo().noquote() << QStringLiteral("[LiveDebug Bin #%1 %2] stream=%3 kind=%4 frameType=0x%5 ts=%6 payloadSize=%7 payloadHex=%8 rawHex=%9")
                                         .arg(idx)
                                         .arg(frame.nsId, it->streamName, it->kind)
                                         .arg(frame.frameType, 2, 16, QLatin1Char('0'))
                                         .arg(frame.timestampMs)
                                         .arg(frame.payload.size())
                                         .arg(QString::fromLatin1(frame.payload.left(24).toHex(' ')),
                                              QString::fromLatin1(data.left(32).toHex(' ')));
            }

            // Route Audio Frames strictly by frameType (0x08 / 0x03) before stream heuristics
            if (isAudioPacket) {
                QByteArray audioPayload = frame.payload;
                // Handle unexpected 2-byte zero chunk prefix if present on small audio frames
                if (audioPayload.size() >= 4
                    && static_cast<quint8>(audioPayload.at(0)) == 0x00
                    && static_cast<quint8>(audioPayload.at(1)) == 0x00
                    && isValidFlvAudioPayload(audioPayload.mid(2))) {
                    audioPayload = audioPayload.mid(2);
                }
                if (isValidFlvAudioPayload(audioPayload)) {
                    if (audioPayload.size() >= 2
                        && (static_cast<quint8>(audioPayload.at(0)) & 0xF0U) == 0xA0U
                        && static_cast<quint8>(audioPayload.at(1)) == 0x00U) {
                        it->audioInitPayload = audioPayload;
                    }
                    if (m_recorder && m_recordingState == RecordingActive) {
                        m_recorder->pushAudioTag(frame.nsId, frame.timestampMs, audioPayload, it->audioInitPayload);
                    }
                    if (it->muxer) {
                        it->muxer->pushMediaTag(0x08, frame.timestampMs, audioPayload);
                        if (!it->hasAudioMedia || !it->hasMedia) {
                            it->hasAudioMedia = true;
                            it->hasMedia = true;
                            rebuildMediaUrls();
                        }
                    }
                }
            } else if (isVideoPacket) {
                // Video/Screenshare/Webcam frames with fragmentVideoPacket chunk reassembly
                constexpr qsizetype kMaxReassembledVideoBytes = 4 * 1024 * 1024;
                QByteArray reassembled;
                QByteArray &chunkBuf = m_videoChunkBuffers[frame.nsId];

                if (frame.payload.size() >= 2) {
                    const quint16 remainingChunks =
                        (static_cast<quint16>(static_cast<quint8>(frame.payload.at(0))) << 8)
                        | static_cast<quint16>(static_cast<quint8>(frame.payload.at(1)));

                    if (chunkBuf.isEmpty()
                        && remainingChunks > 1000
                        && (isValidFlvVideoPayload(frame.payload)
                            || frame.payload.left(16).contains(QByteArrayLiteral("F0V0V")))) {
                        // Unfragmented FLV video tag (or unfragmented F0V0V) directly
                        reassembled = frame.payload;
                    } else if (remainingChunks <= 10000) {
                        chunkBuf.append(frame.payload.constData() + 2, frame.payload.size() - 2);
                        if (chunkBuf.size() > kMaxReassembledVideoBytes) {
                            chunkBuf.clear();
                        } else if (remainingChunks == 0) {
                            reassembled = std::move(chunkBuf);
                            chunkBuf.clear();
                        }
                    } else {
                        chunkBuf.clear();
                    }
                }

                if (!reassembled.isEmpty()) {
                    const bool isScreenshare = (it->kind == QLatin1String("screenshare"));
                    if (isValidFlvVideoPayload(reassembled)) {
                        if (isVideoStream) {
                            if (isScreenshare && !m_unsupportedVideoNotice.isEmpty()) {
                                m_unsupportedVideoNotice.clear();
                                emit liveMediaUrlsChanged();
                            } else if (!isScreenshare && !m_unsupportedWebcamNotice.isEmpty()) {
                                m_unsupportedWebcamNotice.clear();
                                emit liveMediaUrlsChanged();
                            }
                            if (isScreenshare) {
                                if (reassembled.size() >= 2
                                    && (static_cast<quint8>(reassembled.at(0)) & 0x0FU) == 0x07U
                                    && static_cast<quint8>(reassembled.at(1)) == 0x00U) {
                                    it->videoInitPayload = reassembled;
                                } else if ((static_cast<quint8>(reassembled.at(0)) & 0xF0U) == 0x10U) {
                                    it->lastVideoKeyframePayload = reassembled;
                                }
                                if (m_recorder && m_recordingState == RecordingActive) {
                                    m_recorder->pushVideoTag(frame.nsId,
                                                             frame.timestampMs,
                                                             reassembled,
                                                             it->videoInitPayload,
                                                             it->lastVideoKeyframePayload);
                                }
                            }
                            if (it->muxer) {
                                it->muxer->pushMediaTag(0x09, frame.timestampMs, reassembled);
                                it->lastVideoPacketMs = QDateTime::currentMSecsSinceEpoch();
                                if (!it->hasVideoMedia || !it->hasMedia) {
                                    it->hasVideoMedia = true;
                                    it->hasMedia = true;
                                    rebuildMediaUrls();
                                }
                            }
                        } else {
                            // Webcam video multiplexed onto a cameraVoip_* stream
                            if (!m_unsupportedWebcamNotice.isEmpty()) {
                                m_unsupportedWebcamNotice.clear();
                                emit liveMediaUrlsChanged();
                            }
                            if (!it->videoMuxer) {
                                auto *vm = new LibreConnect::LiveFlvMuxer(
                                    it->streamName + QStringLiteral("#video"), false, true, this);
                                if (vm->start()) {
                                    it->videoMuxer = vm;
                                } else {
                                    delete vm;
                                }
                            }
                            if (it->videoMuxer) {
                                it->videoMuxer->pushMediaTag(0x09, frame.timestampMs, reassembled);
                                it->lastVideoPacketMs = QDateTime::currentMSecsSinceEpoch();
                                if (!it->hasVideoMedia) {
                                    it->hasVideoMedia = true;
                                    it->hasMedia = true;
                                    rebuildStreamsVariant();
                                    rebuildMediaUrls();
                                }
                            }
                        }
                    } else {
                        if (isLiveDebugEnabled() && m_debugReassembledVideoCount < 3) {
                            ++m_debugReassembledVideoCount;
                            qInfo().noquote() << QStringLiteral("[LiveDebug ReassembledVideo #%1] nsId=%2 stream=%3 totalSize=%4 hex=%5")
                                                     .arg(m_debugReassembledVideoCount)
                                                     .arg(frame.nsId, it->streamName)
                                                     .arg(reassembled.size())
                                                     .arg(QString::fromLatin1(reassembled.left(32).toHex(' ')));
                        }
                        const bool isF0V0V = reassembled.left(16).contains(QByteArrayLiteral("F0V0V"));
                        if (isScreenshare) {
                            const QString notice = isF0V0V
                                ? tr("این کلاس از فرمت اختصاصی اشتراک صفحه (F0V0V) استفاده می‌کند که در پخش‌کنندهٔ نیتیو پشتیبانی نمی‌شود — برای دیدن تصویر، «بازگشت به نمای وب» را بزنید.")
                                : tr("فرمت اشتراک صفحه در این کلاس توسط پخش‌کنندهٔ FLV قابل رمزگشایی نیست — برای دیدن تصویر، «بازگشت به نمای وب» را بزنید.");
                            if (m_unsupportedVideoNotice != notice) {
                                m_unsupportedVideoNotice = notice;
                                emit liveMediaUrlsChanged();
                            }
                        } else {
                            const QString webcamNotice = isF0V0V
                                ? tr("ویدیوی وب‌کم از فرمت اختصاصی F0V0V استفاده می‌کند که در پخش‌کنندهٔ نیتیو پشتیبانی نمی‌شود.")
                                : tr("فرمت ویدیوی وب‌کم در پخش‌کنندهٔ نیتیو قابل رمزگشایی نیست.");
                            if (m_unsupportedWebcamNotice != webcamNotice) {
                                m_unsupportedWebcamNotice = webcamNotice;
                                emit liveMediaUrlsChanged();
                            }
                        }
                    }
                }
            } else if (frame.frameType == 0x12) {
                if (it->muxer && !frame.payload.isEmpty()) {
                    it->muxer->pushMediaTag(0x12, frame.timestampMs, frame.payload);
                }
            } else if (isLiveDebugEnabled() && m_debugUnknownBinaryCount < kMaxDebugUnknownBinaryLogs) {
                ++m_debugUnknownBinaryCount;
                qInfo().noquote() << QStringLiteral("[LiveDebug Binary #%1] nsId=%2 stream=%3 frameType=0x%4 size=%5 hex=%6")
                                         .arg(m_debugUnknownBinaryCount)
                                         .arg(frame.nsId, it->streamName)
                                         .arg(frame.frameType, 2, 16, QLatin1Char('0'))
                                         .arg(frame.payload.size())
                                         .arg(QString::fromLatin1(frame.payload.left(24).toHex(' ')));
            }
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
    QList<QVariantMap> rows;
    rows.reserve(m_attendeeMap.size());
    for (auto it = m_attendeeMap.cbegin(); it != m_attendeeMap.cend(); ++it) {
        QVariantMap clean;
        clean.insert(QStringLiteral("id"), it.value().value(QStringLiteral("id")));
        clean.insert(QStringLiteral("name"), it.value().value(QStringLiteral("name")));
        clean.insert(QStringLiteral("role"), it.value().value(QStringLiteral("role")));
        rows.append(clean);
    }
    std::sort(rows.begin(), rows.end(), [](const QVariantMap &a, const QVariantMap &b) {
        const int ra = roleSortRank(a.value(QStringLiteral("role")).toString());
        const int rb = roleSortRank(b.value(QStringLiteral("role")).toString());
        if (ra != rb) {
            return ra < rb;
        }
        return QString::localeAwareCompare(
                   a.value(QStringLiteral("name")).toString(),
                   b.value(QStringLiteral("name")).toString()) < 0;
    });

    QVariantList list;
    list.reserve(rows.size());
    for (const QVariantMap &row : rows) {
        list.append(row);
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
        const QString effectiveKind = (it->kind == QLatin1String("audio") && it->hasVideoMedia)
            ? QStringLiteral("cameraVoip")
            : it->kind;
        row.insert(QStringLiteral("nsId"), it->nsId);
        row.insert(QStringLiteral("streamName"), it->streamName);
        row.insert(QStringLiteral("kind"), effectiveKind);
        row.insert(QStringLiteral("packets"), it->packets);
        row.insert(QStringLiteral("bytes"), it->bytes);
        row.insert(QStringLiteral("streamUrl"), it->muxer ? it->muxer->streamUrl() : QString());
        row.insert(QStringLiteral("videoUrl"), it->videoMuxer ? it->videoMuxer->streamUrl() : QString());
        row.insert(QStringLiteral("speakerName"), resolveSpeakerName(*it));
        list.append(row);
    }
    m_activeStreams = list;
    emit streamsChanged();
}

void LiveRoomClient::rebuildMediaUrls()
{
    struct WebcamCandidate {
        int roleRank = 2;
        QString nsId;
        QString streamName;
        QString speakerName;
        QString url;
    };

    QString nextVideoUrl;
    QStringList nextAudioUrls;
    QList<WebcamCandidate> webcamCandidates;

    QStringList sortedNsIds = m_streamsByNsId.keys();
    std::sort(sortedNsIds.begin(), sortedNsIds.end());

    for (const QString &nsId : sortedNsIds) {
        const StreamStats &st = m_streamsByNsId.value(nsId);
        if (st.kind == QLatin1String("screenshare")) {
            if (st.hasMedia && st.muxer && st.muxer->isListening()) {
                const QString url = st.muxer->streamUrl();
                if (!url.isEmpty() && nextVideoUrl.isEmpty()) {
                    nextVideoUrl = url;
                }
            }
        } else if (st.kind == QLatin1String("video")) {
            if (st.hasMedia && st.muxer && st.muxer->isListening()) {
                const QString url = st.muxer->streamUrl();
                if (!url.isEmpty()) {
                    WebcamCandidate cand;
                    cand.roleRank = roleSortRank(resolveSpeakerRole(st));
                    cand.nsId = st.nsId;
                    cand.streamName = st.streamName;
                    cand.speakerName = resolveSpeakerName(st);
                    cand.url = url;
                    webcamCandidates.append(cand);
                }
            }
        } else if (st.kind == QLatin1String("audio")) {
            if (st.hasAudioMedia && st.muxer && st.muxer->isListening()) {
                const QString url = st.muxer->streamUrl();
                if (!url.isEmpty()) {
                    nextAudioUrls.append(url);
                }
            }
            if (st.hasVideoMedia && st.videoMuxer && st.videoMuxer->isListening()) {
                const QString vurl = st.videoMuxer->streamUrl();
                if (!vurl.isEmpty()) {
                    WebcamCandidate cand;
                    cand.roleRank = roleSortRank(resolveSpeakerRole(st));
                    cand.nsId = st.nsId;
                    cand.streamName = st.streamName;
                    cand.speakerName = resolveSpeakerName(st);
                    cand.url = vurl;
                    webcamCandidates.append(cand);
                }
            }
        }
    }

    std::stable_sort(webcamCandidates.begin(), webcamCandidates.end(),
                     [](const WebcamCandidate &a, const WebcamCandidate &b) {
                         if (a.roleRank != b.roleRank) {
                             return a.roleRank < b.roleRank;
                         }
                         return a.nsId < b.nsId;
                     });

    QVariantList nextWebcamStreams;
    nextWebcamStreams.reserve(webcamCandidates.size());
    for (const WebcamCandidate &cand : webcamCandidates) {
        QVariantMap item;
        item.insert(QStringLiteral("nsId"), cand.nsId);
        item.insert(QStringLiteral("streamName"), cand.streamName);
        item.insert(QStringLiteral("speakerName"), cand.speakerName);
        item.insert(QStringLiteral("url"), cand.url);
        nextWebcamStreams.append(item);
    }
    const QString nextWebcamUrl = webcamCandidates.isEmpty() ? QString() : webcamCandidates.constFirst().url;

    if (nextVideoUrl != m_liveVideoUrl
        || nextAudioUrls != m_liveAudioUrls
        || nextWebcamUrl != m_liveWebcamUrl
        || nextWebcamStreams != m_liveWebcamStreams) {
        m_liveVideoUrl = nextVideoUrl;
        m_liveAudioUrls = nextAudioUrls;
        m_liveWebcamUrl = nextWebcamUrl;
        m_liveWebcamStreams = nextWebcamStreams;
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
    QList<QByteArray> chunks;
    if (flvVideoPayload.isEmpty()) {
        return chunks;
    }
    // Isolated 1-line toggle if server expects raw unchunked 0x04 video tags:
    constexpr bool kWrapWithChunkHeader = true;
    if (!kWrapWithChunkHeader || maxChunkPayloadBytes <= 0) {
        chunks.append(flvVideoPayload);
        return chunks;
    }

    const qsizetype totalSize = flvVideoPayload.size();
    const qsizetype chunkCount = (totalSize + maxChunkPayloadBytes - 1) / maxChunkPayloadBytes;
    chunks.reserve(chunkCount);
    for (qsizetype i = 0; i < chunkCount; ++i) {
        const quint16 remaining = static_cast<quint16>(
            std::clamp<qsizetype>(chunkCount - 1 - i, 0, 0xFFFF));
        const qsizetype offset = i * maxChunkPayloadBytes;
        const qsizetype sliceLen = qMin(maxChunkPayloadBytes, totalSize - offset);
        QByteArray pkt;
        pkt.reserve(2 + sliceLen);
        pkt.append(static_cast<char>((remaining >> 8) & 0xFFU));
        pkt.append(static_cast<char>(remaining & 0xFFU));
        pkt.append(flvVideoPayload.constData() + offset, sliceLen);
        chunks.append(std::move(pkt));
    }
    return chunks;
}

void LiveRoomClient::updatePublishRightsFromUserObj(const QJsonObject &userObj,
                                                   const QString &slotKey,
                                                   const QString &soName)
{
    Q_UNUSED(slotKey);
    Q_UNUSED(soName);
    std::optional<bool> audioFlag;
    std::optional<bool> videoFlag;
    extractRightsFlags(userObj, audioFlag, videoFlag, false, true);
    if (audioFlag.has_value()) {
        m_hasUserAudioOverride = true;
        m_userAudioAllowed = *audioFlag;
    }
    if (videoFlag.has_value()) {
        m_hasUserVideoOverride = true;
        m_userVideoAllowed = *videoFlag;
    }
    recomputePublishRights();
}

void LiveRoomClient::updatePublishRightsFromRoomOrStage(const QJsonObject &obj, const QString &soName)
{
    const bool isStage = soName.contains(QLatin1String("FtStage"), Qt::CaseInsensitive)
        || soName.contains(QLatin1String("Video"), Qt::CaseInsensitive);
    std::optional<bool> audioFlag;
    std::optional<bool> videoFlag;
    extractRightsFlags(obj, audioFlag, videoFlag, true, false);

    if (audioFlag.has_value() && !isStage) {
        m_roomAllowsAudio = *audioFlag;
        if (!*audioFlag && m_hasUserAudioOverride && m_userAudioAllowed) {
            // Room-wide revocation clears prior implicit/room grant only if not explicitly overridden?
            // Keep explicit per-user override if granted, unless roomInfo explicitly disables all.
        }
    }
    if (videoFlag.has_value()) {
        m_roomAllowsVideo = *videoFlag;
    }
    recomputePublishRights();
}

void LiveRoomClient::recomputePublishRights()
{
    const bool privilegedRole = (m_userRole == QLatin1String("host") || m_userRole == QLatin1String("presenter"));
    const bool nextAudio = privilegedRole
        || (m_hasUserAudioOverride ? m_userAudioAllowed : m_roomAllowsAudio);
    const bool nextVideo = privilegedRole
        || (m_hasUserVideoOverride ? m_userVideoAllowed : m_roomAllowsVideo);

    const bool changed = (nextAudio != m_canPublishAudio) || (nextVideo != m_canPublishVideo);
    m_canPublishAudio = nextAudio;
    m_canPublishVideo = nextVideo;

    if (changed) {
        emit publishRightsChanged();
    }

    if (!m_canPublishAudio && (m_wantPublishAudio || m_publishingAudio)) {
        setPublishAudioEnabled(false);
    }
    if (!m_canPublishVideo && (m_wantPublishVideo || m_publishingVideo)) {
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
    const QString uidPart = m_userId.isEmpty() ? QStringLiteral("0") : m_userId;
    m_publishStreamName = QStringLiteral("public/v1/cameraVoip_%1").arg(uidPart);
    m_publishStreamState = PublishStreamState::Creating;
    emit publishStateChanged();

    sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
              {QStringLiteral("method"), QStringLiteral("createNetStream")},
              {QStringLiteral("nsId"), m_publishNsId},
              {QStringLiteral("mediaAvailable"), true},
              {QStringLiteral("streamName"), m_publishStreamName}});
}

void LiveRoomClient::sendPublishOnStream(const QString &nsId, const QString &streamName)
{
    sendJson({{QStringLiteral("type"), QStringLiteral("NSFunc")},
              {QStringLiteral("method"), QStringLiteral("publish")},
              {QStringLiteral("nsId"), nsId},
              {QStringLiteral("streamName"), streamName},
              {QStringLiteral("publishType"), QStringLiteral("live")},
              {QStringLiteral("mediaAvailable"), true}});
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
        sendJson({{QStringLiteral("type"), QStringLiteral("NSFunc")},
                  {QStringLiteral("method"), QStringLiteral("closeStream")},
                  {QStringLiteral("nsId"), oldNsId}});
        sendJson({{QStringLiteral("type"), QStringLiteral("NCFunc")},
                  {QStringLiteral("method"), QStringLiteral("deleteStream")},
                  {QStringLiteral("nsId"), oldNsId}});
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
        if (!m_canPublishAudio) {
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
        if (!m_canPublishVideo) {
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

    const bool isAvcSeqHeader = payload.size() >= 2
        && (static_cast<quint8>(payload.at(0)) & 0x0FU) == 0x07U
        && static_cast<quint8>(payload.at(1)) == 0x00U;
    const bool isKeyframe = ((static_cast<quint8>(payload.at(0)) >> 4) & 0x0FU) == 0x01U;

    constexpr qint64 kMaxOutboundWsBacklogBytes = 524288;
    if (currentSocketBytesToWrite() > kMaxOutboundWsBacklogBytes && !isAvcSeqHeader && !isKeyframe) {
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
