#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class AppSettings : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool chatPanelVisible READ chatPanelVisible WRITE setChatPanelVisible NOTIFY chatPanelVisibleChanged)
    Q_PROPERTY(bool libraryPanelVisible READ libraryPanelVisible WRITE setLibraryPanelVisible NOTIFY libraryPanelVisibleChanged)
    Q_PROPERTY(double defaultPlaybackSpeed READ defaultPlaybackSpeed WRITE setDefaultPlaybackSpeed NOTIFY defaultPlaybackSpeedChanged)
    Q_PROPERTY(int seekStepSeconds READ seekStepSeconds WRITE setSeekStepSeconds NOTIFY seekStepSecondsChanged)
    Q_PROPERTY(bool defaultFollowPdfZoom READ defaultFollowPdfZoom WRITE setDefaultFollowPdfZoom NOTIFY defaultFollowPdfZoomChanged)
    Q_PROPERTY(bool defaultDarkBoard READ defaultDarkBoard WRITE setDefaultDarkBoard NOTIFY defaultDarkBoardChanged)
    Q_PROPERTY(bool defaultVoiceBoost READ defaultVoiceBoost WRITE setDefaultVoiceBoost NOTIFY defaultVoiceBoostChanged)
    Q_PROPERTY(int defaultVoiceEnhanceMode READ defaultVoiceEnhanceMode WRITE setDefaultVoiceEnhanceMode NOTIFY defaultVoiceEnhanceModeChanged)
    Q_PROPERTY(bool deepFilterEnabled READ deepFilterEnabled WRITE setDeepFilterEnabled NOTIFY deepFilterEnabledChanged)
    Q_PROPERTY(QString tinyAsrModel READ tinyAsrModel WRITE setTinyAsrModel NOTIFY tinyAsrModelChanged)
    Q_PROPERTY(bool showSpeechSubtitles READ showSpeechSubtitles WRITE setShowSpeechSubtitles NOTIFY showSpeechSubtitlesChanged)
    Q_PROPERTY(bool smartSilenceSkip READ smartSilenceSkip WRITE setSmartSilenceSkip NOTIFY smartSilenceSkipChanged)
    Q_PROPERTY(double silenceSkipSpeed READ silenceSkipSpeed WRITE setSilenceSkipSpeed NOTIFY silenceSkipSpeedChanged)
    Q_PROPERTY(bool silenceSoftJump READ silenceSoftJump WRITE setSilenceSoftJump NOTIFY silenceSoftJumpChanged)
    Q_PROPERTY(int settingsVersion READ settingsVersion CONSTANT)
    Q_PROPERTY(bool promptMissingPdf READ promptMissingPdf WRITE setPromptMissingPdf NOTIFY promptMissingPdfChanged)
    Q_PROPERTY(int rememberedPdfCount READ rememberedPdfCount NOTIFY rememberedPdfCountChanged)
    Q_PROPERTY(bool autoRecordLiveSessions READ autoRecordLiveSessions WRITE setAutoRecordLiveSessions NOTIFY autoRecordLiveSessionsChanged)
    Q_PROPERTY(QString uiLanguage READ uiLanguage WRITE setUiLanguage NOTIFY uiLanguageChanged)
    Q_PROPERTY(bool languagePromptNeeded READ languagePromptNeeded NOTIFY uiLanguageChanged)

public:
    enum VoiceEnhanceMode {
        VoiceOff = 0,
        VoiceClear = 1,
        VoiceStudio = 2
    };
    Q_ENUM(VoiceEnhanceMode)

    static constexpr int kCurrentSettingsVersion = 1;

    explicit AppSettings(QObject *parent = nullptr);

    bool chatPanelVisible() const { return m_chatPanelVisible; }
    void setChatPanelVisible(bool visible);

    bool libraryPanelVisible() const { return m_libraryPanelVisible; }
    void setLibraryPanelVisible(bool visible);

    double defaultPlaybackSpeed() const { return m_defaultPlaybackSpeed; }
    void setDefaultPlaybackSpeed(double speed);

    int seekStepSeconds() const { return m_seekStepSeconds; }
    void setSeekStepSeconds(int seconds);

    bool defaultFollowPdfZoom() const { return m_defaultFollowPdfZoom; }
    void setDefaultFollowPdfZoom(bool follow);

    bool defaultDarkBoard() const { return m_defaultDarkBoard; }
    void setDefaultDarkBoard(bool dark);

    bool defaultVoiceBoost() const { return m_defaultVoiceEnhanceMode > VoiceOff; }
    void setDefaultVoiceBoost(bool boost);

    int defaultVoiceEnhanceMode() const { return m_defaultVoiceEnhanceMode; }
    void setDefaultVoiceEnhanceMode(int mode);

    bool deepFilterEnabled() const { return m_deepFilterEnabled; }
    void setDeepFilterEnabled(bool enabled);

    QString tinyAsrModel() const { return m_tinyAsrModel; }
    void setTinyAsrModel(const QString &modelId);

    bool showSpeechSubtitles() const { return m_showSpeechSubtitles; }
    void setShowSpeechSubtitles(bool show);

    bool smartSilenceSkip() const { return m_smartSilenceSkip; }
    void setSmartSilenceSkip(bool enabled);

    double silenceSkipSpeed() const { return m_silenceSkipSpeed; }
    void setSilenceSkipSpeed(double speed);

    bool silenceSoftJump() const { return m_silenceSoftJump; }
    void setSilenceSoftJump(bool enabled);

    Q_INVOKABLE QString voiceEnhanceModeLabel(int mode) const;
    int settingsVersion() const { return kCurrentSettingsVersion; }

    bool promptMissingPdf() const { return m_promptMissingPdf; }
    void setPromptMissingPdf(bool prompt);

    int rememberedPdfCount() const { return m_rememberedPdfCount; }

    bool autoRecordLiveSessions() const { return m_autoRecordLiveSessions; }
    void setAutoRecordLiveSessions(bool enabled);

    QString uiLanguage() const { return m_uiLanguage; }
    void setUiLanguage(const QString &lang);

    bool languagePromptNeeded() const { return m_languagePromptNeeded; }
    Q_INVOKABLE void selectInitialLanguage(const QString &lang);

    static QString normalizeLanguage(const QString &raw);

    Q_INVOKABLE void refreshRememberedPdfCount();
    Q_INVOKABLE void clearRememberedPdfs();
    Q_INVOKABLE void resetToDefaults();

    // Auto-resume & per-recording timestamped bookmarks
    Q_INVOKABLE void saveResumePosition(const QString &zipPath, double positionSec, double durationSec);
    Q_INVOKABLE double loadResumePosition(const QString &zipPath) const;
    Q_INVOKABLE double loadResumeProgress(const QString &zipPath) const;
    Q_INVOKABLE QVariantList loadBookmarks(const QString &zipPath) const;
    Q_INVOKABLE QVariantList addBookmark(const QString &zipPath, double timeSec, const QString &label = QString());
    Q_INVOKABLE QVariantList removeBookmark(const QString &zipPath, int index);

    static void migrateSessionMetadata(const QString &oldZipPath, const QString &newZipPath);
    static void migrateCourseFolderMetadata(const QString &oldFolderPath, const QString &newFolderPath);

signals:
    void chatPanelVisibleChanged();
    void libraryPanelVisibleChanged();
    void defaultPlaybackSpeedChanged();
    void seekStepSecondsChanged();
    void defaultFollowPdfZoomChanged();
    void defaultDarkBoardChanged();
    void defaultVoiceBoostChanged();
    void defaultVoiceEnhanceModeChanged();
    void deepFilterEnabledChanged();
    void tinyAsrModelChanged();
    void showSpeechSubtitlesChanged();
    void smartSilenceSkipChanged();
    void silenceSkipSpeedChanged();
    void silenceSoftJumpChanged();
    void promptMissingPdfChanged();
    void rememberedPdfCountChanged();
    void resumePositionsChanged();
    void autoRecordLiveSessionsChanged();
    void uiLanguageChanged();

private:
    static void saveBookmarksList(const QString &key, const QVariantList &list);

    bool m_chatPanelVisible = true;
    bool m_libraryPanelVisible = false;
    double m_defaultPlaybackSpeed = 1.0;
    int m_seekStepSeconds = 10;
    bool m_defaultFollowPdfZoom = true;
    bool m_defaultDarkBoard = false;
    int m_defaultVoiceEnhanceMode = VoiceOff;
    bool m_deepFilterEnabled = false;
    QString m_tinyAsrModel = QStringLiteral("en-fa");
    bool m_showSpeechSubtitles = true;
    bool m_smartSilenceSkip = false;
    double m_silenceSkipSpeed = 2.5;
    bool m_silenceSoftJump = false;
    bool m_promptMissingPdf = true;
    int m_rememberedPdfCount = 0;
    bool m_autoRecordLiveSessions = false;
    QString m_uiLanguage = QStringLiteral("fa");
    bool m_languagePromptNeeded = true;
};
