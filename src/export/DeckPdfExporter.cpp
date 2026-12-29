#include "DeckPdfExporter.h"

#include "AppSettings.h"
#include "DeckSlideExtractor.h"
#include "FfmpegLocator.h"
#include "TimelineEngine.h"
#include "TimelineModels.h"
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
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <system_error>

namespace {

struct DeckPdfJob {
    quint64 generation = 0;
    std::shared_ptr<std::atomic<bool>> cancelToken;
    QString ffmpegExe;
    QString outputPath;
    QString archiveName;
    double totalDuration = 1.0;
    bool includeAnnotations = true;
    bool includeHeaderFooter = true;
    bool darkBoard = false;
    bool hasWhiteboard = false;
    QVector<LibreConnect::DeckSlide> slides;
    QVector<LibreConnect::MediaSegment> videoSegments;
    LibreConnect::WhiteboardExportSnapshot wbSnapshot;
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

template <typename CancelFn>
QImage extractVideoFrameViaFfmpeg(const QString &ffmpegExe,
                                  const QString &videoPath,
                                  double offsetSec,
                                  const CancelFn &isCancelled,
                                  bool &cancelledOut,
                                  QString &errorOut)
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
    if (m_worker) {
        m_worker->wait(5000);
        m_worker = nullptr;
    }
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
    LibreConnect::WhiteboardExportSnapshot snap;
    if (mode != LibreConnect::DeckExportSourceMode::Bookmarks
        && engine->whiteboardEngine()
        && engine->whiteboardEngine()->hasContent()) {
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
                                  bool darkBoard)
{
    if (m_exporting) {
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
    const QVector<LibreConnect::DeckSlide> slides = LibreConnect::collectDeckSlides(
        wbSnap,
        bookmarks,
        engine->totalDuration(),
        hasScreenshare,
        mode);

    if (slides.isEmpty()) {
        if (mode == LibreConnect::DeckExportSourceMode::Bookmarks) {
            m_errorMessage = tr("No bookmarks are saved for this session. Press B during playback to add bookmarks first.");
        } else if (hasScreenshare && !hasWhiteboard) {
            m_errorMessage = tr("This recording uses screen share without native slides. Switch source to Bookmarks and press B during playback to capture slides.");
        } else {
            m_errorMessage = tr("No slides or whiteboard pages were found in this session.");
        }
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    const bool needsFfmpeg = std::any_of(slides.cbegin(), slides.cend(), [](const LibreConnect::DeckSlide &s) {
        return s.isScreenshare;
    });
    if (needsFfmpeg && m_ffmpegExecutable.isEmpty()) {
        m_ffmpegExecutable = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    }
    if (needsFfmpeg && m_ffmpegExecutable.isEmpty()) {
#ifdef Q_OS_WIN
        m_errorMessage = tr("FFmpeg was not found on your system. Install it with: winget install Gyan.FFmpeg — or place ffmpeg.exe on PATH or next to libreconnect.exe.");
#else
        m_errorMessage = tr("FFmpeg was not found on your system. Install it via your package manager (e.g. sudo apt install ffmpeg, sudo dnf install ffmpeg, or sudo pacman -S ffmpeg).");
#endif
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
    job->archiveName = engine->archiveName();
    job->totalDuration = std::max(1.0, engine->totalDuration());
    job->includeAnnotations = includeAnnotations;
    job->includeHeaderFooter = includeHeaderFooter;
    job->darkBoard = darkBoard;
    job->hasWhiteboard = hasWhiteboard;
    job->slides = slides;
    job->videoSegments = engine->videoSegments();
    job->wbSnapshot = std::move(wbSnap);
    job->sourceTempDir = engine->tempDirHandle();

    m_cancelToken = cancelToken;
    m_exporting = true;
    m_completed = false;
    m_progress = 0.0;
    m_stageText = tr("Preparing PDF deck (%1 slides)...").arg(slides.size());
    m_outputFilePath = outPath;
    m_outputSizeText.clear();
    m_exportedSlideCount = 0;
    m_errorMessage.clear();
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

        const auto isCancelled = [&job]() -> bool {
            return job->cancelToken && job->cancelToken->load(std::memory_order_relaxed);
        };

        const QString stagedPath = job->outputPath + QStringLiteral(".libreconnect.part");
        QFile::remove(stagedPath);

        {
            QPdfWriter writer(stagedPath);
            writer.setTitle(QFileInfo(job->archiveName).completeBaseName());
            writer.setCreator(QStringLiteral("LibreConnect"));
            writer.setResolution(150);

            // 16:9 widescreen page (297mm x 167.0625mm) in Portrait orientation so width > height is preserved identically across Qt 6.4-6.8.
            const QPageSize pageSize(QSizeF(297.0, 167.0625),
                                     QPageSize::Millimeter,
                                     QStringLiteral("Widescreen 16:9"));
            writer.setPageLayout(QPageLayout(pageSize, QPageLayout::Portrait, QMarginsF(0.0, 0.0, 0.0, 0.0)));

            QPainter painter;
            if (!painter.begin(&writer)) {
                errMsg = DeckPdfExporter::tr("Failed to open PDF file for writing.");
            } else {
                WhiteboardEngine localWb;
                if (job->hasWhiteboard) {
                    localWb.loadFromExportSnapshot(job->wbSnapshot);
                }

                const int totalSlides = static_cast<int>(job->slides.size());
                const QRectF fullPage(0.0, 0.0, static_cast<double>(writer.width()), static_cast<double>(writer.height()));
                const double footerH = job->includeHeaderFooter ? std::max(34.0, fullPage.height() * 0.045) : 0.0;
                const QRectF contentRect(0.0, 0.0, fullPage.width(), std::max(1.0, fullPage.height() - footerH));
                const QRectF footerRect(0.0, contentRect.bottom(), fullPage.width(), footerH);

                ok = true;
                for (int i = 0; i < totalSlides; ++i) {
                    if (isCancelled()) {
                        cancelled = true;
                        ok = false;
                        break;
                    }

                    postProgress(static_cast<double>(i) / std::max(1, totalSlides),
                                 DeckPdfExporter::tr("Rendering slide %1 of %2...").arg(i + 1).arg(totalSlides));

                    if (i > 0 && !writer.newPage()) {
                        errMsg = DeckPdfExporter::tr("Failed to append page %1 to PDF.").arg(i + 1);
                        ok = false;
                        break;
                    }

                    const LibreConnect::DeckSlide &slide = job->slides.at(i);
                    if (slide.isScreenshare) {
                        const auto segMatch = LibreConnect::resolveVideoSegmentAt(job->videoSegments, slide.captureSec);
                        if (!segMatch) {
                            errMsg = DeckPdfExporter::tr("No screen-share video segment covers timestamp %1.")
                                         .arg(DeckPdfExporter::formatTimestamp(slide.captureSec));
                            ok = false;
                            break;
                        }
                        QString frameErr;
                        const QImage frame = extractVideoFrameViaFfmpeg(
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
                        if (frame.isNull()) {
                            errMsg = frameErr.isEmpty()
                                         ? DeckPdfExporter::tr("Failed to capture video frame at %1.")
                                               .arg(DeckPdfExporter::formatTimestamp(slide.captureSec))
                                         : DeckPdfExporter::tr("FFmpeg frame capture failed: %1").arg(frameErr);
                            ok = false;
                            break;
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
                    postProgress(static_cast<double>(i + 1) / std::max(1, totalSlides),
                                 DeckPdfExporter::tr("Rendered slide %1 of %2").arg(i + 1).arg(totalSlides));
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
                [self, alive, gen = job->generation, ok, cancelled, errMsg, finalBytes, renderedPages, outPath = job->outputPath]() {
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
                        emit self->stateChanged();
                        emit self->progressChanged();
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
