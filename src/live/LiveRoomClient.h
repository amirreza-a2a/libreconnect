#pragma once

#include "LiveRoomBootstrap.h"

#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#ifdef LIBRECONNECT_HAS_WEBSOCKETS
#include <QtWebSockets/QWebSocket>
#endif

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

    Q_INVOKABLE void connectToRoom(const QString &roomUrl, QObject *webSessionObj);
    Q_INVOKABLE void connectWithBootstrap(const QVariantMap &bootstrapMap);
    Q_INVOKABLE void disconnectFromRoom();
    Q_INVOKABLE void sendChatMessage(const QString &text);
    Q_INVOKABLE void toggleRaiseHand();

signals:
    void stateChanged();
    void roomInfoChanged();
    void attendeesChanged();
    void streamsChanged();
    void chatChanged();
    void telemetryChanged();

private:
    struct StreamStats
    {
        QString nsId;
        QString streamName;
        QString kind; // "audio", "screenshare", "video"
        qint64 packets = 0;
        qint64 bytes = 0;
    };

    void disconnectInternal(bool emitSignals);
    void startWebSocket(const LibreConnect::LiveRoomBootstrapInfo &info);
    void sendJson(const QJsonObject &obj);
    void subscribeCoreSharedObjects();
    void subscribeStream(const QString &streamName);
    void sendPlayForStream(const QString &nsId, const QString &streamName);
    void appendChatMessage(const QString &sender, const QString &text, bool fromServerEcho = false);
    void parseChatMessageObject(const QJsonObject &msgObj);
    void handleTextMessage(const QString &message);
    void handleBinaryMessage(const QByteArray &data);
    void rebuildAttendeesVariant();
    void rebuildStreamsVariant();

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
    QStringList m_pendingLocalChatTexts;
    QSet<QString> m_subscribedStreamNames;
    QVariantList m_attendees;
    QVariantList m_activeStreams;
    QVariantList m_liveChatMessages;
    qint64 m_binaryPacketsCount = 0;
    qint64 m_binaryBytesCount = 0;
    bool m_telemetryDirty = false;
};
