#include "LiveProtocolCodec.h"

#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>

namespace LibreConnect::LiveProtocolCodec {

namespace {

std::optional<ParsedChatMessage> parseSingleChatObject(const QJsonObject &rawMsgObj,
                                                       const QString &fallbackKey)
{
    const QJsonObject msgObj = unwrapArg0(rawMsgObj);

    const int typingStatus = msgObj.value(QStringLiteral("typingStatus")).toInt(-1);
    if (typingStatus == 6 || typingStatus == 7) {
        return std::nullopt;
    }

    const QString text = firstNonEmptyString(
        msgObj,
        {QStringLiteral("text"), QStringLiteral("msg"), QStringLiteral("message"),
         QStringLiteral("body"), QStringLiteral("htmlText"), QStringLiteral("plainText")});
    const QString cleaned = cleanChatText(text);
    if (cleaned.isEmpty()) {
        return std::nullopt;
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
        dedupKey = QStringLiteral("when:%1|%2|%3").arg(QString::number(whenMs), fromPid, cleaned);
    } else {
        const QString msgId = firstNonEmptyString(
            msgObj,
            {QStringLiteral("msgID"), QStringLiteral("id"), QStringLiteral("seq"),
             QStringLiteral("timeStamp"), QStringLiteral("timestamp"), QStringLiteral("time")});
        if (!msgId.isEmpty()) {
            dedupKey = msgId + QLatin1Char('|') + sender + QLatin1Char('|') + cleaned;
        } else if (!fallbackKey.isEmpty()) {
            dedupKey = fallbackKey + QLatin1Char('|') + sender + QLatin1Char('|') + cleaned;
        }
    }

    ParsedChatMessage out;
    out.sender = sender;
    out.text = text;
    out.cleanText = cleaned;
    out.dedupKey = dedupKey;
    out.whenMs = whenMs;
    out.hasWhen = hasWhen;
    out.fromPid = fromPid;
    out.toName = toName;
    out.color = color;
    out.msgType = msgType;
    return out;
}

void parseChatHistoryInto(const QJsonValue &historyVal,
                          const QString &keyPrefix,
                          QList<ParsedChatMessage> &out)
{
    struct HistoryEntry {
        QJsonObject obj;
        QString rawKey;
        qint64 numericKey = 0;
        bool hasNumericKey = false;
        qint64 whenMs = 0;
        bool hasWhen = false;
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
            if (auto msg = parseSingleChatObject(histObj, keyPrefix)) {
                out.append(std::move(*msg));
            }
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
        if (auto msg = parseSingleChatObject(entry.obj, itemKey)) {
            out.append(std::move(*msg));
        }
    }
}

void parseChatPayloadInto(const QJsonValue &val,
                          const QString &keyPrefix,
                          QList<ParsedChatMessage> &out)
{
    if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (int i = 0; i < arr.size(); ++i) {
            parseChatPayloadInto(arr.at(i),
                                 keyPrefix.isEmpty() ? QString() : QStringLiteral("%1#%2").arg(keyPrefix).arg(i),
                                 out);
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
            parseChatPayloadInto(a0, keyPrefix, out);
            return;
        }
    }
    if (obj.contains(QStringLiteral("history"))) {
        parseChatHistoryInto(obj.value(QStringLiteral("history")), keyPrefix, out);
        return;
    }
    if (obj.contains(QStringLiteral("messages"))) {
        parseChatHistoryInto(obj.value(QStringLiteral("messages")), keyPrefix, out);
        return;
    }

    if (obj.contains(QStringLiteral("text"))
        || obj.contains(QStringLiteral("msg"))
        || obj.contains(QStringLiteral("message"))
        || obj.contains(QStringLiteral("body"))) {
        if (auto msg = parseSingleChatObject(obj, keyPrefix)) {
            out.append(std::move(*msg));
        }
        return;
    }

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
        parseChatPayloadInto(obj.value(k),
                             keyPrefix.isEmpty() ? k : (keyPrefix + QLatin1Char(':') + k),
                             out);
    }
    for (const QString &k : otherKeys) {
        parseChatPayloadInto(obj.value(k),
                             keyPrefix.isEmpty() ? k : (keyPrefix + QLatin1Char(':') + k),
                             out);
    }
}

} // namespace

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
    return hasNameField && hasUserMeta
        && !obj.contains(QStringLiteral("podType"))
        && !obj.contains(QStringLiteral("text"));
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

QJsonObject unwrapArg0(QJsonObject obj, int maxDepth)
{
    for (int depth = 0; depth < maxDepth && obj.value(QStringLiteral("arg_0")).isObject(); ++depth) {
        obj = obj.value(QStringLiteral("arg_0")).toObject();
    }
    return obj;
}

QJsonValue unwrapArg0Value(QJsonValue val, int maxDepth)
{
    for (int depth = 0; depth < maxDepth && val.isObject(); ++depth) {
        const QJsonObject valObj = val.toObject();
        if (!valObj.contains(QStringLiteral("arg_0"))) {
            break;
        }
        val = valObj.value(QStringLiteral("arg_0"));
    }
    return val;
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
    QStringList audioKeys = {
        QStringLiteral("canPublishAudio"), QStringLiteral("audioRights"),
        QStringLiteral("hasAudioRights"), QStringLiteral("micRights"),
        QStringLiteral("allowAudio"), QStringLiteral("enableAudio"),
        QStringLiteral("canSpeak"),
        QStringLiteral("audioEnabled"), QStringLiteral("micEnabled")
    };
    QStringList videoKeys = {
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

    const QStringList nestedKeys = {QStringLiteral("rights"), QStringLiteral("permissions")};
    for (const QString &nestedKey : nestedKeys) {
        const QJsonValue nested = obj.value(nestedKey);
        if (nested.isObject()) {
            extractRightsFlags(nested.toObject(), audioOut, videoOut, includeRoomKeys, includeBareMediaKeys);
        }
    }
}

qint64 extractWhenMs(const QJsonObject &obj, bool *hasWhen)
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
        item.newValue = unwrapArg0Value(item.newValue);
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

QList<ParsedChatMessage> parseChatPayload(const QJsonValue &val, const QString &keyPrefix)
{
    QList<ParsedChatMessage> out;
    parseChatPayloadInto(val, keyPrefix, out);
    return out;
}

bool isValidFlvVideoPayload(const QByteArray &payload)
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

bool isValidFlvAudioPayload(const QByteArray &payload)
{
    if (payload.size() < 2) {
        return false;
    }
    const std::uint8_t b0 = static_cast<std::uint8_t>(payload.at(0));
    const std::uint8_t soundFormat = (b0 >> 4) & 0x0F;
    return soundFormat != 9 && soundFormat != 12 && soundFormat != 13;
}

bool isAvcSeqHeader(const QByteArray &payload)
{
    return payload.size() >= 2
        && (static_cast<quint8>(payload.at(0)) & 0x0FU) == 0x07U
        && static_cast<quint8>(payload.at(1)) == 0x00U;
}

bool isFlvVideoKeyframe(const QByteArray &payload)
{
    return !payload.isEmpty()
        && ((static_cast<quint8>(payload.at(0)) >> 4) & 0x0FU) == 0x01U;
}

bool isAacSeqHeader(const QByteArray &payload)
{
    return payload.size() >= 2
        && (static_cast<quint8>(payload.at(0)) & 0xF0U) == 0xA0U
        && static_cast<quint8>(payload.at(1)) == 0x00U;
}

QList<QByteArray> buildOutboundVideoPayloads(const QByteArray &flvVideoPayload,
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
        const qsizetype sliceLen = (std::min)(maxChunkPayloadBytes, totalSize - offset);
        QByteArray pkt;
        pkt.reserve(2 + sliceLen);
        pkt.append(static_cast<char>((remaining >> 8) & 0xFFU));
        pkt.append(static_cast<char>(remaining & 0xFFU));
        pkt.append(flvVideoPayload.constData() + offset, sliceLen);
        chunks.append(std::move(pkt));
    }
    return chunks;
}

QList<QJsonObject> makeHandshakeCommands()
{
    return {
        QJsonObject{{QStringLiteral("type"), QStringLiteral("WSFunc")},
                    {QStringLiteral("method"), QStringLiteral("startHeartbeat")},
                    {QStringLiteral("value"), true}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("WSFunc")},
                    {QStringLiteral("method"), QStringLiteral("fragmentVideoPacket")},
                    {QStringLiteral("value"), true}},
        // Request standard per-stream FLV audio (Nellymoser/Speex/AAC) rather than premixed browser audio
        QJsonObject{{QStringLiteral("type"), QStringLiteral("WSFunc")},
                    {QStringLiteral("method"), QStringLiteral("WantPremixedAudio")},
                    {QStringLiteral("value"), false}}
    };
}

QJsonObject makeConnectCommand(const QString &rtmpUrl,
                               const QString &ticket,
                               const QString &swfUrl)
{
    QJsonObject connectParams;
    connectParams.insert(QStringLiteral("ticket"), ticket);
    connectParams.insert(QStringLiteral("reconnection"), false);
    connectParams.insert(QStringLiteral("swfUrl"), swfUrl);
    connectParams.insert(QStringLiteral("Recording"), false);

    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("connect")},
        {QStringLiteral("url"), rtmpUrl},
        {QStringLiteral("params"), connectParams}
    };
}

QJsonObject makeSubscribeSoCommand(const QString &soName, bool persistence)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("createAndConnectSharedObject")},
        {QStringLiteral("soName"), soName},
        {QStringLiteral("persistence"), persistence}
    };
}

QJsonObject makeGetChatHistoryCommand(const QString &podId, int responderId)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("call")},
        {QStringLiteral("method-name"), QStringLiteral("clientToServerCall")},
        {QStringLiteral("params"), QJsonArray{podId, QStringLiteral("getHistory"), QJsonArray{}}},
        {QStringLiteral("responderId"), responderId}
    };
}

QJsonObject makeSendChatCommand(const QString &activeChatPodId,
                                const QString &text,
                                const QString &userName,
                                int responderId)
{
    if (!activeChatPodId.isEmpty()) {
        const QJsonArray chatArgs{0, text, -1, QStringLiteral("Default"), -1};
        return QJsonObject{
            {QStringLiteral("type"), QStringLiteral("NCFunc")},
            {QStringLiteral("method"), QStringLiteral("call")},
            {QStringLiteral("method-name"), QStringLiteral("clientToServerCall")},
            {QStringLiteral("params"), QJsonArray{activeChatPodId, QStringLiteral("sendMessage"), chatArgs}},
            {QStringLiteral("responderId"), responderId}
        };
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("msg"), text);
    payload.insert(QStringLiteral("userName"), userName);
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("call")},
        {QStringLiteral("method-name"), QStringLiteral("sendChatMessage")},
        {QStringLiteral("params"), QJsonArray{payload}},
        {QStringLiteral("responderId"), responderId}
    };
}

QJsonObject makeRaiseHandCommand(const QString &userId,
                                 bool handRaised,
                                 const QString &userName,
                                 int responderId)
{
    const QJsonArray reqArgs{userId.toLongLong(), handRaised, userName};
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("call")},
        {QStringLiteral("method-name"), QStringLiteral("userMgrCall")},
        {QStringLiteral("params"), QJsonArray{QStringLiteral("raiseHandQueueRequest"), reqArgs}},
        {QStringLiteral("responderId"), responderId}
    };
}

QJsonObject makeCreateNetStreamCommand(const QString &nsId, const QString &streamName)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("createNetStream")},
        {QStringLiteral("nsId"), nsId},
        {QStringLiteral("mediaAvailable"), true},
        {QStringLiteral("streamName"), streamName}
    };
}

QJsonObject makePlayCommand(const QString &nsId, const QString &streamName)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NSFunc")},
        {QStringLiteral("method"), QStringLiteral("play")},
        {QStringLiteral("nsId"), nsId},
        {QStringLiteral("streamName"), streamName},
        {QStringLiteral("start"), -2},
        {QStringLiteral("length"), -1},
        {QStringLiteral("reset"), 1},
        {QStringLiteral("mediaAvailable"), true}
    };
}

QJsonObject makePublishCommand(const QString &nsId, const QString &streamName)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NSFunc")},
        {QStringLiteral("method"), QStringLiteral("publish")},
        {QStringLiteral("nsId"), nsId},
        {QStringLiteral("streamName"), streamName},
        {QStringLiteral("publishType"), QStringLiteral("live")},
        {QStringLiteral("mediaAvailable"), true}
    };
}

QJsonObject makeCloseStreamCommand(const QString &nsId)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NSFunc")},
        {QStringLiteral("method"), QStringLiteral("closeStream")},
        {QStringLiteral("nsId"), nsId}
    };
}

QJsonObject makeDeleteStreamCommand(const QString &nsId)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("NCFunc")},
        {QStringLiteral("method"), QStringLiteral("deleteStream")},
        {QStringLiteral("nsId"), nsId}
    };
}

} // namespace LibreConnect::LiveProtocolCodec
