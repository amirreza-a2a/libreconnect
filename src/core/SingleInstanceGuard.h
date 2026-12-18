#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

class SingleInstanceGuard : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Managed by main()")

public:
    explicit SingleInstanceGuard(QObject *parent = nullptr,
                                 const QString &serverNameOverride = QString());
    ~SingleInstanceGuard() override;

    // Attempts to forward an incoming URL, ZIP path, or raise command to an already-running
    // LibreConnect instance for the same OS user.
    // Returns true if an existing instance accepted the message (caller should exit 0).
    // Returns false if this process became the primary instance and started listening.
    bool tryActivateExisting(const QString &payloadArg);

    QString serverName() const { return m_serverName; }

signals:
    void externalUrlReceived(const QString &url);
    void externalZipReceived(const QString &zipPath);
    void raiseWindowRequested();

private:
    static QString buildPerUserServerName();
    void handleNewConnection();
    void processPayload(const QByteArray &raw);

    QString m_serverName;
    QLocalServer m_server;
};
