#include "LiveFlvMuxer.h"

#include <QAbstractSocket>
#include <QHostAddress>

#include <algorithm>
#include <utility>

namespace LibreConnect {

namespace {

constexpr qsizetype kMaxHttpHeaderBytes = 16 * 1024;
constexpr qsizetype kMaxKeyframeCacheBytes = 2 * 1024 * 1024;
constexpr qint64 kClientDropBacklogBytes = 4 * 1024 * 1024;
constexpr qint64 kClientDisconnectBacklogBytes = 8 * 1024 * 1024;
constexpr qsizetype kFlvMaxPayloadSize = 0xFFFFFF;

void appendBigEndian24(QByteArray &out, quint32 val)
{
    out.append(static_cast<char>((val >> 16) & 0xFF));
    out.append(static_cast<char>((val >> 8) & 0xFF));
    out.append(static_cast<char>(val & 0xFF));
}

void appendBigEndian32(QByteArray &out, quint32 val)
{
    out.append(static_cast<char>((val >> 24) & 0xFF));
    out.append(static_cast<char>((val >> 16) & 0xFF));
    out.append(static_cast<char>((val >> 8) & 0xFF));
    out.append(static_cast<char>(val & 0xFF));
}

} // namespace

LiveFlvMuxer::LiveFlvMuxer(QString streamName, bool hasAudio, bool hasVideo, QObject *parent)
    : QObject(parent)
    , m_streamName(std::move(streamName))
    , m_hasAudio(hasAudio)
    , m_hasVideo(hasVideo)
{
    connect(&m_server, &QTcpServer::newConnection, this, &LiveFlvMuxer::onNewConnection);
}

LiveFlvMuxer::~LiveFlvMuxer()
{
    stop();
}

QByteArray LiveFlvMuxer::flvHeader(bool hasAudio, bool hasVideo)
{
    QByteArray hdr;
    hdr.reserve(13);
    hdr.append('F');
    hdr.append('L');
    hdr.append('V');
    hdr.append(static_cast<char>(0x01));
    const std::uint8_t flags = static_cast<std::uint8_t>((hasAudio ? 0x04 : 0x00) | (hasVideo ? 0x01 : 0x00));
    hdr.append(static_cast<char>(flags));
    appendBigEndian32(hdr, 9);
    appendBigEndian32(hdr, 0);
    return hdr;
}

QByteArray LiveFlvMuxer::encodeFlvTag(std::uint8_t tagType, quint32 timestampMs, const QByteArray &payload)
{
    if (payload.size() > kFlvMaxPayloadSize) {
        return {};
    }

    const quint32 dataSize = static_cast<quint32>(payload.size());
    const quint32 prevTagSize = 11U + dataSize;

    QByteArray tag;
    tag.reserve(15 + payload.size());
    tag.append(static_cast<char>(tagType));
    appendBigEndian24(tag, dataSize);
    appendBigEndian24(tag, timestampMs & 0x00FFFFFFU);
    tag.append(static_cast<char>((timestampMs >> 24) & 0xFFU));
    appendBigEndian24(tag, 0); // StreamID = 0
    tag.append(payload);
    appendBigEndian32(tag, prevTagSize);
    return tag;
}

bool LiveFlvMuxer::start()
{
    if (m_server.isListening()) {
        return true;
    }
    return m_server.listen(QHostAddress::LocalHost, 0);
}

void LiveFlvMuxer::stop()
{
    if (m_server.isListening()) {
        m_server.close();
    }

    const auto clientsCopy = m_clients;
    m_clients.clear();
    for (const ClientState &c : clientsCopy) {
        if (c.socket) {
            c.socket->disconnect(this);
            c.socket->abort();
            c.socket->deleteLater();
        }
    }

    m_hasBaseTimestamp = false;
    m_baseTimestampMs = 0;
    m_lastTimestampMs = 0;
    m_tagsWritten = 0;
    m_audioInitTag.clear();
    m_videoInitTag.clear();
    m_lastKeyframeTag.clear();
}

QString LiveFlvMuxer::streamUrl() const
{
    if (!m_server.isListening()) {
        return {};
    }
    return QStringLiteral("http://127.0.0.1:%1/live.flv").arg(m_server.serverPort());
}

void LiveFlvMuxer::onNewConnection()
{
    while (m_server.hasPendingConnections()) {
        QTcpSocket *sock = m_server.nextPendingConnection();
        if (!sock) {
            continue;
        }
        sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);

        ClientState state;
        state.socket = sock;
        m_clients.append(state);

        connect(sock, &QTcpSocket::readyRead, this, [this, sock]() {
            handleClientData(sock);
        });
        connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
            removeClient(sock);
        });
    }
}

void LiveFlvMuxer::handleClientData(QTcpSocket *socket)
{
    if (!socket) {
        return;
    }

    for (auto &client : m_clients) {
        if (client.socket != socket) {
            continue;
        }
        if (client.streaming) {
            socket->readAll();
            return;
        }

        client.requestBuffer.append(socket->readAll());
        if (client.requestBuffer.size() > kMaxHttpHeaderBytes) {
            removeClient(socket);
            return;
        }

        const bool hasCrlfEnd = client.requestBuffer.contains("\r\n\r\n");
        const bool hasLfEnd = client.requestBuffer.contains("\n\n");
        if (!hasCrlfEnd && !hasLfEnd) {
            return;
        }

        const bool isHead = client.requestBuffer.startsWith("HEAD ");
        client.requestBuffer.clear();

        static const QByteArray kHttpOk = QByteArrayLiteral(
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: video/x-flv\r\n"
            "Cache-Control: no-cache, no-store\r\n"
            "Connection: close\r\n"
            "\r\n");
        socket->write(kHttpOk);

        if (isHead) {
            socket->disconnectFromHost();
            return;
        }

        client.streaming = true;
        socket->write(flvHeader(m_hasAudio, m_hasVideo));
        if (!m_audioInitTag.isEmpty()) {
            socket->write(m_audioInitTag);
        }
        if (!m_videoInitTag.isEmpty()) {
            socket->write(m_videoInitTag);
        }
        if (!m_lastKeyframeTag.isEmpty()) {
            socket->write(m_lastKeyframeTag);
        }
        socket->flush();
        return;
    }
}

void LiveFlvMuxer::removeClient(QTcpSocket *socket)
{
    for (int i = 0; i < static_cast<int>(m_clients.size()); ++i) {
        if (m_clients.at(i).socket == socket) {
            m_clients.removeAt(i);
            break;
        }
    }
    if (socket) {
        socket->disconnect(this);
        socket->close();
        socket->deleteLater();
    }
}

void LiveFlvMuxer::pushMediaTag(std::uint8_t tagType, quint32 timestampMs, const QByteArray &payload)
{
    if (payload.isEmpty() || payload.size() > kFlvMaxPayloadSize) {
        return;
    }

    if (!m_hasBaseTimestamp) {
        m_hasBaseTimestamp = true;
        m_baseTimestampMs = timestampMs;
        m_lastTimestampMs = 0;
    }

    quint32 relTs = (timestampMs >= m_baseTimestampMs) ? (timestampMs - m_baseTimestampMs) : m_lastTimestampMs;
    if (relTs < m_lastTimestampMs) {
        relTs = m_lastTimestampMs;
    }
    m_lastTimestampMs = relTs;

    const QByteArray tagBytes = encodeFlvTag(tagType, relTs, payload);
    if (tagBytes.isEmpty()) {
        return;
    }
    ++m_tagsWritten;

    bool isCriticalHeader = false;
    if (tagType == 0x08 && payload.size() >= 2) {
        const auto soundFmt = static_cast<std::uint8_t>(payload.at(0)) & 0xF0U;
        if (soundFmt == 0xA0U && static_cast<std::uint8_t>(payload.at(1)) == 0x00U) {
            m_audioInitTag = encodeFlvTag(0x08, 0, payload);
            isCriticalHeader = true;
        }
    } else if (tagType == 0x09) {
        const auto frameType = static_cast<std::uint8_t>(payload.at(0)) & 0xF0U;
        const auto codecId = static_cast<std::uint8_t>(payload.at(0)) & 0x0FU;
        if (codecId == 0x07U && payload.size() >= 2 && static_cast<std::uint8_t>(payload.at(1)) == 0x00U) {
            m_videoInitTag = encodeFlvTag(0x09, 0, payload);
            isCriticalHeader = true;
        } else if (frameType == 0x10U && tagBytes.size() <= kMaxKeyframeCacheBytes) {
            m_lastKeyframeTag = tagBytes;
            isCriticalHeader = true;
        }
    }

    QList<QTcpSocket *> stalledClients;
    for (const auto &client : std::as_const(m_clients)) {
        if (!client.streaming || !client.socket) {
            continue;
        }
        const qint64 backlog = client.socket->bytesToWrite();
        if (backlog > kClientDisconnectBacklogBytes) {
            stalledClients.append(client.socket.data());
            continue;
        }
        if (backlog > kClientDropBacklogBytes && !isCriticalHeader) {
            continue;
        }
        client.socket->write(tagBytes);
        client.socket->flush();
    }

    for (QTcpSocket *stalled : stalledClients) {
        removeClient(stalled);
    }
}

} // namespace LibreConnect
