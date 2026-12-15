#pragma once

#include "LiveRoomBootstrap.h"

#include <QElapsedTimer>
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
class LiveMediaPublisher;
class LiveSessionRecorder;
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
    Q_PROPERTY(bool canPublishAudio READ canPublishAudio NOTIFY publishRightsChanged)
    Q_PROPERTY(bool canPublishVideo READ canPublishVideo NOTIFY publishRightsChanged)
    Q_PROPERTY(bool publishingAudio READ publishingAudio NOTIFY publishStateChanged)
    Q_PROPERTY(bool publishingVideo READ publishingVideo NOTIFY publishStateChanged)
    Q_PROPERTY(bool micMuted READ micMuted NOTIFY publishStateChanged)
    Q_PROPERTY(QString publishStreamName READ publishStreamName NOTIFY publishStateChanged)
    Q_PROPERTY(QString publishError READ publishError NOTIFY publishStateChanged)
    Q_PROPERTY(QVariantList audioInputDevices READ audioInputDevices NOTIFY mediaDevicesChanged)
    Q_PROPERTY(QVariantList videoInputDevices READ videoInputDevices NOTIFY mediaDevicesChanged)
    Q_PROPERTY(QString selectedAudioDeviceId READ selectedAudioDeviceId WRITE setSelectedAudioDeviceId NOTIFY mediaDevicesChanged)
    Q_PROPERTY(QString selectedVideoDeviceId READ selectedVideoDeviceId WRITE setSelectedVideoDeviceId NOTIFY mediaDevicesChanged)
    Q_PROPERTY(int recordingState READ recordingState NOTIFY recordingStateChanged)
    Q_PROPERTY(bool isRecording READ isRecording NOTIFY recordingStateChanged)
    Q_PROPERTY(int recordingDurationSec READ recordingDurationSec NOTIFY recordingTelemetryChanged)
    Q_PROPERTY(qint64 recordingBytesWritten READ recordingBytesWritten NOTIFY recordingTelemetryChanged)
    Q_PROPERTY(QString lastRecordedZipPath READ lastRecordedZipPath NOTIFY recordingStateChanged)
    Q_PROPERTY(QString recordingError READ recordingError NOTIFY recordingStateChanged)
    Q_PROPERTY(bool autoRecordLiveSessions READ autoRecordLiveSessions WRITE setAutoRecordLiveSessions NOTIFY autoRecordConfigChanged)
    Q_PROPERTY(QString recordingOutputDir READ recordingOutputDir WRITE setRecordingOutputDir NOTIFY autoRecordConfigChanged)

public:
    enum RecordingState {
        RecordingIdle = 0,
        RecordingActive = 1,
        RecordingFinalizing = 2,
        RecordingSaved = 3,
        RecordingError = 4
    };
    Q_ENUM(RecordingState)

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
    bool canPublishAudio() const { return m_canPublishAudio; }
    bool canPublishVideo() const { return m_canPublishVideo; }
    bool publishingAudio() const { return m_publishingAudio; }
    bool publishingVideo() const { return m_publishingVideo; }
    bool micMuted() const { return m_micMuted; }
    QString publishStreamName() const { return m_publishStreamName; }
    QString publishError() const { return m_publishError; }
    QVariantList audioInputDevices() const { return m_audioInputDevices; }
    QVariantList videoInputDevices() const { return m_videoInputDevices; }
    QString selectedAudioDeviceId() const { return m_selectedAudioDeviceId; }
    void setSelectedAudioDeviceId(const QString &deviceId);
    QString selectedVideoDeviceId() const { return m_selectedVideoDeviceId; }
    void setSelectedVideoDeviceId(const QString &deviceId);
    int recordingState() const { return m_recordingState; }
    bool isRecording() const { return m_recordingState == RecordingActive; }
    int recordingDurationSec() const { return m_recordingDurationSec; }
    qint64 recordingBytesWritten() const;
    QString lastRecordedZipPath() const { return m_lastRecordedZipPath; }
    QString recordingError() const { return m_recordingError; }
    bool autoRecordLiveSessions() const { return m_autoRecordLiveSessions; }
    void setAutoRecordLiveSessions(bool enabled);
    QString recordingOutputDir() const { return m_recordingOutputDir; }
    void setRecordingOutputDir(const QString &dir);

    Q_INVOKABLE void connectToRoom(const QString &roomUrl, QObject *webSessionObj);
    Q_INVOKABLE bool connectWithBootstrap(const QVariantMap &bootstrapMap,
                                          const QString &fallbackRoomUrl = QString(),
                                          QObject *webSessionObj = nullptr);
    Q_INVOKABLE bool connectWithBootstrapHtml(const QString &htmlBody,
                                              const QString &finalUrl,
                                              const QString &roomUrl = QString());
    Q_INVOKABLE void disconnectFromRoom();
    Q_INVOKABLE void sendChatMessage(const QString &text);
    Q_INVOKABLE void toggleRaiseHand();
    Q_INVOKABLE void togglePublishAudio();
    Q_INVOKABLE void setPublishAudioEnabled(bool enabled);
    Q_INVOKABLE void toggleMicMute();
    Q_INVOKABLE void setMicMuted(bool muted);
    Q_INVOKABLE void togglePublishVideo();
    Q_INVOKABLE void setPublishVideoEnabled(bool enabled);
    Q_INVOKABLE void refreshMediaDevices();
    Q_INVOKABLE void stopPublishing();
    Q_INVOKABLE bool startRecording(const QString &outputDir = QString());
    Q_INVOKABLE void stopRecording();

    // Unit-test helpers
    void ingestTextMessageForTest(const QString &message) { handleTextMessage(message); }
    void ingestBinaryMessageForTest(const QByteArray &data) { handleBinaryMessage(data); }
    void setTestOutgoingHook(std::function<void(const QJsonObject &)> hook) { m_testOutgoingHook = std::move(hook); }
    void setTestOutgoingBinaryHook(std::function<void(const QByteArray &)> hook) { m_testOutgoingBinaryHook = std::move(hook); }
    void setTestSocketBytesToWrite(qint64 bytes) { m_testSocketBytesToWrite = bytes; }
    void sendOutboundAudioTagForTest(quint32 timestampMs, const QByteArray &payload) { onPublisherAudioTag(timestampMs, payload); }
    void sendOutboundVideoTagForTest(quint32 timestampMs, const QByteArray &payload) { onPublisherVideoTag(timestampMs, payload); }
    LibreConnect::LiveMediaPublisher *mediaPublisherForTest() const { return m_mediaPublisher; }
    QSet<QString> subscribedSharedObjectsForTest() const { return m_subscribedSoNames; }
    QSet<QString> subscribedChatPodsForTest() const { return m_subscribedChatPods; }
    void pruneStaleWebcamStreamsForTest(qint64 nowMs) { checkStaleWebcamStreams(nowMs); }
    static QList<QByteArray> buildOutboundVideoPayloads(const QByteArray &flvVideoPayload,
                                                        qsizetype maxChunkPayloadBytes = 16384);

signals:
    void stateChanged();
    void roomInfoChanged();
    void attendeesChanged();
    void streamsChanged();
    void chatChanged();
    void telemetryChanged();
    void liveMediaUrlsChanged();
    void publishRightsChanged();
    void publishStateChanged();
    void mediaDevicesChanged();
    void freshBootstrapFromWebViewRequested(const QString &roomUrl);
    void recordingStateChanged();
    void recordingTelemetryChanged();
    void autoRecordConfigChanged();
    void recordingSaved(const QString &zipPath);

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
        QByteArray audioInitPayload;
        QByteArray videoInitPayload;
        QByteArray lastVideoKeyframePayload;
    };

    enum class PublishStreamState
    {
        Idle,
        Creating,
        Active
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
    void discoverPodsFromValue(const QString &key, const QJsonValue &val);
    void subscribeStream(const QString &streamName,
                         const QString &speakerId = QString(),
                         const QString &speakerName = QString());
    void unsubscribeStream(const QString &streamNameOrKey);
    void stopStreamVideoMuxer(StreamStats &st);
    void checkStaleWebcamStreams(qint64 nowMs = 0);
    QString resolveSpeakerName(const StreamStats &st) const;
    QString resolveSpeakerRole(const StreamStats &st) const;
    void sendBinaryFrame(const QByteArray &frame);
    qint64 currentSocketBytesToWrite() const;
    void updatePublishRightsFromUserObj(const QJsonObject &userObj,
                                        const QString &slotKey = QString(),
                                        const QString &soName = QString());
    void updatePublishRightsFromRoomOrStage(const QJsonObject &obj, const QString &soName);
    void recomputePublishRights();
    void ensurePublishNetStream();
    void sendPublishOnStream(const QString &nsId, const QString &streamName);
    void teardownPublishNetStream(bool sendCloseDelete);
    void syncPublisherPipelines();
    void onPublisherAudioTag(quint32 timestampMs, const QByteArray &payload);
    void onPublisherVideoTag(quint32 timestampMs, const QByteArray &payload);
    void loadMediaDevicesInternal(bool refresh);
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
    void resetFinishedRecordingState();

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
    bool m_didWebViewFetchFallback = false;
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
    LibreConnect::LiveMediaPublisher *m_mediaPublisher = nullptr;
    PublishStreamState m_publishStreamState = PublishStreamState::Idle;
    QString m_publishNsId;
    QString m_publishStreamName;
    QString m_publishError;
    bool m_canPublishAudio = false;
    bool m_canPublishVideo = false;
    bool m_roomAllowsAudio = false;
    bool m_roomAllowsVideo = false;
    bool m_hasUserAudioOverride = false;
    bool m_userAudioAllowed = false;
    bool m_hasUserVideoOverride = false;
    bool m_userVideoAllowed = false;
    bool m_wantPublishAudio = false;
    bool m_wantPublishVideo = false;
    bool m_publishingAudio = false;
    bool m_publishingVideo = false;
    bool m_micMuted = false;
    QVariantList m_audioInputDevices;
    QVariantList m_videoInputDevices;
    QString m_selectedAudioDeviceId;
    QString m_selectedVideoDeviceId;
    QString m_selectedAudioInputFormat;
    QString m_selectedVideoInputFormat;
    bool m_selectedVideoSupportsMjpeg = true;
    bool m_mediaDevicesLoaded = false;
    qint64 m_testSocketBytesToWrite = -1;
    std::function<void(const QJsonObject &)> m_testOutgoingHook;
    std::function<void(const QByteArray &)> m_testOutgoingBinaryHook;

    LibreConnect::LiveSessionRecorder *m_recorder = nullptr;
    QTimer m_recordingTimer;
    QElapsedTimer m_recordingElapsed;
    int m_recordingState = RecordingIdle;
    int m_recordingDurationSec = 0;
    qint64 m_recordingBytesWritten = 0;
    QString m_lastRecordedZipPath;
    QString m_recordingError;
    bool m_autoRecordLiveSessions = false;
    bool m_pendingAutoRecord = false;
    QString m_recordingOutputDir;
};
