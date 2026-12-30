#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

#include "SrtSubtitleWriter.h"
#include "TimelineEngine.h"
#include "TinyAsrManager.h"
#include "TranscriptModel.h"

class TranscriptEngine : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool transcribing READ transcribing NOTIFY stateChanged)
    Q_PROPERTY(bool hasTranscript READ hasTranscript NOTIFY stateChanged)
    Q_PROPERTY(bool loadedFromCache READ loadedFromCache NOTIFY stateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(double realtimeFactor READ realtimeFactor NOTIFY progressChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY progressChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)
    Q_PROPERTY(QString activeModelId READ activeModelId NOTIFY stateChanged)
    Q_PROPERTY(TranscriptModel *model READ model CONSTANT)

public:
    explicit TranscriptEngine(QObject *parent = nullptr);
    ~TranscriptEngine() override;

    bool transcribing() const { return m_transcribing; }
    bool hasTranscript() const { return m_model.wordCount() > 0; }
    bool loadedFromCache() const { return m_loadedFromCache; }
    double progress() const { return m_progress; }
    double realtimeFactor() const { return m_realtimeFactor; }
    QString statusText() const { return m_statusText; }
    QString errorMessage() const { return m_errorMessage; }
    QString activeModelId() const { return m_activeModelId; }
    TranscriptModel *model() { return &m_model; }
    const TranscriptModel *model() const { return &m_model; }

    Q_INVOKABLE void loadSession(TimelineEngine *timeline, const QString &modelId = QStringLiteral("en-fa"));
    Q_INVOKABLE void startTranscription(TimelineEngine *timeline,
                                        TinyAsrManager *asrManager,
                                        const QString &modelId = QString());
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearTranscript();
    Q_INVOKABLE void clearCacheForSession(TimelineEngine *timeline, const QString &modelId = QString());
    Q_INVOKABLE bool migrateCacheForSession(const QString &oldArchivePath, const QString &newArchivePath);
    Q_INVOKABLE bool writeSpeechSrtTo(const QString &srtPath, double totalDuration = 0.0) const;

    static QVector<LibreConnect::TranscriptWord> parseTinyAsrWordsJson(
        const QByteArray &jsonBytes,
        double timeOffsetSec,
        bool &pendingParagraphBreak);

    static QString buildContextHint(const QString &archiveName,
                                    const QVector<LibreConnect::ChatEntry> &chatEntries);

    static QString cacheFilePathFor(const QString &archivePath,
                                    const QString &modelId,
                                    const QString &overrideCacheDir = QString());

    static bool saveCacheFile(const QString &cachePath,
                              const QString &modelId,
                              const QVector<LibreConnect::TranscriptWord> &words);

    // Cache format version 2 invalidates legacy v1 transcripts decoded without
    // PTS-preserving silence padding (aresample=async=1:first_pts=0).
    static constexpr int kCacheFormatVersion = 2;

    static QStringList buildFfmpegDecodeArgs(const QString &inputPath);

    static bool loadCacheFile(const QString &cachePath,
                              QString *modelIdOut,
                              QVector<LibreConnect::TranscriptWord> *wordsOut);

    static bool hasCachedTranscript(const QString &archivePath,
                                    const QString &modelId,
                                    const QString &overrideCacheDir = QString());

    static bool migrateCacheFiles(const QString &oldArchivePath,
                                  const QString &newArchivePath,
                                  const QString &overrideCacheDir = QString());

    void setOverrideCacheDirForTest(const QString &cacheDir);

signals:
    void stateChanged();
    void progressChanged();
    void transcriptionCompleted();
    void transcriptionFailed(const QString &message);

private:
    void cancelInternal(bool emitSignals);

    TranscriptModel m_model;
    QThread *m_worker = nullptr;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_cancelToken;
    quint64 m_jobGeneration = 0;

    bool m_transcribing = false;
    bool m_loadedFromCache = false;
    double m_progress = 0.0;
    double m_realtimeFactor = 0.0;
    QString m_statusText;
    QString m_errorMessage;
    QString m_activeModelId = QStringLiteral("en-fa");
    QString m_overrideCacheDir;
};
