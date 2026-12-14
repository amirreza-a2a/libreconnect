#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>

#include <cstdint>

namespace LibreConnect {

class LiveFlvMuxer : public QObject
{
    Q_OBJECT

public:
    explicit LiveFlvMuxer(QString streamName = QString(),
                          bool hasAudio = true,
                          bool hasVideo = true,
                          QObject *parent = nullptr);
    ~LiveFlvMuxer() override;

    static QByteArray flvHeader(bool hasAudio = true, bool hasVideo = true);
    static QByteArray encodeFlvTag(std::uint8_t tagType, quint32 timestampMs, const QByteArray &payload);

    bool start();
    void stop();

    bool isListening() const { return m_server.isListening(); }
    quint16 port() const { return m_server.serverPort(); }
    QString streamName() const { return m_streamName; }
    QString streamUrl() const;
    qint64 tagsWritten() const { return m_tagsWritten; }
    int clientCount() const { return static_cast<int>(m_clients.size()); }

    void pushMediaTag(std::uint8_t tagType, quint32 timestampMs, const QByteArray &payload);

private slots:
    void onNewConnection();

private:
    struct ClientState
    {
        QPointer<QTcpSocket> socket;
        QByteArray requestBuffer;
        bool streaming = false;
    };

    void handleClientData(QTcpSocket *socket);
    void removeClient(QTcpSocket *socket);

    QString m_streamName;
    bool m_hasAudio = true;
    bool m_hasVideo = true;
    QTcpServer m_server;
    QList<ClientState> m_clients;

    bool m_hasBaseTimestamp = false;
    quint32 m_baseTimestampMs = 0;
    quint32 m_lastTimestampMs = 0;
    qint64 m_tagsWritten = 0;

    QByteArray m_audioInitTag;
    QByteArray m_videoInitTag;
    QByteArray m_lastKeyframeTag;
};

} // namespace LibreConnect
