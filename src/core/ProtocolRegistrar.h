#pragma once

#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

class ProtocolRegistrar : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool supported READ supported CONSTANT)
    Q_PROPERTY(bool registered READ registered NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY statusChanged)

public:
    explicit ProtocolRegistrar(QObject *parent = nullptr);

    bool supported() const;
    bool registered() const { return m_registered; }
    QString statusText() const { return m_statusText; }
    QString lastError() const { return m_lastError; }

    Q_INVOKABLE void refreshStatus();
    Q_INVOKABLE bool registerHandler();
    Q_INVOKABLE bool unregisterHandler();

signals:
    void statusChanged();

private:
    bool m_registered = false;
    QString m_statusText;
    QString m_lastError;
};
