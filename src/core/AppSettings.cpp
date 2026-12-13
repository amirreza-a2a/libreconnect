#include "AppSettings.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

AppSettings::AppSettings(QObject *parent)
    : QObject(parent)
{
    QSettings s;
    m_chatPanelVisible = s.value(QStringLiteral("ui/chatPanelVisible"), true).toBool();
    m_libraryPanelVisible = s.value(QStringLiteral("ui/libraryPanelVisible"), false).toBool();
    m_defaultPlaybackSpeed = std::clamp(s.value(QStringLiteral("player/defaultSpeed"), 1.0).toDouble(), 0.5, 3.0);
    m_seekStepSeconds = std::clamp(s.value(QStringLiteral("player/seekStepSeconds"), 10).toInt(), 1, 120);
    m_defaultFollowPdfZoom = s.value(QStringLiteral("player/defaultFollowPdfZoom"), true).toBool();
    m_defaultDarkBoard = s.value(QStringLiteral("player/defaultDarkBoard"), false).toBool();
    m_defaultVoiceBoost = s.value(QStringLiteral("player/defaultVoiceBoost"), false).toBool();
    m_promptMissingPdf = s.value(QStringLiteral("privacy/promptMissingPdf"), true).toBool();
    refreshRememberedPdfCount();
}

QString AppSettings::fileKey(const QString &zipPath)
{
    const QString clean = QDir::cleanPath(zipPath.trimmed());
    if (clean.isEmpty()) {
        return {};
    }
    return QString::fromLatin1(QCryptographicHash::hash(clean.toUtf8(), QCryptographicHash::Sha1).toHex());
}

void AppSettings::setChatPanelVisible(bool visible)
{
    if (m_chatPanelVisible == visible) {
        return;
    }
    m_chatPanelVisible = visible;
    QSettings s;
    s.setValue(QStringLiteral("ui/chatPanelVisible"), m_chatPanelVisible);
    s.sync();
    emit chatPanelVisibleChanged();
}

void AppSettings::setLibraryPanelVisible(bool visible)
{
    if (m_libraryPanelVisible == visible) {
        return;
    }
    m_libraryPanelVisible = visible;
    QSettings s;
    s.setValue(QStringLiteral("ui/libraryPanelVisible"), m_libraryPanelVisible);
    s.sync();
    emit libraryPanelVisibleChanged();
}

void AppSettings::setDefaultPlaybackSpeed(double speed)
{
    const double clamped = std::clamp(speed, 0.5, 3.0);
    if (std::abs(m_defaultPlaybackSpeed - clamped) < 0.01) {
        return;
    }
    m_defaultPlaybackSpeed = clamped;
    QSettings s;
    s.setValue(QStringLiteral("player/defaultSpeed"), m_defaultPlaybackSpeed);
    s.sync();
    emit defaultPlaybackSpeedChanged();
}

void AppSettings::setSeekStepSeconds(int seconds)
{
    const int clamped = std::clamp(seconds, 1, 120);
    if (m_seekStepSeconds == clamped) {
        return;
    }
    m_seekStepSeconds = clamped;
    QSettings s;
    s.setValue(QStringLiteral("player/seekStepSeconds"), m_seekStepSeconds);
    s.sync();
    emit seekStepSecondsChanged();
}

void AppSettings::setDefaultFollowPdfZoom(bool follow)
{
    if (m_defaultFollowPdfZoom == follow) {
        return;
    }
    m_defaultFollowPdfZoom = follow;
    QSettings s;
    s.setValue(QStringLiteral("player/defaultFollowPdfZoom"), m_defaultFollowPdfZoom);
    s.sync();
    emit defaultFollowPdfZoomChanged();
}

void AppSettings::setDefaultDarkBoard(bool dark)
{
    if (m_defaultDarkBoard == dark) {
        return;
    }
    m_defaultDarkBoard = dark;
    QSettings s;
    s.setValue(QStringLiteral("player/defaultDarkBoard"), m_defaultDarkBoard);
    s.sync();
    emit defaultDarkBoardChanged();
}

void AppSettings::setDefaultVoiceBoost(bool boost)
{
    if (m_defaultVoiceBoost == boost) {
        return;
    }
    m_defaultVoiceBoost = boost;
    QSettings s;
    s.setValue(QStringLiteral("player/defaultVoiceBoost"), m_defaultVoiceBoost);
    s.sync();
    emit defaultVoiceBoostChanged();
}

void AppSettings::setPromptMissingPdf(bool prompt)
{
    if (m_promptMissingPdf == prompt) {
        return;
    }
    m_promptMissingPdf = prompt;
    QSettings s;
    s.setValue(QStringLiteral("privacy/promptMissingPdf"), m_promptMissingPdf);
    s.sync();
    emit promptMissingPdfChanged();
}

void AppSettings::refreshRememberedPdfCount()
{
    QSettings s;
    s.beginGroup(QStringLiteral("pdfMappings"));
    const int count = s.childKeys().size();
    s.endGroup();
    if (m_rememberedPdfCount != count) {
        m_rememberedPdfCount = count;
        emit rememberedPdfCountChanged();
    }
}

void AppSettings::clearRememberedPdfs()
{
    QSettings s;
    s.remove(QStringLiteral("pdfMappings"));
    s.sync();
    refreshRememberedPdfCount();
}

void AppSettings::resetToDefaults()
{
    setChatPanelVisible(true);
    setLibraryPanelVisible(false);
    setDefaultPlaybackSpeed(1.0);
    setSeekStepSeconds(10);
    setDefaultFollowPdfZoom(true);
    setDefaultDarkBoard(false);
    setDefaultVoiceBoost(false);
    setPromptMissingPdf(true);
}

void AppSettings::saveResumePosition(const QString &zipPath, double positionSec, double durationSec)
{
    const QString key = fileKey(zipPath);
    if (key.isEmpty() || durationSec <= 1.0) {
        return;
    }
    const double clampedPos = std::clamp(positionSec, 0.0, durationSec);
    const double progress = std::clamp(clampedPos / durationSec, 0.0, 1.0);

    QSettings s;
    s.beginGroup(QStringLiteral("resumePositions"));
    s.setValue(key + QStringLiteral("_pos"), clampedPos);
    s.setValue(key + QStringLiteral("_prog"), progress);
    s.endGroup();
    s.sync();
    emit resumePositionsChanged();
}

double AppSettings::loadResumePosition(const QString &zipPath) const
{
    const QString key = fileKey(zipPath);
    if (key.isEmpty()) {
        return 0.0;
    }
    QSettings s;
    s.beginGroup(QStringLiteral("resumePositions"));
    const double pos = s.value(key + QStringLiteral("_pos"), 0.0).toDouble();
    s.endGroup();
    return std::max(0.0, pos);
}

double AppSettings::loadResumeProgress(const QString &zipPath) const
{
    const QString key = fileKey(zipPath);
    if (key.isEmpty()) {
        return 0.0;
    }
    QSettings s;
    s.beginGroup(QStringLiteral("resumePositions"));
    const double prog = s.value(key + QStringLiteral("_prog"), 0.0).toDouble();
    s.endGroup();
    return std::clamp(prog, 0.0, 1.0);
}

QVariantList AppSettings::loadBookmarks(const QString &zipPath) const
{
    const QString key = fileKey(zipPath);
    if (key.isEmpty()) {
        return {};
    }
    QSettings s;
    s.beginGroup(QStringLiteral("bookmarks"));
    const QByteArray raw = s.value(key).toByteArray();
    s.endGroup();
    if (raw.isEmpty()) {
        return {};
    }

    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (!doc.isArray()) {
        return {};
    }
    QVariantList out;
    for (const QJsonValue &v : doc.array()) {
        const QJsonObject obj = v.toObject();
        QVariantMap m;
        m.insert(QStringLiteral("timeSec"), obj.value(QStringLiteral("timeSec")).toDouble());
        m.insert(QStringLiteral("label"), obj.value(QStringLiteral("label")).toString());
        out.push_back(m);
    }
    return out;
}

QVariantList AppSettings::addBookmark(const QString &zipPath, double timeSec, const QString &label)
{
    const QString key = fileKey(zipPath);
    if (key.isEmpty()) {
        return {};
    }
    QVariantList list = loadBookmarks(zipPath);

    // Avoid duplicate bookmark within 2 seconds
    for (const QVariant &v : list) {
        if (std::abs(v.toMap().value(QStringLiteral("timeSec")).toDouble() - timeSec) < 2.0) {
            return list;
        }
    }

    const QString cleanLabel = label.trimmed().isEmpty()
                                   ? tr("نشانک %1").arg(list.size() + 1)
                                   : label.trimmed().left(40);
    QVariantMap item;
    item.insert(QStringLiteral("timeSec"), std::max(0.0, timeSec));
    item.insert(QStringLiteral("label"), cleanLabel);
    list.push_back(item);

    std::sort(list.begin(), list.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("timeSec")).toDouble()
               < b.toMap().value(QStringLiteral("timeSec")).toDouble();
    });

    QJsonArray arr;
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        QJsonObject obj;
        obj.insert(QStringLiteral("timeSec"), m.value(QStringLiteral("timeSec")).toDouble());
        obj.insert(QStringLiteral("label"), m.value(QStringLiteral("label")).toString());
        arr.push_back(obj);
    }

    QSettings s;
    s.beginGroup(QStringLiteral("bookmarks"));
    s.setValue(key, QJsonDocument(arr).toJson(QJsonDocument::Compact));
    s.endGroup();
    s.sync();
    return list;
}

QVariantList AppSettings::removeBookmark(const QString &zipPath, int index)
{
    const QString key = fileKey(zipPath);
    if (key.isEmpty()) {
        return {};
    }
    QVariantList list = loadBookmarks(zipPath);
    if (index < 0 || index >= list.size()) {
        return list;
    }
    list.removeAt(index);

    QJsonArray arr;
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        QJsonObject obj;
        obj.insert(QStringLiteral("timeSec"), m.value(QStringLiteral("timeSec")).toDouble());
        obj.insert(QStringLiteral("label"), m.value(QStringLiteral("label")).toString());
        arr.push_back(obj);
    }

    QSettings s;
    s.beginGroup(QStringLiteral("bookmarks"));
    s.setValue(key, QJsonDocument(arr).toJson(QJsonDocument::Compact));
    s.endGroup();
    s.sync();
    return list;
}
