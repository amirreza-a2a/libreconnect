#include "SingleInstanceGuard.h"
#include "DeepLinkParser.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace {

constexpr int kConnectTimeoutMs = 250;
constexpr int kWriteTimeoutMs = 500;
constexpr int kClientReadTimeoutMs = 1500;
constexpr qsizetype kMaxPayloadBytes = 8192;

QString classifyPayloadType(const QString &arg)
{
    const QString trimmed = arg.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("raise");
    }
    if (DeepLinkParser::isConnectDeepLink(trimmed)
        || trimmed.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        || trimmed.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)) {
        return QStringLiteral("url");
    }
    return QStringLiteral("zip");
}

} // namespace

SingleInstanceGuard::SingleInstanceGuard(QObject *parent, const QString &serverNameOverride)
    : QObject(parent)
    , m_serverName(serverNameOverride.trimmed().isEmpty()
                       ? buildPerUserServerName()
                       : serverNameOverride.trimmed())
{
    connect(&m_server, &QLocalServer::newConnection,
            this, &SingleInstanceGuard::handleNewConnection);
}

SingleInstanceGuard::~SingleInstanceGuard()
{
    m_server.close();
}

QString SingleInstanceGuard::buildPerUserServerName()
{
    QString userKey = qEnvironmentVariable("USER");
    if (userKey.isEmpty()) {
        userKey = qEnvironmentVariable("USERNAME");
    }
    const QString seed = userKey + QLatin1Char('|') + QDir::homePath();
    const QByteArray hash = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("libreconnect-ipc-") + QString::fromLatin1(hash.left(12));
}

bool SingleInstanceGuard::tryActivateExisting(const QString &payloadArg)
{
    QLocalSocket probe;
    probe.connectToServer(m_serverName, QIODevice::ReadWrite);
    if (probe.waitForConnected(kConnectTimeoutMs)) {
        const QString trimmed = payloadArg.trimmed();
        QString normalizedPayload = trimmed;
        const QString type = classifyPayloadType(trimmed);
        if (type == QLatin1String("zip")) {
            QString localPath = trimmed;
            if (localPath.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
                localPath = QUrl(localPath).toLocalFile();
            }
            const QFileInfo fi(localPath);
            normalizedPayload = fi.exists() ? fi.absoluteFilePath() : localPath;
        }

        QJsonObject obj;
        obj.insert(QStringLiteral("type"), type);
        obj.insert(QStringLiteral("payload"), normalizedPayload);
        QByteArray frame = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        frame.append('\n');

        probe.write(frame);
        probe.flush();
        while (probe.bytesToWrite() > 0 && probe.waitForBytesWritten(kWriteTimeoutMs)) {
        }
        probe.waitForDisconnected(kWriteTimeoutMs);
        if (probe.state() != QLocalSocket::UnconnectedState) {
            probe.disconnectFromServer();
        }
        return true;
    }

    // No live primary instance responded — clear any stale Unix socket file left by a prior crash
    QLocalServer::removeServer(m_serverName);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(m_serverName)) {
        m_server.setSocketOptions(QLocalServer::NoOptions);
        m_server.listen(m_serverName);
    }
    return false;
}

void SingleInstanceGuard::handleNewConnection()
{
    while (QLocalSocket *client = m_server.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        auto processed = std::make_shared<bool>(false);
        QPointer<QLocalSocket> clientPtr(client);
        QPointer<SingleInstanceGuard> self(this);

        auto *timeout = new QTimer(client);
        timeout->setSingleShot(true);
        timeout->setInterval(kClientReadTimeoutMs);
        connect(timeout, &QTimer::timeout, client, [clientPtr]() {
            if (clientPtr) {
                clientPtr->abort();
                clientPtr->deleteLater();
            }
        });
        timeout->start();

        auto finalize = [self, clientPtr, buffer, processed]() {
            if (*processed) {
                return;
            }
            *processed = true;
            if (self && !buffer->isEmpty()) {
                self->processPayload(*buffer);
            }
            if (clientPtr) {
                clientPtr->disconnectFromServer();
                clientPtr->deleteLater();
            }
        };

        auto readAvailable = [clientPtr, buffer, finalize]() {
            if (!clientPtr) {
                return;
            }
            const qint64 remaining = static_cast<qint64>(kMaxPayloadBytes) - buffer->size();
            if (remaining <= 0) {
                finalize();
                return;
            }
            buffer->append(clientPtr->read(remaining));
            if (buffer->contains('\n') || buffer->size() >= kMaxPayloadBytes) {
                finalize();
            }
        };

        connect(client, &QLocalSocket::readyRead, client, readAvailable);
        connect(client, &QLocalSocket::disconnected, client, [finalize]() {
            finalize();
        });

        if (client->bytesAvailable() > 0) {
            readAvailable();
        }
        if (!(*processed) && client->state() == QLocalSocket::UnconnectedState) {
            finalize();
        }
    }
}

void SingleInstanceGuard::processPayload(const QByteArray &raw)
{
    const qsizetype nl = raw.indexOf('\n');
    const QByteArray line = (nl >= 0) ? raw.left(nl) : raw;
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) {
        emit raiseWindowRequested();
        return;
    }

    const QJsonObject obj = doc.object();
    const QString type = obj.value(QStringLiteral("type")).toString();
    const QString payload = obj.value(QStringLiteral("payload")).toString().trimmed();

    if (type == QLatin1String("url") && !payload.isEmpty()) {
        emit externalUrlReceived(payload);
    } else if (type == QLatin1String("zip") && !payload.isEmpty()) {
        emit externalZipReceived(payload);
    } else {
        emit raiseWindowRequested();
    }
}
