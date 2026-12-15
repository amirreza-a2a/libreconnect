#pragma once

#include "LiveRoomBootstrap.h"

#include <QHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>

#ifdef LIBRECONNECT_HAS_WEBSOCKETS
#include <QtWebSockets/QWebSocket>
#endif

namespace LibreConnect {
class LiveFlvMuxer;
}

class WebSessionManager;

class LiveRoomClient : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool webSocketsSupported READ webSocketsSupported CONSTANT)
    Q_PROPERTY(bool connecting READ connecting NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY stateChanged)
    Q_PROPERTY(QString roomName READ roomName NOTIFY roomInfoChanged)
    Q_PROPERTY(QString serverHost READ serverHost NOTIFY roomInfoChanged)
    Q_PROPERTY(QString userName READ userName NOTIFY roomInfoChanged)
    Q_PROPERTY(QString userRole READ userRole NOTIFY roomInfoChanged)
    Q_PROPERTY(bool handRaised READ handRaised NOTIFY roomInfoChanged)
    Q_PROPERTY(QVariantList attendees READ attendees NOTIFY attendeesChanged)
    Q_PROPERTY(QVariantList activeStreams READ activeStreams NOTIFY streamsChanged)
    Q_PROPERTY(QVariantList liveChatMessages READ liveChatMessages NOTIFY chatChanged)
    Q_PROPERTY(qint64 binaryPacketsCount READ binaryPacketsCount NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 binaryBytesCount READ binaryBytesCount NOTIFY telemetryChanged)
    Q_PROPERTY(QString liveVideoUrl READ liveVideoUrl NOTIFY liveMediaUrlsChanged)
    Q_PROPERTY(QStringList liveAudioUrls READ liveAudioUrls NOTIFY liveMediaUrlsChanged)
    Q_PROPERTY(QString liveWebcamUrl READ liveWebcamUrl NOTIFY liveMediaUrlsChanged)
    Q_PROPERTY(QVariantList liveWebcamStreams READ liveWebcamStreams NOTIFY liveMediaUrlsChanged)
    Q_PROPERTY(QString unsupportedVideoNotice READ unsupportedVideoNotice NOTIFY liveMediaUrlsChanged)
    Q_PROPERTY(QString unsupportedWebcamNotice READ unsupportedWebcamNotice NOTIFY liveMediaUrlsChanged)

public:
    explicit LiveRoomClient(QObject *parent = nullptr);
    ~LiveRoomClient() override;

    bool webSocketsSupported() const;
    bool connecting() const { return m_connecting; }
    bool connected() const { return m_connected; }
    QString statusText() const { return m_statusText; }
    QString lastError() const { return m_lastError; }
    QString roomName() const { return m_roomName; }
    QString serverHost() const { return m_serverHost; }
    QString userName() const { return m_userName; }
    QString userRole() const { return m_userRole; }
    bool handRaised() const { return m_handRaised; }
    QVariantList attendees() const { return m_attendees; }
    QVariantList activeStreams() const { return m_activeStreams; }
    QVariantList liveChatMessages() const { return m_liveChatMessages; }
    qint64 binaryPacketsCount() const { return m_binaryPacketsCount; }
    qint64 binaryBytesCount() const { return m_binaryBytesCount; }
    QString liveVideoUrl() const { return m_liveVideoUrl; }
    QStringList liveAudioUrls() const { return m_liveAudioUrls; }
    QString liveWebcamUrl() const { return m_liveWebcamUrl; }
    QVariantList liveWebcamStreams() const { return m_liveWebcamStreams; }
    QString unsupportedVideoNotice() const { return m_unsupportedVideoNotice; }
    QString unsupportedWebcamNotice() const { return m_unsupportedWebcamNotice; }

    Q_INVOKABLE void connectToRoom(const QString &roomUrl, QObject *webSessionObj);
    Q_INVOKABLE bool connectWithBootstrap(const QVariantMap &bootstrapMap,
                                          const QString &fallbackRoomUrl = QString(),
                                          QObject *webSessionObj = nullptr);
    Q_INVOKABLE void disconnectFromRoom();
    Q_INVOKABLE void sendChatMessage(const QString &text);
    Q_INVOKABLE void toggleRaiseHand();

    // Unit-test helpers
    void ingestTextMessageForTest(const QString &message) { handleTextMessage(message); }
    void ingestBinaryMessageForTest(const QByteArray &data) { handleBinaryMessage(data); }
    void setTestOutgoingHook(std::function<void(const QJsonObject &)> hook) { m_testOutgoingHook = std::move(hook); }
    QSet<QString> subscribedSharedObjectsForTest() const { return m_subscribedSoNames; }
    QSet<QString> subscribedChatPodsForTest() const { return m_subscribedChatPods; }
    void pruneStaleWebcamStreamsForTest(qint64 nowMs) { checkStaleWebcamStreams(nowMs); }

signals:
    void stateChanged();
    void roomInfoChanged();
    void attendeesChanged();
    void streamsChanged();
    void chatChanged();
    void telemetryChanged();
    void liveMediaUrlsChanged();

private:
    struct StreamStats
    {
        QString nsId;
        QString streamName;
        QString kind; // "audio", "screenshare", "video"
        qint64 packets = 0;
        qint64 bytes = 0;
        bool hasMedia = false;
        bool hasAudioMedia = false;
        bool hasVideoMedia = false;
        qint64 lastVideoPacketMs = 0;
        QString speakerId;
        QString speakerName;
        LibreConnect::LiveFlvMuxer *muxer = nullptr;
        LibreConnect::LiveFlvMuxer *videoMuxer = nullptr;
    };

    static bool isValidFlvVideoPayload(const QByteArray &payload);
    static bool isValidFlvAudioPayload(const QByteArray &payload);
    bool tryFallbackFreshBootstrap();

    void disconnectInternal(bool emitSignals, bool clearFallback = true);
    void startHttpBootstrap(const QString &roomUrl,
                            const QString &originUrl,
                            const QString &host,
                            const QString &sessionToken,
                            bool useHttps,
                            WebSessionManager *session);
    void startWebSocket(const LibreConnect::LiveRoomBootstrapInfo &info);
    void sendJson(const QJsonObject &obj);
    void subscribeSharedObject(const QString &soName, bool persistence);
    void subscribeCoreSharedObjects();
    void subscribeChatPod(const QString &podId, const QString &explicitSoName = QString());
    void discoverChatPodsFromValue(const QString &key, const QJsonValue &val);
    void subscribeStream(const QString &streamName,
                         const QString &speakerId = QString(),
                         const QString &speakerName = QString());
    void unsubscribeStream(const QString &streamNameOrKey);
    void stopStreamVideoMuxer(StreamStats &st);
    void checkStaleWebcamStreams(qint64 nowMs = 0);
    QString resolveSpeakerName(const StreamStats &st) const;
    QString resolveSpeakerRole(const StreamStats &st) const;
    void sendPlayForStream(const QString &nsId, const QString &streamName);
    void appendChatMessage(const QString &sender,
                           const QString &text,
                           bool fromServerEcho = false,
                           const QString &dedupKey = QString(),
                           qint64 whenMs = 0,
                           bool hasWhen = false,
                           const QString &fromPid = QString(),
                           const QString &toName = QString(),
                           const QString &color = QString(),
                           int msgType = -1);
    void parseChatMessageObject(const QJsonObject &msgObj, const QString &fallbackKey = QString());
    void parseChatHistory(const QJsonValue &historyVal, const QString &keyPrefix = QString());
    void parseChatPayload(const QJsonValue &val, const QString &keyPrefix = QString());
    void handleSoSync(const QJsonObject &obj);
    void handleTextMessage(const QString &message);
    void handleBinaryMessage(const QByteArray &data);
    void rebuildAttendeesVariant();
    void rebuildStreamsVariant();
    void rebuildMediaUrls();

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_bootstrapReply;
#ifdef LIBRECONNECT_HAS_WEBSOCKETS
    QWebSocket *m_socket = nullptr;
#endif
    QTimer m_telemetryTimer;
    LibreConnect::LiveRoomBootstrapInfo m_bootstrapInfo;

    bool m_connecting = false;
    bool m_connected = false;
    bool m_handRaised = false;
    int m_nextResponderId = 1;
    int m_nextNsCounter = 0;
    int m_debugSoSyncCount = 0;
    int m_debugControlCount = 0;
    int m_debugUnknownBinaryCount = 0;
    int m_debugAudioBinaryCount = 0;
    int m_debugReassembledVideoCount = 0;
    int m_debugChatCmdCount = 0;
    int m_debugResponderCount = 0;
    bool m_debugDumpedUsersEvent = false;
    bool m_debugDumpedObjectsEvent = false;
    bool m_debugDumpedChatEvent = false;
    bool m_usedCapturedBootstrap = false;
    bool m_didFreshFallback = false;
    int m_connectAttemptId = 0;
    QString m_fallbackRoomUrl;
    QPointer<QObject> m_fallbackWebSession;
    QString m_statusText;
    QString m_lastError;
    QString m_roomName;
    QString m_serverHost;
    QString m_userName;
    QString m_userRole;
    QString m_userId;
    QString m_activeChatPodId;
    QString m_activeChatSoName;

    QHash<QString, QVariantMap> m_attendeeMap;
    QHash<QString, StreamStats> m_streamsByNsId;
    QHash<QString, QString> m_pendingPlayByNsId;
    QSet<int> m_chatHistoryResponders;
    QSet<QString> m_seenChatKeys;
    QStringList m_pendingLocalChatTexts;
    QSet<QString> m_subscribedSoNames;
    QSet<QString> m_subscribedChatPods;
    QSet<QString> m_subscribedStreamNames;
    QHash<QString, int> m_debugBinaryPerStream;
    QHash<QString, QByteArray> m_videoChunkBuffers;
    QVariantList m_attendees;
    QVariantList m_activeStreams;
    QVariantList m_liveChatMessages;
    qint64 m_binaryPacketsCount = 0;
    qint64 m_binaryBytesCount = 0;
    bool m_telemetryDirty = false;
    QString m_liveVideoUrl;
    QStringList m_liveAudioUrls;
    QString m_liveWebcamUrl;
    QVariantList m_liveWebcamStreams;
    QString m_unsupportedVideoNotice;
    QString m_unsupportedWebcamNotice;
    std::function<void(const QJsonObject &)> m_testOutgoingHook;
};
