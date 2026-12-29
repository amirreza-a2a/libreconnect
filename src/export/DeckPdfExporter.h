#pragma once

#include <QObject>
#include <QString>
#include <QThread>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

#include "AppSettings.h"
#include "TimelineEngine.h"

class DeckPdfExporter : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool ffmpegAvailable READ ffmpegAvailable CONSTANT)
    Q_PROPERTY(bool exporting READ exporting NOTIFY stateChanged)
    Q_PROPERTY(bool completed READ completed NOTIFY stateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString stageText READ stageText NOTIFY progressChanged)
    Q_PROPERTY(QString outputFilePath READ outputFilePath NOTIFY stateChanged)
    Q_PROPERTY(QString outputSizeText READ outputSizeText NOTIFY stateChanged)
    Q_PROPERTY(int exportedSlideCount READ exportedSlideCount NOTIFY stateChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)

public:
    explicit DeckPdfExporter(QObject *parent = nullptr);
    ~DeckPdfExporter() override;

    bool ffmpegAvailable() const { return !m_ffmpegExecutable.isEmpty(); }
    bool exporting() const { return m_exporting; }
    bool completed() const { return m_completed; }
    double progress() const { return m_progress; }
    QString stageText() const { return m_stageText; }
    QString outputFilePath() const { return m_outputFilePath; }
    QString outputSizeText() const { return m_outputSizeText; }
    int exportedSlideCount() const { return m_exportedSlideCount; }
    QString errorMessage() const { return m_errorMessage; }

    Q_INVOKABLE QString suggestOutputPath(TimelineEngine *engine, const QString &defaultDir) const;
    Q_INVOKABLE QString urlToLocalPath(const QString &pathOrUrl) const;
    Q_INVOKABLE int countAvailableSlides(TimelineEngine *engine,
                                         AppSettings *appSettings,
                                         const QString &sourceMode) const;

    Q_INVOKABLE void startExport(TimelineEngine *engine,
                                 AppSettings *appSettings,
                                 const QString &outputPathOrUrl,
                                 const QString &sourceMode,
                                 bool includeAnnotations = true,
                                 bool includeHeaderFooter = true,
                                 bool darkBoard = false);

    Q_INVOKABLE void cancelExport();
    Q_INVOKABLE void resetStatus();
    Q_INVOKABLE void openOutputFolder() const;
    Q_INVOKABLE void openOutputFile() const;

    static QString formatBytes(qint64 bytes);
    static QString formatTimestamp(double seconds);

signals:
    void stateChanged();
    void progressChanged();
    void exportFinished(const QString &outputPath, int slideCount);
    void exportFailed(const QString &error);
    void exportCancelled();

private:
    void cancelExportInternal(bool emitSignals);

    QString m_ffmpegExecutable;
    bool m_exporting = false;
    bool m_completed = false;
    double m_progress = 0.0;
    QString m_stageText;
    QString m_outputFilePath;
    QString m_outputSizeText;
    int m_exportedSlideCount = 0;
    QString m_errorMessage;

    quint64 m_jobGeneration = 0;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_cancelToken;
    QThread *m_worker = nullptr;
};
