#pragma once

#include "LiveProtocolCodec.h"

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <utility>

namespace LibreConnect {

class LiveRoomState
{
public:
    static constexpr int kMaxLiveChatHistory = 300;

    struct DiscoveredChatPod
    {
        QString podId;
        QString explicitSoName;
    };

    struct PodDiscoveryResult
    {
        QList<DiscoveredChatPod> chatPods;
        QStringList stageSharedObjects;
        QList<QJsonObject> stageRightObjects;
    };

    struct RightsUpdateResult
    {
        bool changed = false;
        bool canPublishAudio = false;
        bool canPublishVideo = false;
    };

    struct AttendeeUpsertResult
    {
        bool attendeeUpdated = false;
        bool selfRoleChanged = false;
        bool isSelf = false;
    };

    struct ChatAppendResult
    {
        bool appended = false;
        QString effectiveSender;
        QString cleanText;
    };

    LiveRoomState() = default;

    void reset();

    // Attendees & self info
    void setUserIdentity(const QString &userId, const QString &userName, const QString &userRole);
    QString userId() const { return m_userId; }
    QString userName() const { return m_userName; }
    QString userRole() const { return m_userRole; }
    bool setUserRole(const QString &rawRole);
    bool hasAttendee(const QString &id) const { return m_attendeeMap.contains(id); }
    const QHash<QString, QVariantMap> &attendeeMap() const { return m_attendeeMap; }
    QString attendeeNameById(const QString &id) const;
    QString attendeeRoleById(const QString &id) const;
    QString attendeeRoleByName(const QString &name) const;

    bool clearAttendeesBySourceSo(const QString &soName);
    bool removeAttendee(const QString &key, const QString &soName);
    AttendeeUpsertResult upsertAttendee(const QJsonObject &userObj,
                                        const QString &key,
                                        const QString &soName);
    QVariantList attendeesVariant() const;

    // Chat history & echo suppression
    void recordPendingLocalChat(const QString &cleanText);
    ChatAppendResult appendChatMessage(const QString &sender,
                                       const QString &fallbackSender,
                                       const QString &text,
                                       bool fromServerEcho,
                                       const QString &dedupKey = QString(),
                                       qint64 whenMs = 0,
                                       bool hasWhen = false,
                                       const QString &fromPid = QString(),
                                       const QString &toName = QString(),
                                       const QString &color = QString(),
                                       int msgType = -1);
    const QVariantList &chatMessages() const { return m_liveChatMessages; }

    // SO & Pod subscription tracking
    bool markSoSubscribed(const QString &soName);
    QSet<QString> subscribedSoNames() const { return m_subscribedSoNames; }
    bool markChatPodSubscribed(const QString &podId, const QString &msgSoName);
    QSet<QString> subscribedChatPods() const { return m_subscribedChatPods; }
    QString activeChatPodId() const { return m_activeChatPodId; }
    QString activeChatSoName() const { return m_activeChatSoName; }
    void trackChatHistoryResponder(int responderId);
    bool takeChatHistoryResponder(int responderId);

    static PodDiscoveryResult discoverPodsFromValue(const QString &key,
                                                    const QJsonValue &val,
                                                    bool debugLog = false);

    // Publish rights state machine
    void applyLoginRights(const QJsonObject &loginArg0);
    RightsUpdateResult updatePublishRightsFromUserObj(const QJsonObject &userObj);
    RightsUpdateResult updatePublishRightsFromRoomOrStage(const QJsonObject &obj, bool isStage);
    RightsUpdateResult recomputePublishRights();
    bool canPublishAudio() const { return m_canPublishAudio; }
    bool canPublishVideo() const { return m_canPublishVideo; }

private:
    static void discoverPodsRecursive(const QString &key,
                                      const QJsonValue &val,
                                      bool debugLog,
                                      PodDiscoveryResult &out);

    QString m_userId;
    QString m_userName;
    QString m_userRole;

    QHash<QString, QVariantMap> m_attendeeMap;
    QVariantList m_liveChatMessages;
    QSet<QString> m_seenChatKeys;
    QStringList m_pendingLocalChatTexts;

    QString m_activeChatPodId;
    QString m_activeChatSoName;
    QSet<QString> m_subscribedSoNames;
    QSet<QString> m_subscribedChatPods;
    QSet<int> m_chatHistoryResponders;

    bool m_canPublishAudio = false;
    bool m_canPublishVideo = false;
    bool m_roomAllowsAudio = false;
    bool m_roomAllowsVideo = false;
    bool m_hasUserAudioOverride = false;
    bool m_userAudioAllowed = false;
    bool m_hasUserVideoOverride = false;
    bool m_userVideoAllowed = false;
};

} // namespace LibreConnect
