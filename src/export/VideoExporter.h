#pragma once

#include <QObject>
#include <QString>
#include <QThread>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

#include "TimelineEngine.h"
#include "TranscriptEngine.h"

class VideoExporter : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool exporting READ exporting NOTIFY stateChanged)
    Q_PROPERTY(bool completed READ completed NOTIFY stateChanged)
    Q_PROPERTY(bool ffmpegAvailable READ ffmpegAvailable CONSTANT)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString stageText READ stageText NOTIFY progressChanged)
    Q_PROPERTY(QString speedText READ speedText NOTIFY progressChanged)
    Q_PROPERTY(QString etaText READ etaText NOTIFY progressChanged)
    Q_PROPERTY(QString outputFilePath READ outputFilePath NOTIFY stateChanged)
    Q_PROPERTY(QString outputSizeText READ outputSizeText NOTIFY stateChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)
    Q_PROPERTY(QString deepFilterCliPath READ deepFilterCliPath WRITE setDeepFilterCliPath NOTIFY deepFilterChanged)
    Q_PROPERTY(bool deepFilterEnabled READ deepFilterEnabled WRITE setDeepFilterEnabled NOTIFY deepFilterChanged)

public:
    explicit VideoExporter(QObject *parent = nullptr);
    ~VideoExporter() override;

    bool exporting() const { return m_exporting; }
    bool completed() const { return m_completed; }
    bool ffmpegAvailable() const { return !m_ffmpegExecutable.isEmpty(); }
    double progress() const { return m_progress; }
    QString stageText() const { return m_stageText; }
    QString speedText() const { return m_speedText; }
    QString etaText() const { return m_etaText; }
    QString outputFilePath() const { return m_outputFilePath; }
    QString outputSizeText() const { return m_outputSizeText; }
    QString errorMessage() const { return m_errorMessage; }
    QString deepFilterCliPath() const { return m_deepFilterCliPath; }
    void setDeepFilterCliPath(const QString &path);
    bool deepFilterEnabled() const { return m_deepFilterEnabled; }
    void setDeepFilterEnabled(bool enabled);

    Q_INVOKABLE QString suggestOutputPath(TimelineEngine *engine,
                                          const QString &defaultDir,
                                          const QString &presetId) const;
    Q_INVOKABLE void startExport(TimelineEngine *engine,
                                 const QString &outputPathOrUrl,
                                 const QString &presetId,
                                 int voiceEnhanceMode,
                                 bool includeChatSubtitles,
                                 bool darkBoard,
                                 bool followPdfZoom,
                                 bool includeSpeechSubtitles = false,
                                 TranscriptEngine *transcriptEngine = nullptr,
                                 double trimStartSec = 0.0,
                                 double trimEndSec = 0.0,
                                 bool trimSilence = false,
                                 const QString &webcamLayout = QStringLiteral("pip_br"));
    Q_INVOKABLE void cancelExport();
    Q_INVOKABLE QString urlToLocalPath(const QString &pathOrUrl) const;
    Q_INVOKABLE double parseTimestampText(const QString &text) const;
    Q_INVOKABLE QString formatTimestampText(double seconds) const;
    Q_INVOKABLE void resetStatus();
    Q_INVOKABLE void openOutputFolder() const;
    Q_INVOKABLE void openOutputFile() const;

signals:
    void stateChanged();
    void progressChanged();
    void exportCompleted(const QString &filePath);
    void exportFailed(const QString &error);
    void deepFilterChanged();

private:
    static QString findFfmpegExecutable();
    static QString formatBytes(qint64 bytes);
    static QString formatDurationCompact(double seconds);

    void cancelExportInternal(bool emitSignals);

    QString m_ffmpegExecutable;
    QThread *m_worker = nullptr;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_cancelToken;
    quint64 m_jobGeneration = 0;

    bool m_exporting = false;
    bool m_completed = false;
    double m_progress = 0.0;
    QString m_stageText;
    QString m_speedText;
    QString m_etaText;
    QString m_outputFilePath;
    QString m_outputSizeText;
    QString m_errorMessage;
    QString m_deepFilterCliPath;
    bool m_deepFilterEnabled = false;
};
