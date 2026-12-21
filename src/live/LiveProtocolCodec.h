#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace LibreConnect::LiveProtocolCodec {

struct SyncEventItem
{
    QString opcode;
    QString key;
    QJsonValue newValue;
    QJsonObject rawEvent;
};

struct ParsedChatMessage
{
    QString sender;
    QString text;      // raw text before cleanChatText (or cleaned — always non-empty after clean)
    QString cleanText;
    QString dedupKey;
    qint64 whenMs = 0;
    bool hasWhen = false;
    QString fromPid;
    QString toName;
    QString color;
    int msgType = -1;
};

// SharedObject & user classification
bool isUserListSoName(const QString &soName);
bool isRoomInfoSoName(const QString &soName);
bool isStreamListSoName(const QString &soName);
bool isPodListSoName(const QString &soName);
bool isChatMessageSoName(const QString &soName);
bool looksLikeUserObject(const QJsonObject &obj);
QString normalizeRole(const QString &rawRole);
int roleSortRank(const QString &role);
bool streamNameMatchesUserId(const QString &streamName, const QString &userId);

// JSON helpers & SOSync decoding
QJsonObject unwrapArg0(QJsonObject obj, int maxDepth = 3);
QJsonValue unwrapArg0Value(QJsonValue val, int maxDepth = 3);
QString jsonValueToString(const QJsonValue &val);
QString firstNonEmptyString(const QJsonObject &obj, const QStringList &keys);
std::optional<bool> jsonValueToOptionalBool(const QJsonValue &val);
std::optional<bool> firstOptionalBool(const QJsonObject &obj, const QStringList &keys);
void extractRightsFlags(const QJsonObject &obj,
                        std::optional<bool> &audioOut,
                        std::optional<bool> &videoOut,
                        bool includeRoomKeys,
                        bool includeBareMediaKeys);
qint64 extractWhenMs(const QJsonObject &obj, bool *hasWhen = nullptr);
QList<SyncEventItem> extractSyncEvents(const QJsonObject &obj, const QString &msgType);

// Chat decoding
QString cleanChatText(QString text);
QList<ParsedChatMessage> parseChatPayload(const QJsonValue &val, const QString &keyPrefix = QString());

// FLV payload guards & chunking
bool isValidFlvVideoPayload(const QByteArray &payload);
bool isValidFlvAudioPayload(const QByteArray &payload);
bool isAvcSeqHeader(const QByteArray &payload);
bool isFlvVideoKeyframe(const QByteArray &payload);
bool isAacSeqHeader(const QByteArray &payload);
QList<QByteArray> buildOutboundVideoPayloads(const QByteArray &flvVideoPayload,
                                             qsizetype maxChunkPayloadBytes = 16384);

// Outbound JSON command builders
QList<QJsonObject> makeHandshakeCommands();
QJsonObject makeConnectCommand(const QString &rtmpUrl,
                               const QString &ticket,
                               const QString &swfUrl);
QJsonObject makeSubscribeSoCommand(const QString &soName, bool persistence);
QJsonObject makeGetChatHistoryCommand(const QString &podId, int responderId);
QJsonObject makeSendChatCommand(const QString &activeChatPodId,
                                const QString &text,
                                const QString &userName,
                                int responderId);
QJsonObject makeRaiseHandCommand(const QString &userId,
                                 bool handRaised,
                                 const QString &userName,
                                 int responderId);
QJsonObject makeCreateNetStreamCommand(const QString &nsId, const QString &streamName);
QJsonObject makePlayCommand(const QString &nsId, const QString &streamName);
QJsonObject makePublishCommand(const QString &nsId, const QString &streamName);
QJsonObject makeCloseStreamCommand(const QString &nsId);
QJsonObject makeDeleteStreamCommand(const QString &nsId);

} // namespace LibreConnect::LiveProtocolCodec
