#pragma once

#include <QImage>
#include <QObject>
#include <QRectF>
#include <QString>
#include <QTemporaryDir>
#include <QThread>
#include <QVariantList>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

#include "AppSettings.h"
#include "DeckSlide.h"
#include "TimelineEngine.h"

class TranscriptModel;
Q_MOC_INCLUDE("TranscriptModel.h")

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
    Q_PROPERTY(QString lastExportedStudyPath READ lastExportedStudyPath NOTIFY stateChanged)

    // Phase 2: Automatic screenshare slide detection & preview state
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanStateChanged)
    Q_PROPERTY(double scanProgress READ scanProgress NOTIFY scanProgressChanged)
    Q_PROPERTY(QString scanStageText READ scanStageText NOTIFY scanProgressChanged)
    Q_PROPERTY(QString scanErrorMessage READ scanErrorMessage NOTIFY scanStateChanged)
    Q_PROPERTY(QVariantList detectedSlides READ detectedSlides NOTIFY detectedSlidesChanged)
    Q_PROPERTY(int selectedDetectedSlideCount READ selectedDetectedSlideCount NOTIFY detectedSlidesChanged)
    Q_PROPERTY(QString scannedArchivePath READ scannedArchivePath NOTIFY detectedSlidesChanged)

    // Interactive slide crop preview state
    Q_PROPERTY(QString cropPreviewUrl READ cropPreviewUrl NOTIFY cropPreviewChanged)
    Q_PROPERTY(bool cropPreviewLoading READ cropPreviewLoading NOTIFY cropPreviewChanged)
    Q_PROPERTY(double cropPreviewTimeSec READ cropPreviewTimeSec NOTIFY cropPreviewChanged)
    Q_PROPERTY(QString cropPreviewError READ cropPreviewError NOTIFY cropPreviewChanged)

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
    QString lastExportedStudyPath() const { return m_lastExportedStudyPath; }
    QString lastExportedArchivePath() const { return m_lastExportedArchivePath; }

    bool scanning() const { return m_scanning; }
    double scanProgress() const { return m_scanProgress; }
    QString scanStageText() const { return m_scanStageText; }
    QString scanErrorMessage() const { return m_scanErrorMessage; }
    QVariantList detectedSlides() const;
    int selectedDetectedSlideCount() const;
    QString scannedArchivePath() const { return m_scannedArchivePath; }

    QString cropPreviewUrl() const { return m_cropPreviewUrl; }
    bool cropPreviewLoading() const { return m_cropPreviewLoading; }
    double cropPreviewTimeSec() const { return m_cropPreviewTimeSec; }
    QString cropPreviewError() const { return m_cropPreviewError; }

    Q_INVOKABLE QString suggestOutputPath(TimelineEngine *engine, const QString &defaultDir) const;
    Q_INVOKABLE QString studyPackPathForPdf(const QString &pdfPathOrUrl) const;
    Q_INVOKABLE QString urlToLocalPath(const QString &pathOrUrl) const;
    Q_INVOKABLE int countAvailableSlides(TimelineEngine *engine,
                                         AppSettings *appSettings,
                                         const QString &sourceMode) const;

    Q_INVOKABLE void loadCropPreviewFrame(TimelineEngine *engine, double timeSec = -1.0);
    Q_INVOKABLE void clearCropPreview();

    Q_INVOKABLE void scanScreenshareSlides(TimelineEngine *engine,
                                           const QString &sensitivity = QStringLiteral("balanced"),
                                           bool deduplicate = true,
                                           double customChangeRatio = -1.0,
                                           double customMinDurationSec = -1.0,
                                           int mergeSmallScrollsMode = -1,
                                           const QRectF &cropRect = QRectF(0.0, 0.0, 1.0, 1.0));
    Q_INVOKABLE void cancelScan();
    Q_INVOKABLE void toggleDetectedSlide(int index);
    Q_INVOKABLE void setAllDetectedSlidesSelected(bool selected);
    Q_INVOKABLE void clearDetectedSlides();

    // Returns the best available slide intervals for aligning a Study Pack with this archive:
    // prefers the exact final pages from the last PDF export (after post-processing), then
    // currently selected auto-detected slides from the last scan.
    QVector<LibreConnect::DeckSlide> slidesForStudyAlignment(const QString &archivePath) const;

    Q_INVOKABLE void startExport(TimelineEngine *engine,
                                 AppSettings *appSettings,
                                 const QString &outputPathOrUrl,
                                 const QString &sourceMode,
                                 bool includeAnnotations = true,
                                 bool includeHeaderFooter = true,
                                 bool darkBoard = false,
                                 const QString &sensitivity = QStringLiteral("balanced"),
                                 bool deduplicate = true,
                                 double customChangeRatio = -1.0,
                                 double customMinDurationSec = -1.0,
                                 int mergeSmallScrollsMode = -1,
                                 const QRectF &cropRect = QRectF(0.0, 0.0, 1.0, 1.0),
                                 const QString &enhancementMode = QStringLiteral("original"),
                                 bool stitchScrollingPages = false,
                                 bool filterNonContentFrames = true,
                                 TranscriptModel *transcriptModel = nullptr,
                                 bool exportStudyMarkdown = false,
                                 bool studyIncludeTimestamps = true,
                                 bool studyIncludeChat = true,
                                 const QString &studyLanguage = QStringLiteral("fa"));

    Q_INVOKABLE void cancelExport();
    Q_INVOKABLE void resetStatus();
    Q_INVOKABLE void openOutputFolder() const;
    Q_INVOKABLE void openOutputFile() const;

    static QString formatBytes(qint64 bytes);
    static QString formatTimestamp(double seconds);
    static QImage applyNormalizedCrop(const QImage &frame, const QRectF &cropRect);

signals:
    void stateChanged();
    void progressChanged();
    void exportFinished(const QString &outputPath, int slideCount);
    void exportFailed(const QString &error);
    void exportCancelled();

    void scanStateChanged();
    void scanProgressChanged();
    void detectedSlidesChanged();
    void scanFinished(int slideCount);
    void scanFailed(const QString &error);
    void scanCancelled();
    void cropPreviewChanged();
    void studySlidesChanged();

private:
    struct DetectedSlideEntry {
        LibreConnect::DeckSlide slide;
        QString thumbnailUrl;
        bool selected = true;
    };

    void cancelExportInternal(bool emitSignals);
    void cancelScanInternal(bool emitSignals);

    QString m_ffmpegExecutable;
    bool m_exporting = false;
    bool m_completed = false;
    double m_progress = 0.0;
    QString m_stageText;
    QString m_outputFilePath;
    QString m_outputSizeText;
    int m_exportedSlideCount = 0;
    QString m_errorMessage;
    QString m_lastExportedArchivePath;
    QVector<LibreConnect::DeckSlide> m_lastExportedSlides;
    QString m_lastExportedStudyPath;

    bool m_scanning = false;
    double m_scanProgress = 0.0;
    QString m_scanStageText;
    QString m_scanErrorMessage;
    QString m_scannedArchivePath;
    QString m_scannedConfigSignature;
    QVector<DetectedSlideEntry> m_detectedEntries;
    std::shared_ptr<QTemporaryDir> m_thumbTempDir;

    quint64 m_jobGeneration = 0;
    quint64 m_scanGeneration = 0;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_cancelToken;
    std::shared_ptr<std::atomic<bool>> m_scanCancelToken;
    QString m_cropPreviewUrl;
    bool m_cropPreviewLoading = false;
    double m_cropPreviewTimeSec = 0.0;
    QString m_cropPreviewError;
    quint64 m_cropPreviewGeneration = 0;
    std::shared_ptr<QTemporaryDir> m_cropPreviewTempDir;
    std::shared_ptr<std::atomic<bool>> m_cropPreviewCancelToken;

    QThread *m_worker = nullptr;
    QThread *m_scanWorker = nullptr;
    QThread *m_cropPreviewWorker = nullptr;
};
