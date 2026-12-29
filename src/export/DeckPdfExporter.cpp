#include "DeckPdfExporter.h"

#include "AppSettings.h"
#include "DeckSlideExtractor.h"
#include "FfmpegLocator.h"
#include "ScreenshareSlideDetector.h"
#include "SlidePostProcessor.h"
#include "ChatModel.h"
#include "TimelineEngine.h"
#include "TimelineModels.h"
#include "TranscriptModel.h"
#include "TranscriptStudyExport.h"
#include "WhiteboardEngine.h"
#include "WhiteboardRenderer.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QMetaObject>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringConverter>
#include <QTextStream>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <system_error>

namespace {

QString detectConfigSignature(const LibreConnect::ScreenshareDetectConfig &cfg)
{
    const QRectF c = LibreConnect::normalizeCropRect(cfg.cropRect);
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9|%10|%11")
        .arg(cfg.changedBlockRatioThreshold, 0, 'f', 4)
        .arg(cfg.minSlideDurationSec, 0, 'f', 2)
        .arg(cfg.deduplicateRevisits ? 1 : 0)
        .arg(cfg.dedupHammingThreshold)
        .arg(cfg.mergeSmallScrolls ? 1 : 0)
        .arg(cfg.maxSmallScrollShiftPx)
        .arg(cfg.blockSadThreshold, 0, 'f', 2)
        .arg(c.x(), 0, 'f', 4)
        .arg(c.y(), 0, 'f', 4)
        .arg(c.width(), 0, 'f', 4)
        .arg(c.height(), 0, 'f', 4);
}

struct DeckPdfJob {
    quint64 generation = 0;
    std::shared_ptr<std::atomic<bool>> cancelToken;
    QString ffmpegExe;
    QString outputPath;
    QString archivePath;
    QString archiveName;
    double totalDuration = 1.0;
    bool exportStudyMarkdown = false;
    QString studyOutputPath;
    bool studyIncludeTimestamps = true;
    bool studyIncludeChat = true;
    QString studyLanguage = QStringLiteral("fa");
    QVector<LibreConnect::TranscriptSegment> transcriptSegments;
    QVector<LibreConnect::ChatEntry> chatMessages;
    bool includeAnnotations = true;
    bool includeHeaderFooter = true;
    bool darkBoard = false;
    bool hasWhiteboard = false;
    bool runAutoDetectInWorker = false;
    LibreConnect::ScreenshareDetectConfig detectConfig;
    LibreConnect::SlidePostProcessOptions postProcessOptions;
    QVector<LibreConnect::DeckSlide> slides;
    QVector<LibreConnect::DeckSlide> extraBookmarkSlides;
    QVector<LibreConnect::MediaSegment> videoSegments;
    LibreConnect::WhiteboardExportSnapshot wbSnapshot;
    std::shared_ptr<QTemporaryDir> sourceTempDir;
};

struct ScreenshareScanJob {
    quint64 generation = 0;
    std::shared_ptr<std::atomic<bool>> cancelToken;
    QString ffmpegExe;
    QString archivePath;
    double totalDuration = 1.0;
    LibreConnect::ScreenshareDetectConfig detectConfig;
    QVector<LibreConnect::MediaSegment> videoSegments;
    std::shared_ptr<QTemporaryDir> sourceTempDir;
};

struct ScannedSlidePayload {
    LibreConnect::DeckSlide slide;
    QString thumbnailUrl;
    bool autoSelected = true;
};

struct CropPreviewJob {
    quint64 generation = 0;
    std::shared_ptr<std::atomic<bool>> cancelToken;
    QString ffmpegExe;
    QString videoPath;
    double segmentOffsetSec = 0.0;
    double timelineTimeSec = 0.0;
    std::shared_ptr<QTemporaryDir> sourceTempDir;
};

void terminateProcessSafely(QProcess &proc)
{
    if (proc.state() == QProcess::NotRunning) {
        return;
    }
    proc.closeWriteChannel();
    proc.terminate();
    if (!proc.waitForFinished(1500)) {
        proc.kill();
        proc.waitForFinished(1500);
    }
}

class ScopedProcess
{
public:
    ScopedProcess() = default;
    ~ScopedProcess() { terminateNow(); }

    ScopedProcess(const ScopedProcess &) = delete;
    ScopedProcess &operator=(const ScopedProcess &) = delete;

    QProcess &process() { return m_process; }
    void terminateNow() { terminateProcessSafely(m_process); }

private:
    QProcess m_process;
};

bool atomicReplaceFile(const QString &sourcePath, const QString &destPath, QString &errorOut)
{
    std::error_code ec;
#ifdef Q_OS_WIN
    const std::filesystem::path src(sourcePath.toStdWString());
    const std::filesystem::path dst(destPath.toStdWString());
#else
    const QByteArray srcEncoded = QFile::encodeName(sourcePath);
    const QByteArray dstEncoded = QFile::encodeName(destPath);
    const std::filesystem::path src(srcEncoded.constData());
    const std::filesystem::path dst(dstEncoded.constData());
#endif
    std::filesystem::rename(src, dst, ec);
    if (ec) {
        errorOut = QString::fromLocal8Bit(ec.message().c_str());
        return false;
    }
    return true;
}

QVector<LibreConnect::DeckSlide> mergeSlidesChronologically(
    const QVector<LibreConnect::DeckSlide> &autoSlides,
    const QVector<LibreConnect::DeckSlide> &bookmarkSlides)
{
    QVector<LibreConnect::DeckSlide> merged;
    merged.reserve(autoSlides.size() + bookmarkSlides.size());
    for (const auto &s : autoSlides) {
        merged.push_back(s);
    }
    for (const auto &bm : bookmarkSlides) {
        bool replaced = false;
        for (auto &existing : merged) {
            if (std::abs(existing.captureSec - bm.captureSec) < 1.5) {
                if (bm.hasCustomTitle && !existing.hasCustomTitle) {
                    existing.title = bm.title;
                    existing.hasCustomTitle = true;
                }
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            merged.push_back(bm);
        }
    }
    std::stable_sort(merged.begin(), merged.end(), [](const LibreConnect::DeckSlide &a, const LibreConnect::DeckSlide &b) {
        return a.captureSec < b.captureSec;
    });
    return merged;
}

QString missingFfmpegMessage()
{
#ifdef Q_OS_WIN
    return DeckPdfExporter::tr("FFmpeg was not found on your system. Install it with: winget install Gyan.FFmpeg — or place ffmpeg.exe on PATH or next to libreconnect.exe.");
#else
    return DeckPdfExporter::tr("FFmpeg was not found on your system. Install it via your package manager (e.g. sudo apt install ffmpeg, sudo dnf install ffmpeg, or sudo pacman -S ffmpeg).");
#endif
}

template <typename CancelFn>
QImage extractVideoFrameViaFfmpeg(const QString &ffmpegExe,
                                  const QString &videoPath,
                                  double offsetSec,
                                  const CancelFn &isCancelled,
                                  bool &cancelledOut,
                                  QString &errorOut,
                                  int maxWidth = 0)
{
    if (ffmpegExe.isEmpty()) {
        errorOut = DeckPdfExporter::tr("FFmpeg is required to capture screen-share frames.");
        return {};
    }
    if (!QFileInfo::exists(videoPath)) {
        errorOut = DeckPdfExporter::tr("Screen-share video segment is missing: %1").arg(QFileInfo(videoPath).fileName());
        return {};
    }

    auto runExtract = [&](bool fastSeek) -> QImage {
        ScopedProcess scoped;
        QProcess &proc = scoped.process();
        const QString seekStr = QString::number(std::max(0.0, offsetSec), 'f', 3);
        QStringList args;
        args << QStringLiteral("-hide_banner")
             << QStringLiteral("-loglevel") << QStringLiteral("error");
        if (fastSeek) {
            args << QStringLiteral("-ss") << seekStr
                 << QStringLiteral("-i") << videoPath;
        } else {
            args << QStringLiteral("-i") << videoPath
                 << QStringLiteral("-ss") << seekStr;
        }
        if (maxWidth > 0) {
            args << QStringLiteral("-vf")
                 << QStringLiteral("scale='min(%1,iw)':-2").arg(maxWidth);
        }
        args << QStringLiteral("-frames:v") << QStringLiteral("1")
             << QStringLiteral("-f") << QStringLiteral("image2pipe")
             << QStringLiteral("-vcodec") << QStringLiteral("png")
             << QStringLiteral("pipe:1");

        proc.start(ffmpegExe, args);
        if (!proc.waitForStarted(8000)) {
            errorOut = DeckPdfExporter::tr("Failed to start FFmpeg: %1").arg(proc.errorString());
            return {};
        }

        QByteArray pngBytes;
        QByteArray errBytes;
        while (proc.state() != QProcess::NotRunning) {
            if (isCancelled()) {
                cancelledOut = true;
                scoped.terminateNow();
                return {};
            }
            proc.waitForReadyRead(100);
            pngBytes.append(proc.readAllStandardOutput());
            errBytes.append(proc.readAllStandardError());
        }
        proc.waitForFinished(3000);
        pngBytes.append(proc.readAllStandardOutput());
        errBytes.append(proc.readAllStandardError());

        if (cancelledOut) {
            return {};
        }
        if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0 && !pngBytes.isEmpty()) {
            QImage img;
            if (img.loadFromData(pngBytes, "PNG") && !img.isNull()) {
                return img;
            }
        }
        if (!errBytes.isEmpty()) {
            errorOut = QString::fromUtf8(errBytes).trimmed().right(240);
        }
        return {};
    };

    // Try fast input seeking first; if keyframe seek lands past EOF on short FLVs, retry accurate seek.
    QImage img = runExtract(true);
    if (img.isNull() && !cancelledOut) {
        img = runExtract(false);
    }
    return img;
}

void paintScreensharePage(QPainter *painter,
                          const QRectF &bounds,
                          const QImage &frame,
                          bool darkBoard)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->fillRect(bounds, darkBoard ? QColor(QStringLiteral("#131922")) : QColor(Qt::white));

    if (!frame.isNull()) {
        const double margin = std::max(8.0, std::min(bounds.width(), bounds.height()) * 0.015);
        const double availW = std::max(1.0, bounds.width() - margin * 2.0);
        const double availH = std::max(1.0, bounds.height() - margin * 2.0);
        const double scale = std::min(availW / frame.width(), availH / frame.height());
        const double drawW = frame.width() * scale;
        const double drawH = frame.height() * scale;
        const QRectF target(bounds.left() + (bounds.width() - drawW) * 0.5,
                            bounds.top() + (bounds.height() - drawH) * 0.5,
                            drawW,
                            drawH);
        painter->drawImage(target, frame);
    }

    painter->restore();
}

void paintSlideFooter(QPainter *painter,
                      const QRectF &footerRect,
                      const QString &title,
                      const QString &timestampText,
                      int pageNum,
                      int totalPages,
                      bool darkBoard)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QColor barBg = darkBoard ? QColor(QStringLiteral("#0f172a")) : QColor(QStringLiteral("#f8fafc"));
    const QColor borderCol = darkBoard ? QColor(QStringLiteral("#1e293b")) : QColor(QStringLiteral("#e2e8f0"));
    const QColor textCol = darkBoard ? QColor(QStringLiteral("#cbd5e1")) : QColor(QStringLiteral("#334155"));
    const QColor mutedCol = darkBoard ? QColor(QStringLiteral("#94a3b8")) : QColor(QStringLiteral("#64748b"));

    painter->fillRect(footerRect, barBg);
    painter->setPen(QPen(borderCol, 1.0));
    painter->drawLine(footerRect.topLeft(), footerRect.topRight());

    const int fontPx = std::max(10, static_cast<int>(std::round(footerRect.height() * 0.44)));
    QFont font = painter->font();
    font.setPixelSize(fontPx);
    painter->setFont(font);
    const QFontMetricsF fm(font);

    const double padX = std::max(16.0, footerRect.width() * 0.02);
    const QString metaRight = QStringLiteral("%1  •  %2 / %3")
                                  .arg(timestampText)
                                  .arg(pageNum)
                                  .arg(totalPages);
    const double metaW = fm.horizontalAdvance(metaRight) + 12.0;

    const QRectF metaRect(footerRect.right() - padX - metaW, footerRect.top(), metaW, footerRect.height());
    painter->setPen(mutedCol);
    painter->drawText(metaRect, Qt::AlignRight | Qt::AlignVCenter, metaRight);

    const double titleMaxW = std::max(60.0, footerRect.width() - padX * 2.0 - metaW - 16.0);
    const QString elidedTitle = fm.elidedText(title, Qt::ElideRight, titleMaxW);
    const QRectF titleRect(footerRect.left() + padX, footerRect.top(), titleMaxW, footerRect.height());
    painter->setPen(textCol);
    painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, elidedTitle);

    painter->restore();
}

} // namespace

DeckPdfExporter::DeckPdfExporter(QObject *parent)
    : QObject(parent)
    , m_ffmpegExecutable(LibreConnect::FfmpegLocator::findFfmpegExecutable())
{
}

DeckPdfExporter::~DeckPdfExporter()
{
    m_alive->store(false, std::memory_order_release);
    cancelExportInternal(false);
    cancelScanInternal(false);
    if (m_cropPreviewCancelToken) {
        m_cropPreviewCancelToken->store(true, std::memory_order_relaxed);
    }
    if (m_worker) {
        m_worker->wait(5000);
        m_worker = nullptr;
    }
    if (m_scanWorker) {
        m_scanWorker->wait(5000);
        m_scanWorker = nullptr;
    }
    if (m_cropPreviewWorker) {
        m_cropPreviewWorker->wait(5000);
        m_cropPreviewWorker = nullptr;
    }
}

QVariantList DeckPdfExporter::detectedSlides() const
{
    QVariantList out;
    out.reserve(m_detectedEntries.size());
    for (int i = 0; i < m_detectedEntries.size(); ++i) {
        const DetectedSlideEntry &entry = m_detectedEntries.at(i);
        QVariantMap row;
        row.insert(QStringLiteral("index"), i);
        row.insert(QStringLiteral("captureSec"), entry.slide.captureSec);
        row.insert(QStringLiteral("timeText"), formatTimestamp(entry.slide.captureSec));
        row.insert(QStringLiteral("title"), entry.slide.title);
        row.insert(QStringLiteral("thumbnailUrl"), entry.thumbnailUrl);
        row.insert(QStringLiteral("selected"), entry.selected);
        out.push_back(row);
    }
    return out;
}

int DeckPdfExporter::selectedDetectedSlideCount() const
{
    int count = 0;
    for (const DetectedSlideEntry &entry : m_detectedEntries) {
        if (entry.selected) {
            ++count;
        }
    }
    return count;
}

QString DeckPdfExporter::formatBytes(qint64 bytes)
{
    QString raw;
    if (bytes < 1024 * 1024) {
        raw = QStringLiteral("%1 KB").arg(QString::number(static_cast<double>(bytes) / 1024.0, 'f', 1));
    } else {
        raw = QStringLiteral("%1 MB").arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 2));
    }
    return QStringLiteral("\u2066%1\u2069").arg(raw);
}

QString DeckPdfExporter::formatTimestamp(double seconds)
{
    const int total = std::max(0, static_cast<int>(std::floor(seconds)));
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h, 2, 10, QLatin1Char('0'))
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

QImage DeckPdfExporter::applyNormalizedCrop(const QImage &frame, const QRectF &cropRect)
{
    if (frame.isNull()) {
        return frame;
    }
    const QRectF norm = LibreConnect::normalizeCropRect(cropRect);
    if (!LibreConnect::hasActiveCropRect(norm)) {
        return frame;
    }
    const int fw = frame.width();
    const int fh = frame.height();
    if (fw < 4 || fh < 4) {
        return frame;
    }
    const int x = std::clamp(static_cast<int>(std::round(norm.x() * fw)), 0, fw - 2);
    const int y = std::clamp(static_cast<int>(std::round(norm.y() * fh)), 0, fh - 2);
    const int w = std::clamp(static_cast<int>(std::round(norm.width() * fw)), 2, fw - x);
    const int h = std::clamp(static_cast<int>(std::round(norm.height() * fh)), 2, fh - y);
    return frame.copy(x, y, w, h);
}

QString DeckPdfExporter::suggestOutputPath(TimelineEngine *engine, const QString &defaultDir) const
{
    QString baseName = QStringLiteral("libreconnect_slides");
    QString dirPath = defaultDir.trimmed();

    if (engine && engine->loaded()) {
        const QFileInfo zipInfo(engine->archivePath());
        if (!zipInfo.completeBaseName().isEmpty()) {
            baseName = zipInfo.completeBaseName() + QStringLiteral("_slides");
        }
        if (zipInfo.exists() && !zipInfo.absolutePath().isEmpty()) {
            dirPath = zipInfo.absolutePath();
        }
    }

    if (dirPath.isEmpty()) {
        dirPath = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        if (dirPath.isEmpty()) {
            dirPath = QDir::homePath();
        }
    }

    return QDir::cleanPath(QDir(dirPath).filePath(baseName + QStringLiteral(".pdf")));
}

QString DeckPdfExporter::urlToLocalPath(const QString &pathOrUrl) const
{
    const QString trimmed = pathOrUrl.trimmed();
    if (trimmed.startsWith(QStringLiteral("file://"))) {
        return QDir::cleanPath(QUrl(trimmed).toLocalFile());
    }
    return trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
}

int DeckPdfExporter::countAvailableSlides(TimelineEngine *engine,
                                          AppSettings *appSettings,
                                          const QString &sourceMode) const
{
    if (!engine || !engine->loaded()) {
        return 0;
    }

    const auto mode = LibreConnect::parseDeckExportSourceMode(sourceMode);
    const bool hasNativeWhiteboard = engine->whiteboardEngine() && engine->whiteboardEngine()->hasContent();
    const bool hasScannedCurrent = !m_detectedEntries.isEmpty() && m_scannedArchivePath == engine->archivePath();

    if (mode == LibreConnect::DeckExportSourceMode::AutoScreenshare) {
        return hasScannedCurrent ? selectedDetectedSlideCount() : 0;
    }

    if (mode == LibreConnect::DeckExportSourceMode::Combined && engine->hasScreenshare() && !hasNativeWhiteboard) {
        QVector<LibreConnect::DeckSlide> selectedAuto;
        if (hasScannedCurrent) {
            for (const DetectedSlideEntry &entry : m_detectedEntries) {
                if (entry.selected) {
                    selectedAuto.push_back(entry.slide);
                }
            }
        }
        const QVariantList bookmarks = appSettings ? appSettings->loadBookmarks(engine->archivePath()) : QVariantList{};
        const QVector<LibreConnect::DeckSlide> bmSlides = LibreConnect::collectDeckSlides(
            {},
            bookmarks,
            engine->totalDuration(),
            true,
            LibreConnect::DeckExportSourceMode::Bookmarks);
        return static_cast<int>(mergeSlidesChronologically(selectedAuto, bmSlides).size());
    }

    LibreConnect::WhiteboardExportSnapshot snap;
    if (mode != LibreConnect::DeckExportSourceMode::Bookmarks && hasNativeWhiteboard) {
        snap = engine->whiteboardEngine()->createExportSnapshot();
    }
    const QVariantList bookmarks = (mode != LibreConnect::DeckExportSourceMode::NativeSlides && appSettings)
                                       ? appSettings->loadBookmarks(engine->archivePath())
                                       : QVariantList{};
    const auto slides = LibreConnect::collectDeckSlides(
        snap,
        bookmarks,
        engine->totalDuration(),
        engine->hasScreenshare(),
        mode);
    return static_cast<int>(slides.size());
}

QString DeckPdfExporter::studyPackPathForPdf(const QString &pdfPathOrUrl) const
{
    const QString local = urlToLocalPath(pdfPathOrUrl);
    if (local.isEmpty()) {
        return {};
    }
    const QFileInfo fi(local);
    QString base = fi.completeBaseName();
    if (base.endsWith(QStringLiteral("_slides"), Qt::CaseInsensitive) && base.size() > 7) {
        base.chop(7);
    }
    if (base.isEmpty()) {
        base = QStringLiteral("slides");
    }
    return fi.dir().filePath(base + QStringLiteral("_study.md"));
}

QVector<LibreConnect::DeckSlide> DeckPdfExporter::slidesForStudyAlignment(const QString &archivePath) const
{
    if (archivePath.isEmpty()) {
        return {};
    }
    if (!m_lastExportedSlides.isEmpty() && m_lastExportedArchivePath == archivePath) {
        return m_lastExportedSlides;
    }
    if (!m_detectedEntries.isEmpty() && m_scannedArchivePath == archivePath) {
        QVector<LibreConnect::DeckSlide> selected;
        selected.reserve(m_detectedEntries.size());
        for (const DetectedSlideEntry &entry : m_detectedEntries) {
            if (entry.selected) {
                selected.push_back(entry.slide);
            }
        }
        return selected;
    }
    return {};
}

void DeckPdfExporter::toggleDetectedSlide(int index)
{
    if (m_scanning || m_exporting || index < 0 || index >= m_detectedEntries.size()) {
        return;
    }
    m_detectedEntries[index].selected = !m_detectedEntries[index].selected;
    emit detectedSlidesChanged();
    emit studySlidesChanged();
}

void DeckPdfExporter::setAllDetectedSlidesSelected(bool selected)
{
    if (m_scanning || m_exporting || m_detectedEntries.isEmpty()) {
        return;
    }
    bool changed = false;
    for (DetectedSlideEntry &entry : m_detectedEntries) {
        if (entry.selected != selected) {
            entry.selected = selected;
            changed = true;
        }
    }
    if (changed) {
        emit detectedSlidesChanged();
        emit studySlidesChanged();
    }
}

void DeckPdfExporter::clearDetectedSlides()
{
    if (m_scanning) {
        return;
    }
    const bool hadAny = !m_detectedEntries.isEmpty() || !m_scannedArchivePath.isEmpty() || !m_scanErrorMessage.isEmpty();
    m_detectedEntries.clear();
    m_scannedArchivePath.clear();
    m_scannedConfigSignature.clear();
    m_thumbTempDir.reset();
    m_scanErrorMessage.clear();
    m_scanProgress = 0.0;
    m_scanStageText.clear();
    if (hadAny) {
        emit detectedSlidesChanged();
        emit studySlidesChanged();
        emit scanStateChanged();
        emit scanProgressChanged();
    }
}

void DeckPdfExporter::cancelScan()
{
    cancelScanInternal(true);
}

void DeckPdfExporter::cancelScanInternal(bool emitSignals)
{
    if (m_scanCancelToken) {
        m_scanCancelToken->store(true, std::memory_order_relaxed);
    }
    if (m_scanning) {
        m_scanStageText = tr("Canceling slide scan...");
        if (emitSignals) {
            emit scanProgressChanged();
        }
    }
}

void DeckPdfExporter::clearCropPreview()
{
    if (m_cropPreviewCancelToken) {
        m_cropPreviewCancelToken->store(true, std::memory_order_relaxed);
    }
    ++m_cropPreviewGeneration;
    const bool hadAny = !m_cropPreviewUrl.isEmpty() || m_cropPreviewLoading || !m_cropPreviewError.isEmpty();
    m_cropPreviewUrl.clear();
    m_cropPreviewLoading = false;
    m_cropPreviewError.clear();
    m_cropPreviewTempDir.reset();
    if (hadAny) {
        emit cropPreviewChanged();
    }
}

void DeckPdfExporter::loadCropPreviewFrame(TimelineEngine *engine, double timeSec)
{
    if (!engine || !engine->loaded() || !engine->hasScreenshare() || engine->videoSegments().isEmpty()) {
        m_cropPreviewLoading = false;
        m_cropPreviewError = tr("This session does not contain a screen-share video stream.");
        emit cropPreviewChanged();
        return;
    }

    if (m_ffmpegExecutable.isEmpty()) {
        m_ffmpegExecutable = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    }
    if (m_ffmpegExecutable.isEmpty()) {
        m_cropPreviewLoading = false;
        m_cropPreviewError = missingFfmpegMessage();
        emit cropPreviewChanged();
        return;
    }

    const double totalDur = std::max(1.0, engine->totalDuration());
    double targetSec = timeSec;
    if (!std::isfinite(targetSec) || targetSec < 0.0) {
        targetSec = std::min(totalDur * 0.25, 120.0);
    }
    targetSec = std::clamp(targetSec, 0.0, std::max(0.0, totalDur - 0.1));

    const auto segMatch = LibreConnect::resolveVideoSegmentAt(engine->videoSegments(), targetSec);
    if (!segMatch) {
        m_cropPreviewLoading = false;
        m_cropPreviewError = tr("No screen-share video segment covers timestamp %1.").arg(formatTimestamp(targetSec));
        emit cropPreviewChanged();
        return;
    }

    if (m_cropPreviewCancelToken) {
        m_cropPreviewCancelToken->store(true, std::memory_order_relaxed);
    }

    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    auto job = std::make_shared<CropPreviewJob>();
    job->generation = ++m_cropPreviewGeneration;
    job->cancelToken = cancelToken;
    job->ffmpegExe = m_ffmpegExecutable;
    job->videoPath = segMatch->first;
    job->segmentOffsetSec = segMatch->second;
    job->timelineTimeSec = targetSec;
    job->sourceTempDir = engine->tempDirHandle();

    m_cropPreviewCancelToken = cancelToken;
    m_cropPreviewLoading = true;
    m_cropPreviewTimeSec = targetSec;
    m_cropPreviewError.clear();
    emit cropPreviewChanged();

    const QPointer<DeckPdfExporter> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    QThread *worker = QThread::create([self, alive, job]() {
        bool cancelled = false;
        QString errMsg;
        const auto isCancelled = [&job]() -> bool {
            return job->cancelToken && job->cancelToken->load(std::memory_order_relaxed);
        };

        const QImage frame = extractVideoFrameViaFfmpeg(
            job->ffmpegExe,
            job->videoPath,
            job->segmentOffsetSec,
            isCancelled,
            cancelled,
            errMsg,
            1280);

        auto tmpDir = std::make_shared<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("libreconnect_crop_preview_XXXXXX")));
        QString outUrl;
        if (!cancelled && !frame.isNull() && tmpDir && tmpDir->isValid()) {
            const QString filePath = tmpDir->filePath(QStringLiteral("preview_%1.png").arg(job->generation));
            if (frame.save(filePath, "PNG")) {
                outUrl = QUrl::fromLocalFile(filePath).toString();
            } else {
                errMsg = DeckPdfExporter::tr("Failed to save crop preview image.");
            }
        } else if (!cancelled && errMsg.isEmpty()) {
            errMsg = DeckPdfExporter::tr("Failed to extract preview frame from screen share.");
        }

        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen = job->generation, timeSec = job->timelineTimeSec, cancelled, errMsg, outUrl, tmpDir]() {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_cropPreviewGeneration != gen) {
                        return;
                    }
                    self->m_cropPreviewLoading = false;
                    if (cancelled) {
                        emit self->cropPreviewChanged();
                        return;
                    }
                    self->m_cropPreviewTimeSec = timeSec;
                    if (!outUrl.isEmpty()) {
                        self->m_cropPreviewTempDir = tmpDir;
                        self->m_cropPreviewUrl = outUrl;
                        self->m_cropPreviewError.clear();
                    } else {
                        self->m_cropPreviewError = errMsg;
                    }
                    emit self->cropPreviewChanged();
                },
                Qt::QueuedConnection);
        }
    });

    m_cropPreviewWorker = worker;
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_cropPreviewWorker == worker) {
            m_cropPreviewWorker = nullptr;
        }
    });
    worker->start();
}

void DeckPdfExporter::scanScreenshareSlides(TimelineEngine *engine,
                                            const QString &sensitivity,
                                            bool deduplicate,
                                            double customChangeRatio,
                                            double customMinDurationSec,
                                            int mergeSmallScrollsMode,
                                            const QRectF &cropRect)
{
    if (m_scanning || m_exporting) {
        return;
    }

    if (!engine || !engine->loaded()) {
        m_scanErrorMessage = tr("Open a session ZIP file in the player first.");
        emit scanStateChanged();
        emit scanFailed(m_scanErrorMessage);
        return;
    }

    if (!engine->hasScreenshare() || engine->videoSegments().isEmpty()) {
        m_scanErrorMessage = tr("This session does not contain a screen-share video stream to scan.");
        emit scanStateChanged();
        emit scanFailed(m_scanErrorMessage);
        return;
    }

    if (m_ffmpegExecutable.isEmpty()) {
        m_ffmpegExecutable = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    }
    if (m_ffmpegExecutable.isEmpty()) {
        m_scanErrorMessage = missingFfmpegMessage();
        emit scanStateChanged();
        emit scanFailed(m_scanErrorMessage);
        return;
    }

    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    auto job = std::make_shared<ScreenshareScanJob>();
    job->generation = ++m_scanGeneration;
    job->cancelToken = cancelToken;
    job->ffmpegExe = m_ffmpegExecutable;
    job->archivePath = engine->archivePath();
    job->totalDuration = std::max(1.0, engine->totalDuration());
    job->detectConfig = LibreConnect::makeScreenshareDetectConfig(
        LibreConnect::parseScreenshareSensitivity(sensitivity),
        deduplicate,
        job->totalDuration,
        customChangeRatio,
        customMinDurationSec,
        mergeSmallScrollsMode,
        cropRect);
    job->videoSegments = engine->videoSegments();
    job->sourceTempDir = engine->tempDirHandle();

    m_scanCancelToken = cancelToken;
    m_scanning = true;
    m_scanProgress = 0.0;
    m_scanStageText = tr("Scanning screen-share video for slides...");
    m_scanErrorMessage.clear();
    emit scanStateChanged();
    emit scanProgressChanged();

    const QPointer<DeckPdfExporter> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    auto postScanProgress = [self, alive, gen = job->generation](double prog, const QString &stage) {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen, prog, stage]() {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_scanGeneration != gen || !self->m_scanning) {
                        return;
                    }
                    self->m_scanProgress = std::clamp(prog, 0.0, 1.0);
                    self->m_scanStageText = stage;
                    emit self->scanProgressChanged();
                },
                Qt::QueuedConnection);
        }
    };

    QThread *worker = QThread::create([self, alive, job, postScanProgress]() {
        bool cancelled = false;
        QString errMsg;
        const auto isCancelled = [&job]() -> bool {
            return job->cancelToken && job->cancelToken->load(std::memory_order_relaxed);
        };

        const QVector<LibreConnect::DeckSlide> detected = LibreConnect::detectScreenshareSlidesViaFfmpeg(
            job->ffmpegExe,
            job->videoSegments,
            job->totalDuration,
            job->detectConfig,
            job->cancelToken,
            [&postScanProgress](double p, const QString &stage) {
                postScanProgress(p * 0.72, stage);
            },
            cancelled,
            errMsg);

        auto thumbDir = std::make_shared<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("libreconnect_slide_thumbs_XXXXXX")));
        QVector<ScannedSlidePayload> payload;

        if (!cancelled && errMsg.isEmpty() && !detected.isEmpty()) {
            payload.reserve(detected.size());
            const int total = static_cast<int>(detected.size());
            for (int i = 0; i < total; ++i) {
                if (isCancelled()) {
                    cancelled = true;
                    break;
                }
                const LibreConnect::DeckSlide &slide = detected.at(i);
                postScanProgress(
                    0.72 + (0.28 * static_cast<double>(i) / std::max(1, total)),
                    DeckPdfExporter::tr("Generating slide preview %1 of %2...").arg(i + 1).arg(total));

                QString thumbUrl;
                if (thumbDir && thumbDir->isValid()) {
                    const auto segMatch = LibreConnect::resolveVideoSegmentAt(job->videoSegments, slide.captureSec);
                    if (segMatch) {
                        QString thumbErr;
                        const bool hasCrop = LibreConnect::hasActiveCropRect(job->detectConfig.cropRect);
                        QImage thumb = extractVideoFrameViaFfmpeg(
                            job->ffmpegExe,
                            segMatch->first,
                            segMatch->second,
                            isCancelled,
                            cancelled,
                            thumbErr,
                            hasCrop ? 960 : 320);
                        if (cancelled) {
                            break;
                        }
                        if (!thumb.isNull() && hasCrop) {
                            thumb = DeckPdfExporter::applyNormalizedCrop(thumb, job->detectConfig.cropRect);
                            if (thumb.width() > 320) {
                                thumb = thumb.scaledToWidth(320, Qt::SmoothTransformation);
                            }
                        }
                        bool autoSelect = true;
                        if (!thumb.isNull()) {
                            autoSelect = !LibreConnect::isLikelyNonContentFrame(thumb);
                            const QString outFile = thumbDir->filePath(
                                QStringLiteral("slide_%1.png").arg(i + 1, 4, 10, QLatin1Char('0')));
                            if (thumb.save(outFile, "PNG")) {
                                thumbUrl = QUrl::fromLocalFile(outFile).toString();
                            }
                        }
                        payload.push_back(ScannedSlidePayload{slide, thumbUrl, autoSelect});
                        continue;
                    }
                }
                payload.push_back(ScannedSlidePayload{slide, thumbUrl, true});
            }
        }

        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen = job->generation, archivePath = job->archivePath, configSig = detectConfigSignature(job->detectConfig), cancelled, errMsg, payload, thumbDir]() {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_scanGeneration != gen) {
                        return;
                    }
                    self->m_scanning = false;
                    if (cancelled) {
                        self->m_scanProgress = 0.0;
                        self->m_scanStageText.clear();
                        self->m_scanErrorMessage.clear();
                        emit self->scanStateChanged();
                        emit self->scanProgressChanged();
                        emit self->scanCancelled();
                        return;
                    }
                    if (!errMsg.isEmpty()) {
                        self->m_scanProgress = 0.0;
                        self->m_scanStageText.clear();
                        self->m_scanErrorMessage = errMsg;
                        emit self->scanStateChanged();
                        emit self->scanProgressChanged();
                        emit self->scanFailed(errMsg);
                        return;
                    }

                    self->m_detectedEntries.clear();
                    self->m_detectedEntries.reserve(payload.size());
                    bool anyAutoSelected = false;
                    for (const ScannedSlidePayload &item : payload) {
                        if (item.autoSelected) {
                            anyAutoSelected = true;
                        }
                        self->m_detectedEntries.push_back(DetectedSlideEntry{item.slide, item.thumbnailUrl, item.autoSelected});
                    }
                    if (!anyAutoSelected) {
                        for (DetectedSlideEntry &entry : self->m_detectedEntries) {
                            entry.selected = true;
                        }
                    }
                    self->m_thumbTempDir = thumbDir;
                    self->m_scannedArchivePath = archivePath;
                    self->m_scannedConfigSignature = configSig;
                    self->m_scanProgress = 1.0;
                    self->m_scanStageText = DeckPdfExporter::tr("Detected %1 slides.").arg(self->m_detectedEntries.size());
                    self->m_scanErrorMessage.clear();

                    emit self->detectedSlidesChanged();
                    emit self->studySlidesChanged();
                    emit self->scanStateChanged();
                    emit self->scanProgressChanged();
                    emit self->scanFinished(static_cast<int>(self->m_detectedEntries.size()));
                },
                Qt::QueuedConnection);
        }
    });

    m_scanWorker = worker;
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_scanWorker == worker) {
            m_scanWorker = nullptr;
        }
    });
    worker->start();
}

void DeckPdfExporter::resetStatus()
{
    if (m_exporting) {
        return;
    }
    m_completed = false;
    m_progress = 0.0;
    m_stageText.clear();
    m_outputSizeText.clear();
    m_exportedSlideCount = 0;
    m_errorMessage.clear();
    m_lastExportedStudyPath.clear();
    emit stateChanged();
    emit progressChanged();
}

void DeckPdfExporter::cancelExport()
{
    cancelExportInternal(true);
}

void DeckPdfExporter::cancelExportInternal(bool emitSignals)
{
    if (m_cancelToken) {
        m_cancelToken->store(true, std::memory_order_relaxed);
    }
    if (m_exporting) {
        m_stageText = tr("Canceling PDF export...");
        if (emitSignals) {
            emit progressChanged();
        }
    }
}

void DeckPdfExporter::openOutputFolder() const
{
    if (m_outputFilePath.isEmpty()) {
        return;
    }
    const QString dir = QFileInfo(m_outputFilePath).absolutePath();
    if (!dir.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    }
}

void DeckPdfExporter::openOutputFile() const
{
    if (m_outputFilePath.isEmpty() || !QFileInfo::exists(m_outputFilePath)) {
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_outputFilePath));
}

void DeckPdfExporter::startExport(TimelineEngine *engine,
                                  AppSettings *appSettings,
                                  const QString &outputPathOrUrl,
                                  const QString &sourceMode,
                                  bool includeAnnotations,
                                  bool includeHeaderFooter,
                                  bool darkBoard,
                                  const QString &sensitivity,
                                  bool deduplicate,
                                  double customChangeRatio,
                                  double customMinDurationSec,
                                  int mergeSmallScrollsMode,
                                  const QRectF &cropRect,
                                  const QString &enhancementMode,
                                  bool stitchScrollingPages,
                                  bool filterNonContentFrames,
                                  TranscriptModel *transcriptModel,
                                  bool exportStudyMarkdown,
                                  bool studyIncludeTimestamps,
                                  bool studyIncludeChat,
                                  const QString &studyLanguage)
{
    if (m_exporting || m_scanning) {
        return;
    }

    if (!engine || !engine->loaded()) {
        m_errorMessage = tr("Open a session ZIP file in the player first.");
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    QString outPath = urlToLocalPath(outputPathOrUrl);
    if (outPath.isEmpty()) {
        m_errorMessage = tr("Output file path is not set.");
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }
    if (!outPath.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        outPath += QStringLiteral(".pdf");
    }
    outPath = QDir::cleanPath(outPath);

    const QString outDir = QFileInfo(outPath).absolutePath();
    if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
        m_errorMessage = tr("Failed to create output directory: %1").arg(outDir);
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    WhiteboardEngine *wbEngine = engine->whiteboardEngine();
    const bool hasWhiteboard = wbEngine && wbEngine->hasContent();
    const bool hasScreenshare = engine->hasScreenshare();
    const auto mode = LibreConnect::parseDeckExportSourceMode(sourceMode);

    LibreConnect::WhiteboardExportSnapshot wbSnap;
    if (hasWhiteboard) {
        wbSnap = wbEngine->createExportSnapshot();
    }
    const QVariantList bookmarks = appSettings ? appSettings->loadBookmarks(engine->archivePath()) : QVariantList{};

    QVector<LibreConnect::DeckSlide> slides;
    QVector<LibreConnect::DeckSlide> extraBookmarks;
    bool runAutoDetectInWorker = false;

    const bool useAutoScreenshare =
        (mode == LibreConnect::DeckExportSourceMode::AutoScreenshare)
        || (mode == LibreConnect::DeckExportSourceMode::Combined && hasScreenshare && !hasWhiteboard);

    if (useAutoScreenshare) {
        if (!hasScreenshare || engine->videoSegments().isEmpty()) {
            m_errorMessage = tr("This session does not contain a screen-share video stream to scan.");
            emit stateChanged();
            emit exportFailed(m_errorMessage);
            return;
        }

        if (mode == LibreConnect::DeckExportSourceMode::Combined) {
            extraBookmarks = LibreConnect::collectDeckSlides(
                {},
                bookmarks,
                engine->totalDuration(),
                true,
                LibreConnect::DeckExportSourceMode::Bookmarks);
        }

        const LibreConnect::ScreenshareDetectConfig requestedCfg = LibreConnect::makeScreenshareDetectConfig(
            LibreConnect::parseScreenshareSensitivity(sensitivity),
            deduplicate,
            std::max(1.0, engine->totalDuration()),
            customChangeRatio,
            customMinDurationSec,
            mergeSmallScrollsMode,
            cropRect);
        const bool hasScannedCurrent = !m_detectedEntries.isEmpty()
                                       && m_scannedArchivePath == engine->archivePath()
                                       && m_scannedConfigSignature == detectConfigSignature(requestedCfg);
        if (hasScannedCurrent) {
            QVector<LibreConnect::DeckSlide> selectedAuto;
            for (const DetectedSlideEntry &entry : m_detectedEntries) {
                if (entry.selected) {
                    selectedAuto.push_back(entry.slide);
                }
            }
            slides = (mode == LibreConnect::DeckExportSourceMode::Combined)
                         ? mergeSlidesChronologically(selectedAuto, extraBookmarks)
                         : selectedAuto;
            if (slides.isEmpty()) {
                m_errorMessage = tr("Select at least one detected slide to export.");
                emit stateChanged();
                emit exportFailed(m_errorMessage);
                return;
            }
        } else {
            runAutoDetectInWorker = true;
        }
    } else {
        slides = LibreConnect::collectDeckSlides(
            wbSnap,
            bookmarks,
            engine->totalDuration(),
            hasScreenshare,
            mode);

        if (slides.isEmpty()) {
            if (mode == LibreConnect::DeckExportSourceMode::Bookmarks) {
                m_errorMessage = tr("No bookmarks are saved for this session. Press B during playback to add bookmarks first.");
            } else if (hasScreenshare && !hasWhiteboard) {
                m_errorMessage = tr("This recording uses screen share without native slides. Switch source to Auto-detect or Bookmarks.");
            } else {
                m_errorMessage = tr("No slides or whiteboard pages were found in this session.");
            }
            emit stateChanged();
            emit exportFailed(m_errorMessage);
            return;
        }
    }

    const bool needsFfmpeg = runAutoDetectInWorker
                             || std::any_of(slides.cbegin(), slides.cend(), [](const LibreConnect::DeckSlide &s) {
                                    return s.isScreenshare;
                                });
    if (needsFfmpeg && m_ffmpegExecutable.isEmpty()) {
        m_ffmpegExecutable = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    }
    if (needsFfmpeg && m_ffmpegExecutable.isEmpty()) {
        m_errorMessage = missingFfmpegMessage();
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    auto job = std::make_shared<DeckPdfJob>();
    job->generation = ++m_jobGeneration;
    job->cancelToken = cancelToken;
    job->ffmpegExe = m_ffmpegExecutable;
    job->outputPath = outPath;
    job->archivePath = engine->archivePath();
    job->archiveName = engine->archiveName();
    job->totalDuration = std::max(1.0, engine->totalDuration());
    if (exportStudyMarkdown && transcriptModel) {
        job->transcriptSegments = transcriptModel->segments();
        if (studyIncludeChat && engine->chatModel()) {
            job->chatMessages = engine->chatModel()->messages();
        }
        if (!job->transcriptSegments.isEmpty() || !job->chatMessages.isEmpty()) {
            job->exportStudyMarkdown = true;
            job->studyOutputPath = studyPackPathForPdf(outPath);
            job->studyIncludeTimestamps = studyIncludeTimestamps;
            job->studyIncludeChat = studyIncludeChat;
            job->studyLanguage = studyLanguage;
        }
    }
    job->includeAnnotations = includeAnnotations;
    job->includeHeaderFooter = includeHeaderFooter;
    job->darkBoard = darkBoard;
    job->hasWhiteboard = hasWhiteboard;
    job->runAutoDetectInWorker = runAutoDetectInWorker;
    job->detectConfig = LibreConnect::makeScreenshareDetectConfig(
        LibreConnect::parseScreenshareSensitivity(sensitivity),
        deduplicate,
        job->totalDuration,
        customChangeRatio,
        customMinDurationSec,
        mergeSmallScrollsMode,
        cropRect);
    job->postProcessOptions.enhancementMode = LibreConnect::parseSlideEnhancementMode(enhancementMode);
    job->postProcessOptions.stitchScrollingPages = stitchScrollingPages;
    // Respect explicit user preview selections when scan results were already reviewed;
    // auto-filter blank/system overlays during direct (unreviewed) auto-detect export.
    job->postProcessOptions.filterNonContentFrames = filterNonContentFrames && runAutoDetectInWorker;
    job->slides = std::move(slides);
    job->extraBookmarkSlides = std::move(extraBookmarks);
    job->videoSegments = engine->videoSegments();
    job->wbSnapshot = std::move(wbSnap);
    job->sourceTempDir = engine->tempDirHandle();

    m_cancelToken = cancelToken;
    m_exporting = true;
    m_completed = false;
    m_progress = 0.0;
    m_stageText = runAutoDetectInWorker
                      ? tr("Scanning screen-share video for slides...")
                      : tr("Preparing PDF deck (%1 slides)...").arg(job->slides.size());
    m_outputFilePath = outPath;
    m_outputSizeText.clear();
    m_exportedSlideCount = 0;
    m_errorMessage.clear();
    m_lastExportedStudyPath.clear();
    emit stateChanged();
    emit progressChanged();

    const QPointer<DeckPdfExporter> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    auto postProgress = [self, alive, gen = job->generation](double prog, const QString &stage) {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen, prog, stage]() {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_jobGeneration != gen || !self->m_exporting) {
                        return;
                    }
                    self->m_progress = std::clamp(prog, 0.0, 1.0);
                    self->m_stageText = stage;
                    emit self->progressChanged();
                },
                Qt::QueuedConnection);
        }
    };

    QThread *worker = QThread::create([self, alive, job, postProgress]() {
        bool ok = false;
        bool cancelled = false;
        QString errMsg;
        qint64 finalBytes = 0;
        int renderedPages = 0;
        QVector<LibreConnect::DeckSlide> finalExportedSlides;
        QString savedStudyPath;

        const auto isCancelled = [&job]() -> bool {
            return job->cancelToken && job->cancelToken->load(std::memory_order_relaxed);
        };

        double renderBaseProg = 0.0;
        double renderSpanProg = 1.0;

        if (job->runAutoDetectInWorker) {
            renderBaseProg = 0.45;
            renderSpanProg = 0.55;
            QVector<LibreConnect::DeckSlide> detected = LibreConnect::detectScreenshareSlidesViaFfmpeg(
                job->ffmpegExe,
                job->videoSegments,
                job->totalDuration,
                job->detectConfig,
                job->cancelToken,
                [&postProgress](double p, const QString &stage) {
                    postProgress(p * 0.45, stage);
                },
                cancelled,
                errMsg);
            if (!cancelled && errMsg.isEmpty()) {
                job->slides = job->extraBookmarkSlides.isEmpty()
                                  ? std::move(detected)
                                  : mergeSlidesChronologically(detected, job->extraBookmarkSlides);
                if (job->slides.isEmpty()) {
                    errMsg = DeckPdfExporter::tr("No distinct slides were detected in the screen-share recording.");
                }
            }
        }

        const QString stagedPath = job->outputPath + QStringLiteral(".libreconnect.part");
        QFile::remove(stagedPath);

        const bool hasCrop = LibreConnect::hasActiveCropRect(job->detectConfig.cropRect);
        const bool allScreenshare = !job->slides.isEmpty()
                                    && std::all_of(job->slides.cbegin(), job->slides.cend(), [](const LibreConnect::DeckSlide &s) {
                                           return s.isScreenshare;
                                       });
        QImage prefetchedFirstFrame;
        QSizeF pageSizeMm(297.0, 167.0625);
        QString pageSizeName = QStringLiteral("Widescreen 16:9");

        const bool useBatchPostProcess = allScreenshare
                                         && (job->postProcessOptions.enhancementMode != LibreConnect::SlideEnhancementMode::Original
                                             || job->postProcessOptions.stitchScrollingPages
                                             || job->postProcessOptions.filterNonContentFrames);

        QVector<LibreConnect::StitchedSlidePage> batchPages;
        auto computePageSizeFromFrame = [&](const QImage &refFrame) {
            if (!hasCrop || refFrame.isNull() || refFrame.height() <= 0) {
                return;
            }
            const double aspect = std::clamp(
                static_cast<double>(refFrame.width()) / static_cast<double>(refFrame.height()),
                0.55,
                2.20);
            double wMm = 297.0;
            double hMm = 167.0625;
            if (aspect >= 1.0) {
                wMm = 297.0;
                hMm = 297.0 / aspect;
            } else {
                hMm = 297.0;
                wMm = 297.0 * aspect;
            }
            if (job->includeHeaderFooter) {
                hMm /= 0.955;
            }
            pageSizeMm = QSizeF(wMm, hMm);
            pageSizeName = QStringLiteral("Cropped Slide");
        };

        if (!cancelled && errMsg.isEmpty() && useBatchPostProcess) {
            const int totalInput = static_cast<int>(job->slides.size());
            QVector<LibreConnect::SlidePostProcessInput> rawPages;
            rawPages.reserve(totalInput);

            for (int i = 0; i < totalInput; ++i) {
                if (isCancelled()) {
                    cancelled = true;
                    break;
                }
                postProgress(
                    renderBaseProg + renderSpanProg * 0.55 * (static_cast<double>(i) / std::max(1, totalInput)),
                    DeckPdfExporter::tr("Capturing slide %1 of %2...").arg(i + 1).arg(totalInput));

                const LibreConnect::DeckSlide &slide = job->slides.at(i);
                const auto segMatch = LibreConnect::resolveVideoSegmentAt(job->videoSegments, slide.captureSec);
                if (!segMatch) {
                    errMsg = DeckPdfExporter::tr("No screen-share video segment covers timestamp %1.")
                                 .arg(DeckPdfExporter::formatTimestamp(slide.captureSec));
                    break;
                }
                QString frameErr;
                QImage frame = extractVideoFrameViaFfmpeg(
                    job->ffmpegExe,
                    segMatch->first,
                    segMatch->second,
                    isCancelled,
                    cancelled,
                    frameErr);
                if (cancelled) {
                    break;
                }
                if (!frame.isNull() && hasCrop) {
                    frame = DeckPdfExporter::applyNormalizedCrop(frame, job->detectConfig.cropRect);
                }
                if (frame.isNull()) {
                    errMsg = frameErr.isEmpty()
                                 ? DeckPdfExporter::tr("Failed to capture video frame at %1.")
                                       .arg(DeckPdfExporter::formatTimestamp(slide.captureSec))
                                 : DeckPdfExporter::tr("FFmpeg frame capture failed: %1").arg(frameErr);
                    break;
                }
                LibreConnect::SlidePostProcessInput item;
                item.image = std::move(frame);
                item.title = slide.title;
                item.startSec = slide.startSec;
                item.endSec = (slide.endSec > slide.startSec) ? slide.endSec : slide.startSec;
                item.isScreenshare = true;
                rawPages.push_back(std::move(item));
            }

            if (!cancelled && errMsg.isEmpty() && !rawPages.isEmpty()) {
                postProgress(
                    renderBaseProg + renderSpanProg * 0.62,
                    job->postProcessOptions.stitchScrollingPages
                        ? DeckPdfExporter::tr("Enhancing slides and stitching overlapping pages...")
                        : DeckPdfExporter::tr("Enhancing slide readability..."));
                batchPages = LibreConnect::postProcessSlideDeck(rawPages, job->postProcessOptions);
                if (batchPages.isEmpty()) {
                    errMsg = DeckPdfExporter::tr("No content slides remained after post-processing.");
                } else {
                    computePageSizeFromFrame(batchPages.first().image);
                }
            }
        } else if (!cancelled && errMsg.isEmpty() && hasCrop && allScreenshare) {
            const LibreConnect::DeckSlide &firstSlide = job->slides.first();
            const auto firstSeg = LibreConnect::resolveVideoSegmentAt(job->videoSegments, firstSlide.captureSec);
            if (firstSeg) {
                QString firstErr;
                QImage rawFirst = extractVideoFrameViaFfmpeg(
                    job->ffmpegExe,
                    firstSeg->first,
                    firstSeg->second,
                    isCancelled,
                    cancelled,
                    firstErr);
                if (!cancelled && !rawFirst.isNull()) {
                    prefetchedFirstFrame = DeckPdfExporter::applyNormalizedCrop(rawFirst, job->detectConfig.cropRect);
                    computePageSizeFromFrame(prefetchedFirstFrame);
                }
            }
        }

        if (!cancelled && errMsg.isEmpty()) {
            QPdfWriter writer(stagedPath);
            writer.setTitle(QFileInfo(job->archiveName).completeBaseName());
            writer.setCreator(QStringLiteral("LibreConnect"));
            writer.setResolution(150);

            // Explicit millimeter dimensions in Portrait orientation preserve exact aspect ratio identically across Qt 6.4-6.8.
            const QPageSize pageSize(pageSizeMm,
                                     QPageSize::Millimeter,
                                     pageSizeName);
            writer.setPageLayout(QPageLayout(pageSize, QPageLayout::Portrait, QMarginsF(0.0, 0.0, 0.0, 0.0)));

            QPainter painter;
            if (!painter.begin(&writer)) {
                errMsg = DeckPdfExporter::tr("Failed to open PDF file for writing.");
            } else {
                WhiteboardEngine localWb;
                if (job->hasWhiteboard) {
                    localWb.loadFromExportSnapshot(job->wbSnapshot);
                }

                const QRectF fullPage(0.0, 0.0, static_cast<double>(writer.width()), static_cast<double>(writer.height()));
                const double footerH = job->includeHeaderFooter ? std::max(34.0, fullPage.height() * 0.045) : 0.0;
                const QRectF contentRect(0.0, 0.0, fullPage.width(), std::max(1.0, fullPage.height() - footerH));
                const QRectF footerRect(0.0, contentRect.bottom(), fullPage.width(), footerH);

                ok = true;
                if (useBatchPostProcess) {
                    const int totalPages = static_cast<int>(batchPages.size());
                    for (int i = 0; i < totalPages; ++i) {
                        if (isCancelled()) {
                            cancelled = true;
                            ok = false;
                            break;
                        }
                        if (i > 0 && !writer.newPage()) {
                            errMsg = DeckPdfExporter::tr("Failed to append page %1 to PDF.").arg(i + 1);
                            ok = false;
                            break;
                        }
                        const LibreConnect::StitchedSlidePage &page = batchPages.at(i);
                        LibreConnect::DeckSlide exportedSlide;
                        exportedSlide.title = page.title;
                        exportedSlide.startSec = page.startSec;
                        exportedSlide.endSec = page.endSec;
                        exportedSlide.captureSec = page.startSec;
                        exportedSlide.isScreenshare = true;
                        exportedSlide.sourceKind = LibreConnect::DeckSourceKind::ScreenshareAuto;
                        finalExportedSlides.push_back(std::move(exportedSlide));
                        paintScreensharePage(&painter, contentRect, page.image, job->darkBoard);
                        if (job->includeHeaderFooter) {
                            paintSlideFooter(&painter,
                                             footerRect,
                                             page.title,
                                             DeckPdfExporter::formatTimestamp(page.startSec),
                                             i + 1,
                                             totalPages,
                                             job->darkBoard);
                        }
                        ++renderedPages;
                        postProgress(
                            renderBaseProg + renderSpanProg * (0.72 + 0.28 * (static_cast<double>(i + 1) / std::max(1, totalPages))),
                            DeckPdfExporter::tr("Writing PDF page %1 of %2...").arg(i + 1).arg(totalPages));
                    }
                } else {
                    const int totalSlides = static_cast<int>(job->slides.size());
                    for (int i = 0; i < totalSlides; ++i) {
                        if (isCancelled()) {
                            cancelled = true;
                            ok = false;
                            break;
                        }

                        postProgress(
                            renderBaseProg + renderSpanProg * (static_cast<double>(i) / std::max(1, totalSlides)),
                            DeckPdfExporter::tr("Rendering slide %1 of %2...").arg(i + 1).arg(totalSlides));

                        if (i > 0 && !writer.newPage()) {
                            errMsg = DeckPdfExporter::tr("Failed to append page %1 to PDF.").arg(i + 1);
                            ok = false;
                            break;
                        }

                        const LibreConnect::DeckSlide &slide = job->slides.at(i);
                        finalExportedSlides.push_back(slide);
                        if (slide.isScreenshare) {
                            const auto segMatch = LibreConnect::resolveVideoSegmentAt(job->videoSegments, slide.captureSec);
                            if (!segMatch) {
                                errMsg = DeckPdfExporter::tr("No screen-share video segment covers timestamp %1.")
                                             .arg(DeckPdfExporter::formatTimestamp(slide.captureSec));
                                ok = false;
                                break;
                            }
                            QImage frame;
                            QString frameErr;
                            if (i == 0 && !prefetchedFirstFrame.isNull()) {
                                frame = prefetchedFirstFrame;
                            } else {
                                frame = extractVideoFrameViaFfmpeg(
                                    job->ffmpegExe,
                                    segMatch->first,
                                    segMatch->second,
                                    isCancelled,
                                    cancelled,
                                    frameErr);
                                if (cancelled) {
                                    ok = false;
                                    break;
                                }
                                if (!frame.isNull() && hasCrop) {
                                    frame = DeckPdfExporter::applyNormalizedCrop(frame, job->detectConfig.cropRect);
                                }
                            }
                            if (frame.isNull()) {
                                errMsg = frameErr.isEmpty()
                                             ? DeckPdfExporter::tr("Failed to capture video frame at %1.")
                                                   .arg(DeckPdfExporter::formatTimestamp(slide.captureSec))
                                             : DeckPdfExporter::tr("FFmpeg frame capture failed: %1").arg(frameErr);
                                ok = false;
                                break;
                            }
                            if (job->postProcessOptions.enhancementMode != LibreConnect::SlideEnhancementMode::Original) {
                                frame = LibreConnect::enhanceSlideImage(frame, job->postProcessOptions.enhancementMode);
                            }
                            paintScreensharePage(&painter, contentRect, frame, job->darkBoard);
                        } else {
                            localWb.updatePosition(slide.captureSec);
                            WhiteboardRenderer::paintSlidePage(&painter,
                                                               contentRect,
                                                               &localWb,
                                                               job->darkBoard,
                                                               job->includeAnnotations);
                        }

                        if (job->includeHeaderFooter) {
                            paintSlideFooter(&painter,
                                             footerRect,
                                             slide.title,
                                             DeckPdfExporter::formatTimestamp(slide.captureSec),
                                             i + 1,
                                             totalSlides,
                                             job->darkBoard);
                        }

                        ++renderedPages;
                        postProgress(
                            renderBaseProg + renderSpanProg * (static_cast<double>(i + 1) / std::max(1, totalSlides)),
                            DeckPdfExporter::tr("Rendered slide %1 of %2").arg(i + 1).arg(totalSlides));
                    }
                }

                if (!painter.end() && ok) {
                    errMsg = DeckPdfExporter::tr("Failed to finalize PDF document.");
                    ok = false;
                }
            }
        }

        if (ok && !cancelled) {
            const QFileInfo stagedFi(stagedPath);
            if (!stagedFi.exists() || stagedFi.size() <= 0) {
                ok = false;
                errMsg = DeckPdfExporter::tr("PDF export produced an empty file.");
            } else {
                QString replaceErr;
                if (!atomicReplaceFile(stagedPath, job->outputPath, replaceErr)) {
                    ok = false;
                    errMsg = DeckPdfExporter::tr("Failed to save exported PDF: %1").arg(replaceErr);
                } else {
                    finalBytes = QFileInfo(job->outputPath).size();
                    if (job->exportStudyMarkdown && !job->studyOutputPath.isEmpty()) {
                        LibreConnect::StudyExportInput studyIn;
                        studyIn.classTitle = job->archiveName;
                        studyIn.totalDurationSec = job->totalDuration;
                        studyIn.segments = job->transcriptSegments;
                        studyIn.chatMessages = job->chatMessages;
                        studyIn.slides = finalExportedSlides;
                        studyIn.includeTimestamps = job->studyIncludeTimestamps;
                        studyIn.includeChat = job->studyIncludeChat;
                        studyIn.groupBySlides = true;
                        studyIn.language = job->studyLanguage;
                        studyIn.companionPdfFileName = QFileInfo(job->outputPath).fileName();
                        const QString mdContent = LibreConnect::formatStudyMarkdown(studyIn);
                        if (!mdContent.isEmpty()) {
                            QSaveFile mdFile(job->studyOutputPath);
                            if (mdFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                QTextStream mdOut(&mdFile);
                                mdOut.setEncoding(QStringConverter::Utf8);
                                mdOut << mdContent;
                                mdOut.flush();
                                if (mdOut.status() == QTextStream::Ok && mdFile.commit()) {
                                    savedStudyPath = job->studyOutputPath;
                                } else {
                                    mdFile.cancelWriting();
                                }
                            }
                        }
                    }
                }
            }
        }

        if (!ok || cancelled) {
            QFile::remove(stagedPath);
        }

        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen = job->generation, ok, cancelled, errMsg, finalBytes, renderedPages,
                 outPath = job->outputPath, archivePath = job->archivePath,
                 finalExportedSlides = std::move(finalExportedSlides), savedStudyPath]() mutable {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_jobGeneration != gen) {
                        return;
                    }
                    self->m_exporting = false;
                    if (cancelled) {
                        self->m_completed = false;
                        self->m_progress = 0.0;
                        self->m_stageText.clear();
                        self->m_errorMessage.clear();
                        emit self->stateChanged();
                        emit self->progressChanged();
                        emit self->exportCancelled();
                    } else if (ok) {
                        self->m_completed = true;
                        self->m_progress = 1.0;
                        self->m_stageText = DeckPdfExporter::tr("PDF export completed!");
                        self->m_outputFilePath = outPath;
                        self->m_outputSizeText = DeckPdfExporter::formatBytes(finalBytes);
                        self->m_exportedSlideCount = renderedPages;
                        self->m_errorMessage.clear();
                        self->m_lastExportedArchivePath = archivePath;
                        self->m_lastExportedSlides = std::move(finalExportedSlides);
                        self->m_lastExportedStudyPath = savedStudyPath;
                        emit self->stateChanged();
                        emit self->progressChanged();
                        emit self->studySlidesChanged();
                        emit self->exportFinished(outPath, renderedPages);
                    } else {
                        self->m_completed = false;
                        self->m_progress = 0.0;
                        self->m_stageText.clear();
                        self->m_errorMessage = errMsg.isEmpty()
                                                   ? DeckPdfExporter::tr("PDF export failed.")
                                                   : errMsg;
                        emit self->stateChanged();
                        emit self->progressChanged();
                        emit self->exportFailed(self->m_errorMessage);
                    }
                },
                Qt::QueuedConnection);
        }
    });

    m_worker = worker;
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_worker == worker) {
            m_worker = nullptr;
        }
    });
    worker->start();
}
