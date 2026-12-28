#include "AccessibilityAnnouncer.h"

#include <QAccessible>
#include <QGuiApplication>
#include <QVariant>
#include <QWindow>

#include <algorithm>
#include <cmath>

AccessibilityAnnouncer::AccessibilityAnnouncer(QObject *parent)
    : QObject(parent)
{
}

void AccessibilityAnnouncer::setMinIntervalMs(int ms)
{
    const int clamped = std::clamp(ms, 0, 10000);
    if (m_minIntervalMs == clamped) {
        return;
    }
    m_minIntervalMs = clamped;
    emit minIntervalMsChanged();
}

void AccessibilityAnnouncer::setLiveRegionTarget(QObject *target)
{
    if (m_liveRegionTarget.data() == target) {
        return;
    }
    m_liveRegionTarget = target;
    emit liveRegionTargetChanged();
}

bool AccessibilityAnnouncer::isScreenReaderActive() const
{
    return QAccessible::isActive();
}

QObject *AccessibilityAnnouncer::resolveTarget(QObject *explicitTarget) const
{
    if (explicitTarget) {
        return explicitTarget;
    }
    if (m_liveRegionTarget) {
        return m_liveRegionTarget.data();
    }
    if (QObject *focused = QGuiApplication::focusObject()) {
        return focused;
    }
    if (QWindow *win = QGuiApplication::focusWindow()) {
        return win;
    }
    const QWindowList windows = QGuiApplication::topLevelWindows();
    for (QWindow *w : windows) {
        if (w && w->isVisible()) {
            return w;
        }
    }
    return nullptr;
}

void AccessibilityAnnouncer::announce(const QString &message, bool assertive, QObject *target)
{
    const QString cleaned = message.simplified();
    if (cleaned.isEmpty()) {
        return;
    }

    if (!assertive && m_minIntervalMs > 0 && m_lastTimer.isValid()
        && m_lastTimer.elapsed() < m_minIntervalMs
        && cleaned == m_lastAnnouncement) {
        return;
    }

    m_lastAnnouncement = cleaned;
    ++m_announcementCount;
    m_lastTimer.restart();

    emit announced(cleaned, assertive);
    emit announcedChanged();

    if (QObject *resolved = resolveTarget(target)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QAccessibleAnnouncementEvent ev(resolved, cleaned);
        ev.setPoliteness(assertive ? QAccessible::AnnouncementPoliteness::Assertive
                                   : QAccessible::AnnouncementPoliteness::Polite);
        QAccessible::updateAccessibility(&ev);
#else
        QAccessibleEvent nameEv(resolved, QAccessible::NameChanged);
        QAccessible::updateAccessibility(&nameEv);
        QAccessibleEvent alertEv(resolved, QAccessible::Alert);
        QAccessible::updateAccessibility(&alertEv);
#endif
    }
}

void AccessibilityAnnouncer::announcePolite(const QString &message, QObject *target)
{
    announce(message, false, target);
}

void AccessibilityAnnouncer::announceAssertive(const QString &message, QObject *target)
{
    announce(message, true, target);
}

QString AccessibilityAnnouncer::formatDurationSpoken(double seconds) const
{
    const qint64 total = std::max<qint64>(0, static_cast<qint64>(std::llround(seconds)));
    const qint64 h = total / 3600;
    const qint64 m = (total % 3600) / 60;
    const qint64 s = total % 60;

    if (h > 0) {
        return tr("%1 hours, %2 minutes, %3 seconds").arg(h).arg(m).arg(s);
    }
    if (m > 0) {
        return tr("%1 minutes, %2 seconds").arg(m).arg(s);
    }
    return tr("%1 seconds").arg(s);
}

QString AccessibilityAnnouncer::formatTimePositionSpoken(double positionSec, double durationSec) const
{
    const QString pos = formatDurationSpoken(positionSec);
    if (durationSec <= 0.0) {
        return pos;
    }
    return tr("%1 of %2").arg(pos, formatDurationSpoken(durationSec));
}

bool AccessibilityAnnouncer::itemConsumesTextInput(QObject *item) const
{
    if (!item) {
        return false;
    }
    if (item->property("consumesTextInput").toBool()) {
        return true;
    }
    if (item->inherits("QQuickTextInput") || item->inherits("QQuickTextEdit")) {
        return !item->property("readOnly").toBool();
    }
    if (item->inherits("QQuickComboBox")) {
        return item->property("editable").toBool();
    }
    return false;
}

bool AccessibilityAnnouncer::itemConsumesSpaceKey(QObject *item) const
{
    if (!item) {
        return false;
    }
    if (itemConsumesTextInput(item)) {
        return true;
    }
    if (item->property("consumesSpaceKey").toBool()) {
        return true;
    }
    return item->inherits("QQuickAbstractButton")
        || item->inherits("QQuickCheckBox")
        || item->inherits("QQuickSwitch")
        || item->inherits("QQuickComboBox");
}

bool AccessibilityAnnouncer::itemConsumesArrowKeys(QObject *item) const
{
    if (!item) {
        return false;
    }
    if (itemConsumesTextInput(item)) {
        return true;
    }
    if (item->property("consumesArrowKeys").toBool()) {
        return true;
    }
    return item->inherits("QQuickSlider")
        || item->inherits("QQuickSpinBox")
        || item->inherits("QQuickListView")
        || item->inherits("QQuickComboBox")
        || item->inherits("QQuickTabBar");
}
