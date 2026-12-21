#include "LiveRoomState.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QTime>

#include <algorithm>
#include <optional>

namespace LibreConnect {

void LiveRoomState::reset()
{
    m_userId.clear();
    m_userName.clear();
    m_userRole.clear();

    m_attendeeMap.clear();
    m_liveChatMessages.clear();
    m_seenChatKeys.clear();
    m_pendingLocalChatTexts.clear();

    m_activeChatPodId.clear();
    m_activeChatSoName.clear();
    m_subscribedSoNames.clear();
    m_subscribedChatPods.clear();
    m_chatHistoryResponders.clear();

    m_canPublishAudio = false;
    m_canPublishVideo = false;
    m_roomAllowsAudio = false;
    m_roomAllowsVideo = false;
    m_hasUserAudioOverride = false;
    m_userAudioAllowed = false;
    m_hasUserVideoOverride = false;
    m_userVideoAllowed = false;
}

void LiveRoomState::setUserIdentity(const QString &userId, const QString &userName, const QString &userRole)
{
    m_userId = userId;
    m_userName = userName;
    m_userRole = LiveProtocolCodec::normalizeRole(userRole);
}

bool LiveRoomState::setUserRole(const QString &rawRole)
{
    if (rawRole.isEmpty()) {
        return false;
    }
    const QString normRole = LiveProtocolCodec::normalizeRole(rawRole);
    if (normRole == m_userRole) {
        return false;
    }
    m_userRole = normRole;
    return true;
}

QString LiveRoomState::attendeeNameById(const QString &id) const
{
    if (id.isEmpty() || !m_attendeeMap.contains(id)) {
        return {};
    }
    return m_attendeeMap.value(id).value(QStringLiteral("name")).toString().trimmed();
}

QString LiveRoomState::attendeeRoleById(const QString &id) const
{
    if (id.isEmpty() || !m_attendeeMap.contains(id)) {
        return {};
    }
    return m_attendeeMap.value(id).value(QStringLiteral("role")).toString();
}

QString LiveRoomState::attendeeRoleByName(const QString &name) const
{
    if (name.isEmpty()) {
        return {};
    }
    for (auto it = m_attendeeMap.cbegin(); it != m_attendeeMap.cend(); ++it) {
        if (it.value().value(QStringLiteral("name")).toString() == name) {
            return it.value().value(QStringLiteral("role")).toString();
        }
    }
    return {};
}

bool LiveRoomState::clearAttendeesBySourceSo(const QString &soName)
{
    bool updated = false;
    for (auto it = m_attendeeMap.begin(); it != m_attendeeMap.end(); ) {
        if (it.value().value(QStringLiteral("_sourceSo")).toString() == soName) {
            it = m_attendeeMap.erase(it);
            updated = true;
        } else {
            ++it;
        }
    }
    return updated;
}

bool LiveRoomState::removeAttendee(const QString &key, const QString &soName)
{
    if (key.isEmpty()) {
        return false;
    }
    m_attendeeMap.remove(key);
    for (auto it = m_attendeeMap.begin(); it != m_attendeeMap.end(); ) {
        if (it.value().value(QStringLiteral("_rawKey")).toString() == key
            && it.value().value(QStringLiteral("_sourceSo")).toString() == soName) {
            it = m_attendeeMap.erase(it);
        } else {
            ++it;
        }
    }
    return true;
}

LiveRoomState::AttendeeUpsertResult LiveRoomState::upsertAttendee(const QJsonObject &userObj,
                                                                   const QString &key,
                                                                   const QString &soName)
{
    AttendeeUpsertResult res;
    if (userObj.isEmpty()) {
        return res;
    }
    const QString displayName = LiveProtocolCodec::firstNonEmptyString(
        userObj,
        {QStringLiteral("fullName"), QStringLiteral("name"),
         QStringLiteral("displayName"), QStringLiteral("userName"),
         QStringLiteral("login")});
    if (displayName.isEmpty()) {
        return res;
    }

    QString canonicalId = LiveProtocolCodec::firstNonEmptyString(
        userObj,
        {QStringLiteral("userID"), QStringLiteral("id")});
    if (canonicalId.isEmpty()) {
        canonicalId = key;
    }
    if (canonicalId.isEmpty()) {
        canonicalId = displayName;
    }

    const QString rawRole = LiveProtocolCodec::firstNonEmptyString(
        userObj,
        {QStringLiteral("role"), QStringLiteral("type"), QStringLiteral("userRole")});
    const QString normRole = LiveProtocolCodec::normalizeRole(rawRole);

    QVariantMap row;
    row.insert(QStringLiteral("id"), canonicalId);
    row.insert(QStringLiteral("name"), displayName);
    row.insert(QStringLiteral("role"), normRole);
    row.insert(QStringLiteral("_rawKey"), key);
    row.insert(QStringLiteral("_sourceSo"), soName);
    m_attendeeMap.insert(canonicalId, row);
    res.attendeeUpdated = true;

    const bool isSelf = (!m_userId.isEmpty() && (canonicalId == m_userId || key == m_userId))
        || (!m_userName.isEmpty() && displayName == m_userName);
    res.isSelf = isSelf;
    if (isSelf && !rawRole.isEmpty() && normRole != m_userRole) {
        m_userRole = normRole;
        res.selfRoleChanged = true;
    }
    return res;
}

QVariantList LiveRoomState::attendeesVariant() const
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
        const int ra = LiveProtocolCodec::roleSortRank(a.value(QStringLiteral("role")).toString());
        const int rb = LiveProtocolCodec::roleSortRank(b.value(QStringLiteral("role")).toString());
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
    return list;
}

void LiveRoomState::recordPendingLocalChat(const QString &cleanText)
{
    if (!cleanText.isEmpty()) {
        m_pendingLocalChatTexts.append(cleanText);
    }
}

LiveRoomState::ChatAppendResult LiveRoomState::appendChatMessage(const QString &sender,
                                                                 const QString &fallbackSender,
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
    ChatAppendResult res;
    const QString cleanText = LiveProtocolCodec::cleanChatText(text);
    if (cleanText.isEmpty()) {
        return res;
    }
    if (!dedupKey.isEmpty()) {
        if (m_seenChatKeys.contains(dedupKey)) {
            return res;
        }
        m_seenChatKeys.insert(dedupKey);
    }
    if (fromServerEcho) {
        const qsizetype pendingIdx = m_pendingLocalChatTexts.indexOf(cleanText);
        if (pendingIdx >= 0 && (m_userName.isEmpty() || sender == m_userName)) {
            m_pendingLocalChatTexts.removeAt(pendingIdx);
            return res;
        }
    }

    const QString effectiveSender = sender.isEmpty() ? fallbackSender : sender;
    const QString timeStr = (hasWhen && whenMs > 0)
        ? QDateTime::fromMSecsSinceEpoch(whenMs).toLocalTime().toString(QStringLiteral("HH:mm"))
        : QTime::currentTime().toString(QStringLiteral("HH:mm"));

    QVariantMap msg;
    msg.insert(QStringLiteral("sender"), effectiveSender);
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

    res.appended = true;
    res.effectiveSender = effectiveSender;
    res.cleanText = cleanText;
    return res;
}

bool LiveRoomState::markSoSubscribed(const QString &soName)
{
    const QString clean = soName.trimmed();
    if (clean.isEmpty() || m_subscribedSoNames.contains(clean)) {
        return false;
    }
    m_subscribedSoNames.insert(clean);
    return true;
}

bool LiveRoomState::markChatPodSubscribed(const QString &podId, const QString &msgSoName)
{
    const QString cleanPodId = podId.trimmed();
    if (cleanPodId.isEmpty()) {
        return false;
    }
    const QString resolvedMsgSo = msgSoName.trimmed().isEmpty()
        ? QStringLiteral("public/all/%1_message").arg(cleanPodId)
        : msgSoName.trimmed();
    if (m_activeChatPodId.isEmpty()) {
        m_activeChatPodId = cleanPodId;
        m_activeChatSoName = resolvedMsgSo;
    }
    if (m_subscribedChatPods.contains(cleanPodId)) {
        return false;
    }
    m_subscribedChatPods.insert(cleanPodId);
    return true;
}

void LiveRoomState::trackChatHistoryResponder(int responderId)
{
    m_chatHistoryResponders.insert(responderId);
}

bool LiveRoomState::takeChatHistoryResponder(int responderId)
{
    return responderId >= 0 && m_chatHistoryResponders.remove(responderId);
}

void LiveRoomState::discoverPodsRecursive(const QString &key,
                                          const QJsonValue &val,
                                          bool debugLog,
                                          PodDiscoveryResult &out)
{
    if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (const QJsonValue &entry : arr) {
            discoverPodsRecursive(key, entry, debugLog, out);
        }
        return;
    }
    if (!val.isObject()) {
        return;
    }

    const QJsonObject obj = val.toObject();
    const QString podType = LiveProtocolCodec::firstNonEmptyString(
        obj,
        {QStringLiteral("type"), QStringLiteral("podType"), QStringLiteral("className"), QStringLiteral("component")});
    const QString podId = LiveProtocolCodec::firstNonEmptyString(
        obj,
        {QStringLiteral("podID"), QStringLiteral("podId"), QStringLiteral("id")});
    const QString effectiveId = !podId.isEmpty() ? podId : key;
    const QString explicitMsgSo = LiveProtocolCodec::firstNonEmptyString(
        obj,
        {QStringLiteral("messageSoName"), QStringLiteral("soName"),
         QStringLiteral("sharedObjectName"), QStringLiteral("messageSO"),
         QStringLiteral("stageSoName")});

    if (debugLog && !podType.isEmpty()) {
        qInfo().noquote() << QStringLiteral("[LiveDebug Pod] key=%1 id=%2 type=%3 name=%4")
                                 .arg(key, effectiveId, podType, obj.value(QStringLiteral("name")).toString());
    }

    const bool isChatPodType = podType.compare(QLatin1String("FtChat"), Qt::CaseInsensitive) == 0
        || podType.contains(QLatin1String("Chat"), Qt::CaseInsensitive)
        || (effectiveId.contains(QLatin1String("chat"), Qt::CaseInsensitive)
            && !effectiveId.contains(QLatin1String("chatPreferences"), Qt::CaseInsensitive)
            && !obj.contains(QStringLiteral("pods")));

    if (isChatPodType && !effectiveId.isEmpty()) {
        out.chatPods.append(DiscoveredChatPod{effectiveId, explicitMsgSo});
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
        out.stageSharedObjects.append(stageSo);
        out.stageRightObjects.append(obj);
    }

    const QStringList nestedKeys = {
        QStringLiteral("pods"),
        QStringLiteral("podList"),
        QStringLiteral("objects")
    };
    for (const QString &nestedKey : nestedKeys) {
        if (!obj.contains(nestedKey)) {
            continue;
        }
        const QJsonValue nested = obj.value(nestedKey);
        if (nested.isObject()) {
            const QJsonObject nestedObj = nested.toObject();
            for (auto it = nestedObj.constBegin(); it != nestedObj.constEnd(); ++it) {
                discoverPodsRecursive(it.key(), it.value(), debugLog, out);
            }
        } else if (nested.isArray()) {
            discoverPodsRecursive(QString(), nested, debugLog, out);
        }
    }
}

LiveRoomState::PodDiscoveryResult LiveRoomState::discoverPodsFromValue(const QString &key,
                                                                       const QJsonValue &val,
                                                                       bool debugLog)
{
    PodDiscoveryResult out;
    discoverPodsRecursive(key, val, debugLog, out);
    return out;
}

void LiveRoomState::applyLoginRights(const QJsonObject &loginArg0)
{
    std::optional<bool> initAudio = std::nullopt;
    std::optional<bool> initVideo = std::nullopt;
    LiveProtocolCodec::extractRightsFlags(loginArg0, initAudio, initVideo, false, true);
    if (initAudio.has_value() && *initAudio) {
        m_hasUserAudioOverride = true;
        m_userAudioAllowed = true;
    }
    if (initVideo.has_value() && *initVideo) {
        m_hasUserVideoOverride = true;
        m_userVideoAllowed = true;
    }
}

LiveRoomState::RightsUpdateResult LiveRoomState::updatePublishRightsFromUserObj(const QJsonObject &userObj)
{
    std::optional<bool> audioFlag = std::nullopt;
    std::optional<bool> videoFlag = std::nullopt;
    LiveProtocolCodec::extractRightsFlags(userObj, audioFlag, videoFlag, false, true);
    if (audioFlag.has_value()) {
        m_hasUserAudioOverride = true;
        m_userAudioAllowed = *audioFlag;
    }
    if (videoFlag.has_value()) {
        m_hasUserVideoOverride = true;
        m_userVideoAllowed = *videoFlag;
    }
    return recomputePublishRights();
}

LiveRoomState::RightsUpdateResult LiveRoomState::updatePublishRightsFromRoomOrStage(const QJsonObject &obj,
                                                                                    bool isStage)
{
    std::optional<bool> audioFlag = std::nullopt;
    std::optional<bool> videoFlag = std::nullopt;
    LiveProtocolCodec::extractRightsFlags(obj, audioFlag, videoFlag, true, false);

    if (audioFlag.has_value() && !isStage) {
        m_roomAllowsAudio = *audioFlag;
    }
    if (videoFlag.has_value()) {
        m_roomAllowsVideo = *videoFlag;
    }
    return recomputePublishRights();
}

LiveRoomState::RightsUpdateResult LiveRoomState::recomputePublishRights()
{
    const bool privilegedRole = (m_userRole == QLatin1String("host") || m_userRole == QLatin1String("presenter"));
    const bool nextAudio = privilegedRole
        || (m_hasUserAudioOverride ? m_userAudioAllowed : m_roomAllowsAudio);
    const bool nextVideo = privilegedRole
        || (m_hasUserVideoOverride ? m_userVideoAllowed : m_roomAllowsVideo);

    const bool changed = (nextAudio != m_canPublishAudio) || (nextVideo != m_canPublishVideo);
    m_canPublishAudio = nextAudio;
    m_canPublishVideo = nextVideo;
    return RightsUpdateResult{changed, m_canPublishAudio, m_canPublishVideo};
}

} // namespace LibreConnect
