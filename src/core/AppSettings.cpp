#include "AppSettings.h"
#include "FormatUtils.h"

#include <QDir>
#include <QFileInfo>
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

    const int storedVersion = s.value(QStringLiteral("app/settingsVersion"), 0).toInt();
    if (storedVersion < 1) {
        if (!s.contains(QStringLiteral("player/defaultVoiceEnhanceMode"))
            && s.value(QStringLiteral("player/defaultVoiceBoost"), false).toBool()) {
            s.setValue(QStringLiteral("player/defaultVoiceEnhanceMode"), static_cast<int>(VoiceClear));
        }
        s.setValue(QStringLiteral("app/settingsVersion"), kCurrentSettingsVersion);
        s.sync();
    }

    if (s.contains(QStringLiteral("player/defaultVoiceEnhanceMode"))) {
        m_defaultVoiceEnhanceMode = std::clamp(
            s.value(QStringLiteral("player/defaultVoiceEnhanceMode"), static_cast<int>(VoiceOff)).toInt(),
            static_cast<int>(VoiceOff),
            static_cast<int>(VoiceStudio));
    }
    m_deepFilterEnabled = s.value(QStringLiteral("audio/deepFilterEnabled"), false).toBool();
    m_promptMissingPdf = s.value(QStringLiteral("privacy/promptMissingPdf"), true).toBool();
    m_autoRecordLiveSessions = s.value(QStringLiteral("live/autoRecordSessions"), false).toBool();
    const QString storedAsrModel = s.value(
        QStringLiteral("player/tinyAsrModel"),
        s.value(QStringLiteral("playback/tinyAsrModel"), QStringLiteral("en-fa"))).toString().trimmed().toLower();
    m_tinyAsrModel = (storedAsrModel == QStringLiteral("fa")) ? QStringLiteral("fa") : QStringLiteral("en-fa");
    m_showSpeechSubtitles = s.value(
        QStringLiteral("player/showSpeechSubtitles"),
        s.value(QStringLiteral("playback/showSpeechSubtitles"), true)).toBool();
    m_smartSilenceSkip = s.value(QStringLiteral("player/smartSilenceSkip"), false).toBool();
    m_silenceSkipSpeed = std::clamp(s.value(QStringLiteral("player/silenceSkipSpeed"), 2.5).toDouble(), 1.5, 4.0);
    m_silenceSoftJump = s.value(QStringLiteral("player/silenceSoftJump"), false).toBool();

    const QString normLang = normalizeLanguage(s.value(QStringLiteral("ui/language")).toString());
    if (normLang.isEmpty()) {
        m_uiLanguage = QStringLiteral("fa");
        m_languagePromptNeeded = true;
    } else {
        m_uiLanguage = normLang;
        m_languagePromptNeeded = false;
    }

    refreshRememberedPdfCount();
}

QString AppSettings::normalizeLanguage(const QString &raw)
{
    const QString cleaned = raw.trimmed().toLower();
    if (cleaned == QLatin1String("en")
        || cleaned.startsWith(QLatin1String("en_"))
        || cleaned.startsWith(QLatin1String("en-"))) {
        return QStringLiteral("en");
    }
    if (cleaned == QLatin1String("fa")
        || cleaned.startsWith(QLatin1String("fa_"))
        || cleaned.startsWith(QLatin1String("fa-"))) {
        return QStringLiteral("fa");
    }
    return QString();
}

void AppSettings::saveBookmarksList(const QString &key, const QVariantList &list)
{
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
    setDefaultVoiceEnhanceMode(boost ? static_cast<int>(VoiceClear) : static_cast<int>(VoiceOff));
}

void AppSettings::setDefaultVoiceEnhanceMode(int mode)
{
    const int clamped = std::clamp(mode, static_cast<int>(VoiceOff), static_cast<int>(VoiceStudio));
    if (m_defaultVoiceEnhanceMode == clamped) {
        return;
    }
    const bool wasBoost = (m_defaultVoiceEnhanceMode > VoiceOff);
    m_defaultVoiceEnhanceMode = clamped;
    const bool isBoost = (m_defaultVoiceEnhanceMode > VoiceOff);
    QSettings s;
    s.setValue(QStringLiteral("player/defaultVoiceEnhanceMode"), m_defaultVoiceEnhanceMode);
    s.setValue(QStringLiteral("player/defaultVoiceBoost"), isBoost);
    s.sync();
    emit defaultVoiceEnhanceModeChanged();
    if (wasBoost != isBoost) {
        emit defaultVoiceBoostChanged();
    }
}

void AppSettings::setSmartSilenceSkip(bool enabled)
{
    if (m_smartSilenceSkip == enabled) {
        return;
    }
    m_smartSilenceSkip = enabled;
    QSettings s;
    s.setValue(QStringLiteral("player/smartSilenceSkip"), m_smartSilenceSkip);
    s.sync();
    emit smartSilenceSkipChanged();
}

void AppSettings::setSilenceSkipSpeed(double speed)
{
    const double clamped = std::clamp(speed, 1.5, 4.0);
    if (std::abs(m_silenceSkipSpeed - clamped) < 0.01) {
        return;
    }
    m_silenceSkipSpeed = clamped;
    QSettings s;
    s.setValue(QStringLiteral("player/silenceSkipSpeed"), m_silenceSkipSpeed);
    s.sync();
    emit silenceSkipSpeedChanged();
}

void AppSettings::setSilenceSoftJump(bool enabled)
{
    if (m_silenceSoftJump == enabled) {
        return;
    }
    m_silenceSoftJump = enabled;
    QSettings s;
    s.setValue(QStringLiteral("player/silenceSoftJump"), m_silenceSoftJump);
    s.sync();
    emit silenceSoftJumpChanged();
}

void AppSettings::setDeepFilterEnabled(bool enabled)
{
    if (m_deepFilterEnabled == enabled) {
        return;
    }
    m_deepFilterEnabled = enabled;
    QSettings s;
    s.setValue(QStringLiteral("app/settingsVersion"), kCurrentSettingsVersion);
    s.setValue(QStringLiteral("audio/deepFilterEnabled"), m_deepFilterEnabled);
    s.sync();
    emit deepFilterEnabledChanged();
}

QString AppSettings::voiceEnhanceModeLabel(int mode) const
{
    switch (std::clamp(mode, static_cast<int>(VoiceOff), static_cast<int>(VoiceStudio))) {
    case VoiceClear:
        return tr("Clear");
    case VoiceStudio:
        return tr("Studio");
    case VoiceOff:
    default:
        return tr("Off");
    }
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

void AppSettings::setAutoRecordLiveSessions(bool enabled)
{
    if (m_autoRecordLiveSessions == enabled) {
        return;
    }
    m_autoRecordLiveSessions = enabled;
    QSettings s;
    s.setValue(QStringLiteral("live/autoRecordSessions"), m_autoRecordLiveSessions);
    s.sync();
    emit autoRecordLiveSessionsChanged();
}

void AppSettings::setUiLanguage(const QString &lang)
{
    const QString norm = normalizeLanguage(lang);
    if (norm.isEmpty()) {
        return;
    }
    if (m_uiLanguage == norm && !m_languagePromptNeeded) {
        return;
    }
    m_uiLanguage = norm;
    m_languagePromptNeeded = false;
    QSettings s;
    s.setValue(QStringLiteral("ui/language"), m_uiLanguage);
    s.sync();
    emit uiLanguageChanged();
}

void AppSettings::selectInitialLanguage(const QString &lang)
{
    const QString norm = normalizeLanguage(lang);
    setUiLanguage(norm.isEmpty() ? QStringLiteral("fa") : norm);
}

void AppSettings::refreshRememberedPdfCount()
{
    QSettings s;
    s.beginGroup(QStringLiteral("pdfMappings"));
    const int count = static_cast<int>(s.childKeys().size());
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
    const bool chatChanged = (m_chatPanelVisible != true);
    const bool libChanged = (m_libraryPanelVisible != false);
    const bool speedChanged = (std::abs(m_defaultPlaybackSpeed - 1.0) >= 0.01);
    const bool seekChanged = (m_seekStepSeconds != 10);
    const bool zoomChanged = (m_defaultFollowPdfZoom != true);
    const bool darkChanged = (m_defaultDarkBoard != false);
    const bool voiceChanged = (m_defaultVoiceEnhanceMode != static_cast<int>(VoiceOff));
    const bool boostBoolChanged = (m_defaultVoiceEnhanceMode > VoiceOff);
    const bool deepFilterChanged = (m_deepFilterEnabled != false);
    const bool promptChanged = (m_promptMissingPdf != true);
    const bool autoRecordChanged = (m_autoRecordLiveSessions != false);
    const bool tinyAsrModelChangedFlag = (m_tinyAsrModel != QStringLiteral("en-fa"));
    const bool speechSubsChanged = (m_showSpeechSubtitles != true);
    const bool silenceSkipChanged = (m_smartSilenceSkip != false);
    const bool silenceSpeedChanged = (std::abs(m_silenceSkipSpeed - 2.5) >= 0.01);
    const bool silenceSoftJumpChangedFlag = (m_silenceSoftJump != false);

    m_chatPanelVisible = true;
    m_libraryPanelVisible = false;
    m_defaultPlaybackSpeed = 1.0;
    m_seekStepSeconds = 10;
    m_defaultFollowPdfZoom = true;
    m_defaultDarkBoard = false;
    m_defaultVoiceEnhanceMode = static_cast<int>(VoiceOff);
    m_deepFilterEnabled = false;
    m_promptMissingPdf = true;
    m_autoRecordLiveSessions = false;
    m_tinyAsrModel = QStringLiteral("en-fa");
    m_showSpeechSubtitles = true;
    m_smartSilenceSkip = false;
    m_silenceSkipSpeed = 2.5;
    m_silenceSoftJump = false;

    QSettings s;
    s.setValue(QStringLiteral("ui/chatPanelVisible"), m_chatPanelVisible);
    s.setValue(QStringLiteral("ui/libraryPanelVisible"), m_libraryPanelVisible);
    s.setValue(QStringLiteral("player/defaultSpeed"), m_defaultPlaybackSpeed);
    s.setValue(QStringLiteral("player/seekStepSeconds"), m_seekStepSeconds);
    s.setValue(QStringLiteral("player/defaultFollowPdfZoom"), m_defaultFollowPdfZoom);
    s.setValue(QStringLiteral("player/defaultDarkBoard"), m_defaultDarkBoard);
    s.setValue(QStringLiteral("player/defaultVoiceEnhanceMode"), m_defaultVoiceEnhanceMode);
    s.setValue(QStringLiteral("player/defaultVoiceBoost"), false);
    s.setValue(QStringLiteral("app/settingsVersion"), kCurrentSettingsVersion);
    s.setValue(QStringLiteral("audio/deepFilterEnabled"), m_deepFilterEnabled);
    s.setValue(QStringLiteral("privacy/promptMissingPdf"), m_promptMissingPdf);
    s.setValue(QStringLiteral("live/autoRecordSessions"), m_autoRecordLiveSessions);
    s.setValue(QStringLiteral("player/tinyAsrModel"), m_tinyAsrModel);
    s.setValue(QStringLiteral("player/showSpeechSubtitles"), m_showSpeechSubtitles);
    s.setValue(QStringLiteral("player/smartSilenceSkip"), m_smartSilenceSkip);
    s.setValue(QStringLiteral("player/silenceSkipSpeed"), m_silenceSkipSpeed);
    s.setValue(QStringLiteral("player/silenceSoftJump"), m_silenceSoftJump);
    s.remove(QStringLiteral("playback/tinyAsrModel"));
    s.remove(QStringLiteral("playback/showSpeechSubtitles"));
    s.sync();

    if (chatChanged) {
        emit chatPanelVisibleChanged();
    }
    if (libChanged) {
        emit libraryPanelVisibleChanged();
    }
    if (speedChanged) {
        emit defaultPlaybackSpeedChanged();
    }
    if (seekChanged) {
        emit seekStepSecondsChanged();
    }
    if (zoomChanged) {
        emit defaultFollowPdfZoomChanged();
    }
    if (darkChanged) {
        emit defaultDarkBoardChanged();
    }
    if (voiceChanged) {
        emit defaultVoiceEnhanceModeChanged();
    }
    if (boostBoolChanged) {
        emit defaultVoiceBoostChanged();
    }
    if (deepFilterChanged) {
        emit deepFilterEnabledChanged();
    }
    if (promptChanged) {
        emit promptMissingPdfChanged();
    }
    if (autoRecordChanged) {
        emit autoRecordLiveSessionsChanged();
    }
    if (tinyAsrModelChangedFlag) {
        emit tinyAsrModelChanged();
    }
    if (speechSubsChanged) {
        emit showSpeechSubtitlesChanged();
    }
    if (silenceSkipChanged) {
        emit smartSilenceSkipChanged();
    }
    if (silenceSpeedChanged) {
        emit silenceSkipSpeedChanged();
    }
    if (silenceSoftJumpChangedFlag) {
        emit silenceSoftJumpChanged();
    }
}

void AppSettings::saveResumePosition(const QString &zipPath, double positionSec, double durationSec)
{
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(zipPath);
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
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(zipPath);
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
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(zipPath);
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
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(zipPath);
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
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(zipPath);
    if (key.isEmpty()) {
        return {};
    }
    timeSec = std::isfinite(timeSec) ? std::max(0.0, timeSec) : 0.0;

    QVariantList list = loadBookmarks(zipPath);

    // Avoid duplicate bookmark within 2 seconds
    for (const QVariant &v : list) {
        if (std::abs(v.toMap().value(QStringLiteral("timeSec")).toDouble() - timeSec) < 2.0) {
            return list;
        }
    }

    const QString cleanLabel = label.trimmed().isEmpty()
                                   ? tr("Bookmark %1").arg(list.size() + 1)
                                   : label.trimmed().left(40);
    QVariantMap item;
    item.insert(QStringLiteral("timeSec"), timeSec);
    item.insert(QStringLiteral("label"), cleanLabel);
    list.push_back(item);

    std::sort(list.begin(), list.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("timeSec")).toDouble()
               < b.toMap().value(QStringLiteral("timeSec")).toDouble();
    });

    saveBookmarksList(key, list);
    return list;
}

QVariantList AppSettings::removeBookmark(const QString &zipPath, int index)
{
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(zipPath);
    if (key.isEmpty()) {
        return {};
    }
    QVariantList list = loadBookmarks(zipPath);
    if (index < 0 || index >= list.size()) {
        return list;
    }
    list.removeAt(index);

    saveBookmarksList(key, list);
    return list;
}

void AppSettings::migrateSessionMetadata(const QString &oldZipPath, const QString &newZipPath)
{
    const QString cleanOld = QDir::cleanPath(oldZipPath.trimmed());
    const QString cleanNew = QDir::cleanPath(newZipPath.trimmed());
    if (cleanOld.isEmpty() || cleanNew.isEmpty() || cleanOld == cleanNew) {
        return;
    }

    const QString oldKey = LibreConnect::FormatUtils::resumeKeyHash(cleanOld);
    const QString newKey = LibreConnect::FormatUtils::resumeKeyHash(cleanNew);
    if (oldKey.isEmpty() || newKey.isEmpty() || oldKey == newKey) {
        return;
    }

    QSettings s;
    s.beginGroup(QStringLiteral("resumePositions"));
    const QString oldPosKey = oldKey + QStringLiteral("_pos");
    const QString oldProgKey = oldKey + QStringLiteral("_prog");
    if (s.contains(oldPosKey)) {
        s.setValue(newKey + QStringLiteral("_pos"), s.value(oldPosKey));
        s.remove(oldPosKey);
    }
    if (s.contains(oldProgKey)) {
        s.setValue(newKey + QStringLiteral("_prog"), s.value(oldProgKey));
        s.remove(oldProgKey);
    }
    s.endGroup();

    s.beginGroup(QStringLiteral("bookmarks"));
    if (s.contains(oldKey)) {
        s.setValue(newKey, s.value(oldKey));
        s.remove(oldKey);
    }
    s.endGroup();

    s.beginGroup(QStringLiteral("pdfMappings"));
    const QStringList pdfKeys = s.childKeys();
    for (const QString &k : pdfKeys) {
        const QString val = s.value(k).toString();
        if (!val.isEmpty() && QDir::cleanPath(val) == cleanOld) {
            s.setValue(k, cleanNew);
        }
    }
    if (s.contains(oldKey)) {
        s.setValue(newKey, s.value(oldKey));
        s.remove(oldKey);
    }
    if (s.contains(cleanOld)) {
        s.setValue(cleanNew, s.value(cleanOld));
        s.remove(cleanOld);
    }
    s.endGroup();

    s.sync();
}

void AppSettings::migrateCourseFolderMetadata(const QString &oldFolderPath, const QString &newFolderPath)
{
    const QString cleanOldDir = QDir::cleanPath(oldFolderPath.trimmed());
    const QString cleanNewDir = QDir::cleanPath(newFolderPath.trimmed());
    if (cleanOldDir.isEmpty() || cleanNewDir.isEmpty() || cleanOldDir == cleanNewDir) {
        return;
    }

    const QDir newDir(cleanNewDir);
    if (newDir.exists()) {
        const QFileInfoList files = newDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
        for (const QFileInfo &fi : files) {
            const QString oldFile = QDir::cleanPath(QDir(cleanOldDir).filePath(fi.fileName()));
            const QString newFile = QDir::cleanPath(fi.absoluteFilePath());
            migrateSessionMetadata(oldFile, newFile);
        }
    }

    const QString oldPrefix = cleanOldDir + QLatin1Char('/');
    QSettings s;
    s.beginGroup(QStringLiteral("pdfMappings"));
    const QStringList pdfKeys = s.childKeys();
    for (const QString &k : pdfKeys) {
        const QString val = QDir::cleanPath(s.value(k).toString());
        if (val.startsWith(oldPrefix)) {
            s.setValue(k, cleanNewDir + QLatin1Char('/') + val.mid(oldPrefix.size()));
        }
    }
    s.endGroup();

    s.sync();
}

void AppSettings::setTinyAsrModel(const QString &modelId)
{
    const QString normalized = (modelId.trimmed().toLower() == QStringLiteral("fa"))
        ? QStringLiteral("fa")
        : QStringLiteral("en-fa");
    if (m_tinyAsrModel == normalized) {
        return;
    }
    m_tinyAsrModel = normalized;
    QSettings s;
    s.setValue(QStringLiteral("player/tinyAsrModel"), m_tinyAsrModel);
    s.sync();
    emit tinyAsrModelChanged();
}

void AppSettings::setShowSpeechSubtitles(bool show)
{
    if (m_showSpeechSubtitles == show) {
        return;
    }
    m_showSpeechSubtitles = show;
    QSettings s;
    s.setValue(QStringLiteral("player/showSpeechSubtitles"), m_showSpeechSubtitles);
    s.sync();
    emit showSpeechSubtitlesChanged();
}
