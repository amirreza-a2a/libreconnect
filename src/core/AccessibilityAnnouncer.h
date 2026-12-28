#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

class AccessibilityAnnouncer : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString lastAnnouncement READ lastAnnouncement NOTIFY announcedChanged)
    Q_PROPERTY(int announcementCount READ announcementCount NOTIFY announcedChanged)
    Q_PROPERTY(int minIntervalMs READ minIntervalMs WRITE setMinIntervalMs NOTIFY minIntervalMsChanged)
    Q_PROPERTY(QObject *liveRegionTarget READ liveRegionTarget WRITE setLiveRegionTarget NOTIFY liveRegionTargetChanged)

public:
    explicit AccessibilityAnnouncer(QObject *parent = nullptr);

    QString lastAnnouncement() const { return m_lastAnnouncement; }
    int announcementCount() const { return m_announcementCount; }
    int minIntervalMs() const { return m_minIntervalMs; }
    void setMinIntervalMs(int ms);

    QObject *liveRegionTarget() const { return m_liveRegionTarget.data(); }
    void setLiveRegionTarget(QObject *target);

    Q_INVOKABLE bool isScreenReaderActive() const;
    Q_INVOKABLE void announce(const QString &message, bool assertive = false, QObject *target = nullptr);
    Q_INVOKABLE void announcePolite(const QString &message, QObject *target = nullptr);
    Q_INVOKABLE void announceAssertive(const QString &message, QObject *target = nullptr);
    Q_INVOKABLE QString formatDurationSpoken(double seconds) const;
    Q_INVOKABLE QString formatTimePositionSpoken(double positionSec, double durationSec) const;

    // Focus introspection helpers for guarding single-key player shortcuts
    Q_INVOKABLE bool itemConsumesTextInput(QObject *item) const;
    Q_INVOKABLE bool itemConsumesSpaceKey(QObject *item) const;
    Q_INVOKABLE bool itemConsumesArrowKeys(QObject *item) const;

signals:
    void announced(const QString &message, bool assertive);
    void announcedChanged();
    void minIntervalMsChanged();
    void liveRegionTargetChanged();

private:
    QObject *resolveTarget(QObject *explicitTarget) const;

    QString m_lastAnnouncement;
    int m_announcementCount = 0;
    int m_minIntervalMs = 250;
    QElapsedTimer m_lastTimer;
    QPointer<QObject> m_liveRegionTarget;
};
