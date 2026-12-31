#include "VideoExporter.h"
#include "ExportPathUtils.h"

#include "AudioFilterChain.h"
#include "ChatModel.h"
#include "FfmpegLocator.h"
#include "FfmpegPlanBuilder.h"
#include "FfmpegProgressParser.h"
#include "SrtSubtitleWriter.h"
#include "TimelineEngine.h"
#include "TimelineModels.h"
#include "WhiteboardEngine.h"
#include "WhiteboardRenderer.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QSet>
#include <QThread>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <system_error>
#include <thread>
#include <vector>

namespace {

constexpr qsizetype kMaxStderrTailBytes = 16 * 1024;

struct ExportJob {
    quint64 generation = 0;
    std::shared_ptr<std::atomic<bool>> cancelToken;
    QString ffmpegExe;
    QString outputPath;
    QString archiveName;
    LibreConnect::ExportPreset preset = LibreConnect::ExportPreset::Telegram;
    int voiceEnhanceMode = 0;
    QString deepFilterCliPath;
    bool deepFilterEnabled = false;
    bool includeChatSubtitles = false;
    bool includeSpeechSubtitles = false;
    QVector<LibreConnect::TranscriptWord> speechWords;
    bool darkBoard = false;
    bool followPdfZoom = true;

    double totalDuration = 1.0;
    double trimStartSec = 0.0;
    double trimEndSec = 0.0;
    bool trimSilence = false;
    bool hasScreenshare = false;
    bool hasWhiteboard = false;
    LibreConnect::WebcamExportLayout webcamLayout = LibreConnect::WebcamExportLayout::Off;

    QVector<LibreConnect::MediaSegment> audioSegments;
    QVector<LibreConnect::MediaSegment> videoSegments;
    QVector<LibreConnect::MediaSegment> webcamSegments;
    QVector<LibreConnect::ChatEntry> chatMessages;
    LibreConnect::WhiteboardExportSnapshot wbSnapshot;
    std::shared_ptr<QTemporaryDir> sourceTempDir; // Keeps extracted FLV/PNG files alive even if user switches ZIP
};

void appendBoundedTail(QByteArray &tail, const QByteArray &chunk, qsizetype maxBytes = kMaxStderrTailBytes)
{
    if (chunk.isEmpty() || maxBytes <= 0) {
        return;
    }
    if (chunk.size() >= maxBytes) {
        tail = chunk.right(maxBytes);
        return;
    }
    tail.append(chunk);
    if (tail.size() > maxBytes) {
        tail.remove(0, tail.size() - maxBytes);
    }
}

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

class ScopedFfmpegProcess
{
public:
    ScopedFfmpegProcess() = default;
    ~ScopedFfmpegProcess() { terminateNow(); }

    ScopedFfmpegProcess(const ScopedFfmpegProcess &) = delete;
    ScopedFfmpegProcess &operator=(const ScopedFfmpegProcess &) = delete;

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

void paintAudioOnlyTitleCard(QImage &img, const QString &archiveName, double totalDuration)
{
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(img.rect(), QColor(QStringLiteral("#0b0e14")));

    const QRectF cardRect(img.width() * 0.14, img.height() * 0.24, img.width() * 0.72, img.height() * 0.52);
    p.setBrush(QColor(QStringLiteral("#111622")));
    p.setPen(QPen(QColor(QStringLiteral("#2563eb")), 2.0));
    p.drawRoundedRect(cardRect, 20.0, 20.0);

    QFont titleFont;
    titleFont.setPixelSize(img.height() / 22);
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(QColor(QStringLiteral("#f8fafc")));
    const QString title = QFileInfo(archiveName).completeBaseName();
    p.drawText(cardRect.adjusted(36, 40, -36, -80), Qt::AlignCenter | Qt::TextWordWrap, title);

    QFont subFont;
    subFont.setPixelSize(img.height() / 36);
    p.setFont(subFont);
    p.setPen(QColor(QStringLiteral("#93c5fd")));
    const int totalSec = std::max(0, static_cast<int>(std::floor(totalDuration)));
    const int h = totalSec / 3600;
    const int m = (totalSec % 3600) / 60;
    const int s = totalSec % 60;
    const QString durStr = h > 0
                               ? QStringLiteral("%1:%2:%3").arg(h, 2, 10, QLatin1Char('0')).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'))
                               : QStringLiteral("%1:%2").arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
    p.drawText(cardRect.adjusted(36, cardRect.height() - 88, -36, -24),
               Qt::AlignCenter,
               QStringLiteral("LibreConnect  •  %1").arg(durStr));
}

struct StreamProbeFlags {
    bool hasAudio = true;
    bool hasVideo = true;
};

QString resolveFfprobeExecutable(const QString &ffmpegExe)
{
    if (ffmpegExe.isEmpty()) {
        return {};
    }
    const QFileInfo fi(ffmpegExe);
    if (fi.isAbsolute() || ffmpegExe.contains(QLatin1Char('/')) || ffmpegExe.contains(QLatin1Char('\\'))) {
        const QString baseName = fi.suffix().isEmpty()
                                     ? QStringLiteral("ffprobe")
                                     : QStringLiteral("ffprobe.%1").arg(fi.suffix());
        const QString sibling = fi.dir().filePath(baseName);
        if (QFileInfo::exists(sibling)) {
            return sibling;
        }
    }
    return QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
}

StreamProbeFlags probeMediaStreams(const QString &ffmpegExe,
                                   const QString &ffprobeExe,
                                   const QString &filePath)
{
    StreamProbeFlags flags;
    if (filePath.isEmpty()) {
        return flags;
    }

    if (!ffprobeExe.isEmpty()) {
        ScopedFfmpegProcess scoped;
        QProcess &proc = scoped.process();
        proc.start(ffprobeExe,
                   {QStringLiteral("-v"), QStringLiteral("error"),
                    QStringLiteral("-analyzeduration"), QStringLiteral("20M"),
                    QStringLiteral("-probesize"), QStringLiteral("20M"),
                    QStringLiteral("-show_entries"), QStringLiteral("stream=codec_type,codec_name"),
                    QStringLiteral("-of"), QStringLiteral("csv=p=0"),
                    filePath});
        if (proc.waitForStarted(3000)
            && proc.waitForFinished(10000)
            && proc.exitStatus() == QProcess::NormalExit
            && proc.exitCode() == 0) {
            flags.hasAudio = false;
            flags.hasVideo = false;
            const QString out = QString::fromUtf8(proc.readAllStandardOutput());
            const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (const QString &rawLine : lines) {
                const QStringList cols = rawLine.trimmed().split(QLatin1Char(','), Qt::SkipEmptyParts);
                if (cols.size() < 2) {
                    continue;
                }
                QString codecType;
                QString codecName;
                if (cols.at(0).compare(QLatin1String("audio"), Qt::CaseInsensitive) == 0
                    || cols.at(0).compare(QLatin1String("video"), Qt::CaseInsensitive) == 0) {
                    codecType = cols.at(0).toLower();
                    codecName = cols.at(1).trimmed().toLower();
                } else if (cols.at(1).compare(QLatin1String("audio"), Qt::CaseInsensitive) == 0
                           || cols.at(1).compare(QLatin1String("video"), Qt::CaseInsensitive) == 0) {
                    codecType = cols.at(1).toLower();
                    codecName = cols.at(0).trimmed().toLower();
                } else {
                    continue;
                }
                if (codecName.isEmpty() || codecName == QLatin1String("none") || codecName == QLatin1String("unknown")) {
                    continue;
                }
                if (codecType == QLatin1String("audio")) {
                    flags.hasAudio = true;
                } else if (codecType == QLatin1String("video")) {
                    flags.hasVideo = true;
                }
            }
            return flags;
        }
        scoped.terminateNow();
    }

    if (ffmpegExe.isEmpty()) {
        return flags;
    }

    ScopedFfmpegProcess scoped;
    QProcess &proc = scoped.process();
    proc.start(ffmpegExe,
               {QStringLiteral("-hide_banner"),
                QStringLiteral("-analyzeduration"), QStringLiteral("20M"),
                QStringLiteral("-probesize"), QStringLiteral("20M"),
                QStringLiteral("-i"), filePath});
    if (!proc.waitForStarted(3000)
        || !proc.waitForFinished(10000)
        || proc.exitStatus() != QProcess::NormalExit) {
        scoped.terminateNow();
        return flags; // Fail open on transient probe timeout; let main FFmpeg pass decide.
    }
    const QString errText = QString::fromUtf8(proc.readAllStandardError());
    static const QRegularExpression audioRe(
        QStringLiteral(R"(Stream\s+#\d+:\d+[^:\n]*:\s*Audio:\s*(?!none\b|unknown\b)\S+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression videoRe(
        QStringLiteral(R"(Stream\s+#\d+:\d+[^:\n]*:\s*Video:\s*(?!none\b|unknown\b)\S+)"),
        QRegularExpression::CaseInsensitiveOption);
    flags.hasAudio = audioRe.match(errText).hasMatch();
    flags.hasVideo = videoRe.match(errText).hasMatch();
    return flags;
}

template <typename CancelFn>
QHash<QString, StreamProbeFlags> probeUniquePathsParallel(
    const QString &ffmpegExe,
    const QVector<QString> &uniquePaths,
    CancelFn &&isCancelled)
{
    QHash<QString, StreamProbeFlags> cache;
    if (uniquePaths.isEmpty() || ffmpegExe.isEmpty()) {
        return cache;
    }
    const QString ffprobeExe = resolveFfprobeExecutable(ffmpegExe);
    const size_t total = static_cast<size_t>(uniquePaths.size());
    QVector<StreamProbeFlags> results(uniquePaths.size());

    const int hwThreads = std::clamp(QThread::idealThreadCount(), 2, 8);
    const size_t workerCount = std::min<size_t>(total, static_cast<size_t>(hwThreads));
    std::atomic<size_t> nextIndex{0};

    auto workerLoop = [&]() {
        while (true) {
            if (isCancelled()) {
                break;
            }
            const size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
            if (idx >= total) {
                break;
            }
            results[static_cast<qsizetype>(idx)] = probeMediaStreams(
                ffmpegExe, ffprobeExe, uniquePaths.at(static_cast<qsizetype>(idx)));
        }
    };

    if (workerCount <= 1) {
        workerLoop();
    } else {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        for (size_t t = 0; t < workerCount; ++t) {
            threads.emplace_back(workerLoop);
        }
        for (auto &th : threads) {
            if (th.joinable()) {
                th.join();
            }
        }
    }

    cache.reserve(uniquePaths.size());
    for (qsizetype i = 0; i < uniquePaths.size(); ++i) {
        cache.insert(uniquePaths.at(i), results.at(i));
    }
    return cache;
}

QVector<LibreConnect::MediaSegment> filterSegmentsByProbeCache(
    const QVector<LibreConnect::MediaSegment> &segments,
    const QHash<QString, StreamProbeFlags> &probeCache,
    bool wantAudio)
{
    if (segments.isEmpty() || probeCache.isEmpty()) {
        return segments;
    }
    QVector<LibreConnect::MediaSegment> valid;
    valid.reserve(segments.size());
    for (const auto &seg : segments) {
        const auto it = probeCache.constFind(seg.filePath);
        const bool ok = (it == probeCache.cend())
                            ? true
                            : (wantAudio ? it.value().hasAudio : it.value().hasVideo);
        if (ok) {
            valid.push_back(seg);
        } else {
            qWarning() << "[VideoExporter] Skipping segment without decodable"
                       << (wantAudio ? "audio" : "video") << "stream:" << seg.fileName;
        }
    }
    return valid;
}

template <typename ProgressFn, typename CancelFn>
bool runDeepFilterPrepass(const QString &ffmpegExe,
                          const QString &deepFilterCliPath,
                          const QString &workTempRoot,
                          QVector<LibreConnect::MediaSegment> &segmentsInOut,
                          const ProgressFn &postProgress,
                          const CancelFn &isCancelled,
                          bool &cancelledOut)
{
    const QFileInfo cliFi(deepFilterCliPath);
    if (!cliFi.exists() || !cliFi.isFile() || segmentsInOut.isEmpty()) {
        return false;
    }

    const QString dfInDir = QDir(workTempRoot).filePath(QStringLiteral("df_in"));
    const QString dfOutDir = QDir(workTempRoot).filePath(QStringLiteral("df_out"));
    QDir().mkpath(dfInDir);
    QDir().mkpath(dfOutDir);

    auto runStepProcess = [&](const QString &exe, const QStringList &stepArgs) -> bool {
        ScopedFfmpegProcess scoped;
        QProcess &p = scoped.process();
        p.start(exe, stepArgs);
        if (!p.waitForStarted(8000)) {
            return false;
        }
        while (p.state() != QProcess::NotRunning) {
            if (isCancelled()) {
                cancelledOut = true;
                scoped.terminateNow();
                return false;
            }
            p.waitForFinished(120);
        }
        return !cancelledOut && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };

    QVector<LibreConnect::MediaSegment> processed = segmentsInOut;
    const int segCount = static_cast<int>(processed.size());
    for (int i = 0; i < segCount; ++i) {
        if (isCancelled()) {
            cancelledOut = true;
            return false;
        }
        postProgress(0.01 + 0.08 * (static_cast<double>(i) / std::max(1, segCount)),
                     VideoExporter::tr("DeepFilterNet3 studio denoising (part %1 of %2)...")
                         .arg(i + 1)
                         .arg(segCount),
                     QString(),
                     QString());

        const QString wavName = QStringLiteral("df_seg_%1.wav").arg(i);
        const QString wavInPath = QDir(dfInDir).filePath(wavName);
        const QString wavOutPath = QDir(dfOutDir).filePath(wavName);

        const QStringList toWavArgs = {
            QStringLiteral("-y"),
            QStringLiteral("-hide_banner"),
            QStringLiteral("-loglevel"), QStringLiteral("error"),
            QStringLiteral("-i"), processed.at(i).filePath,
            QStringLiteral("-vn"),
            QStringLiteral("-ar"), QStringLiteral("48000"),
            QStringLiteral("-ac"), QStringLiteral("1"),
            QStringLiteral("-c:a"), QStringLiteral("pcm_s16le"),
            wavInPath
        };
        if (!runStepProcess(ffmpegExe, toWavArgs)) {
            return false;
        }
        if (!runStepProcess(deepFilterCliPath, LibreConnect::buildDeepFilterCliArgs(wavInPath, dfOutDir))) {
            return false;
        }
        const QFileInfo outFi(wavOutPath);
        if (!outFi.exists() || outFi.size() <= 44) {
            return false;
        }
        processed[i].filePath = wavOutPath;
        QFile::remove(wavInPath);
    }

    segmentsInOut = std::move(processed);
    return true;
}

} // namespace

VideoExporter::VideoExporter(QObject *parent)
    : QObject(parent)
    , m_ffmpegExecutable(findFfmpegExecutable())
{
}

VideoExporter::~VideoExporter()
{
    m_alive->store(false, std::memory_order_release);
    cancelExportInternal(false);
    if (m_worker) {
        m_worker->wait(5000);
        m_worker = nullptr;
    }
}

QString VideoExporter::findFfmpegExecutable()
{
    return LibreConnect::FfmpegLocator::findFfmpegExecutable();
}

QString VideoExporter::formatBytes(qint64 bytes)
{
    QString raw;
    if (bytes < 1024 * 1024) {
        raw = QStringLiteral("%1 KB").arg(QString::number(static_cast<double>(bytes) / 1024.0, 'f', 1));
    } else {
        raw = QStringLiteral("%1 MB").arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 2));
    }
    return QStringLiteral("\u2066%1\u2069").arg(raw);
}

QString VideoExporter::formatDurationCompact(double seconds)
{
    const int total = std::max(0, static_cast<int>(std::llround(seconds)));
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    QString raw;
    if (h > 0) {
        raw = QStringLiteral("%1:%2:%3")
                  .arg(h, 2, 10, QLatin1Char('0'))
                  .arg(m, 2, 10, QLatin1Char('0'))
                  .arg(s, 2, 10, QLatin1Char('0'));
    } else {
        raw = QStringLiteral("%1:%2")
                  .arg(m, 2, 10, QLatin1Char('0'))
                  .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("\u2066%1\u2069").arg(raw);
}

QString VideoExporter::suggestOutputPath(TimelineEngine *engine,
                                         const QString &defaultDir,
                                         const QString &presetId) const
{
    QString baseName = QStringLiteral("libreconnect_export");
    QString dirPath = defaultDir.trimmed();

    QString archivePath;
    if (engine && engine->loaded()) {
        archivePath = engine->archivePath();
        const QFileInfo zipInfo(archivePath);
        if (!zipInfo.completeBaseName().isEmpty()) {
            baseName = zipInfo.completeBaseName();
        }
    }
    dirPath = LibreConnect::resolveExportDirectory(
        archivePath, dirPath, LibreConnect::ExportCategory::Media, false);

    const LibreConnect::ExportPreset preset = LibreConnect::parseExportPreset(presetId);
    const LibreConnect::PresetSpec spec = LibreConnect::presetSpec(preset);
    const QString suffix = (preset == LibreConnect::ExportPreset::AudioReview)
        ? QStringLiteral("_review")
        : QString();
    return QDir::cleanPath(QDir(dirPath).filePath(baseName + suffix + spec.extension));
}

QString VideoExporter::urlToLocalPath(const QString &pathOrUrl) const
{
    const QString trimmed = pathOrUrl.trimmed();
    if (trimmed.startsWith(QStringLiteral("file://"))) {
        return QDir::cleanPath(QUrl(trimmed).toLocalFile());
    }
    return trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
}

double VideoExporter::parseTimestampText(const QString &text) const
{
    double sec = -1.0;
    return LibreConnect::parseTimestampSeconds(text, &sec) ? sec : -1.0;
}

QString VideoExporter::formatTimestampText(double seconds) const
{
    return LibreConnect::formatTimestampSeconds(seconds);
}

void VideoExporter::resetStatus()
{
    if (m_exporting) {
        return;
    }
    m_completed = false;
    m_progress = 0.0;
    m_stageText.clear();
    m_speedText.clear();
    m_etaText.clear();
    m_outputSizeText.clear();
    m_errorMessage.clear();
    emit stateChanged();
    emit progressChanged();
}

void VideoExporter::cancelExport()
{
    cancelExportInternal(true);
}

void VideoExporter::cancelExportInternal(bool emitSignals)
{
    if (m_cancelToken) {
        m_cancelToken->store(true, std::memory_order_relaxed);
    }
    if (m_exporting) {
        m_stageText = tr("Canceling export...");
        if (emitSignals) {
            emit progressChanged();
        }
    }
}

void VideoExporter::openOutputFolder() const
{
    if (m_outputFilePath.isEmpty()) {
        return;
    }
    LibreConnect::revealInFileManager(m_outputFilePath);
}

void VideoExporter::openOutputFile() const
{
    if (m_outputFilePath.isEmpty() || !QFileInfo::exists(m_outputFilePath)) {
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_outputFilePath));
}

void VideoExporter::setDeepFilterCliPath(const QString &path)
{
    const QString clean = path.trimmed();
    if (m_deepFilterCliPath == clean) {
        return;
    }
    m_deepFilterCliPath = clean;
    emit deepFilterChanged();
}

void VideoExporter::setDeepFilterEnabled(bool enabled)
{
    if (m_deepFilterEnabled == enabled) {
        return;
    }
    m_deepFilterEnabled = enabled;
    emit deepFilterChanged();
}

void VideoExporter::startExport(TimelineEngine *engine,
                                const QString &outputPathOrUrl,
                                const QString &presetId,
                                int voiceEnhanceMode,
                                bool includeChatSubtitles,
                                bool darkBoard,
                                bool followPdfZoom,
                                bool includeSpeechSubtitles,
                                TranscriptEngine *transcriptEngine,
                                double trimStartSec,
                                double trimEndSec,
                                bool trimSilence,
                                const QString &webcamLayout)
{
    if (m_exporting) {
        return;
    }

    if (m_ffmpegExecutable.isEmpty()) {
        m_ffmpegExecutable = findFfmpegExecutable();
    }
    if (m_ffmpegExecutable.isEmpty()) {
#ifdef Q_OS_WIN
        constexpr bool kIsWindows = true;
#else
        constexpr bool kIsWindows = false;
#endif
        if constexpr (kIsWindows) {
            m_errorMessage = tr("FFmpeg was not found on your system. Install it with: winget install Gyan.FFmpeg — or place ffmpeg.exe on PATH or next to libreconnect.exe.");
        } else {
            m_errorMessage = tr("FFmpeg was not found on your system. Install it via your package manager (e.g. sudo apt install ffmpeg, sudo dnf install ffmpeg, or sudo pacman -S ffmpeg).");
        }
        emit stateChanged();
        emit exportFailed(m_errorMessage);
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

    const LibreConnect::ExportPreset preset = LibreConnect::parseExportPreset(presetId);
    const LibreConnect::PresetSpec spec = LibreConnect::presetSpec(preset);
    if (!outPath.endsWith(spec.extension, Qt::CaseInsensitive)) {
        outPath += spec.extension;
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
    ChatModel *chatModel = engine->chatModel();

    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    auto job = std::make_shared<ExportJob>();
    job->generation = ++m_jobGeneration;
    job->cancelToken = cancelToken;
    job->ffmpegExe = m_ffmpegExecutable;
    job->outputPath = outPath;
    job->archiveName = engine->archiveName();
    job->preset = preset;
    job->voiceEnhanceMode = static_cast<int>(LibreConnect::clampVoiceEnhanceMode(voiceEnhanceMode));
    job->deepFilterCliPath = m_deepFilterCliPath;
    job->deepFilterEnabled = m_deepFilterEnabled;
    const bool audioOnly = LibreConnect::isAudioOnlyPreset(preset);
    job->includeChatSubtitles = includeChatSubtitles && !audioOnly;
    job->includeSpeechSubtitles = includeSpeechSubtitles && !audioOnly;
    job->speechWords = (transcriptEngine && transcriptEngine->model()) ? transcriptEngine->model()->words() : QVector<LibreConnect::TranscriptWord>{};
    job->darkBoard = darkBoard;
    job->followPdfZoom = followPdfZoom;
    job->totalDuration = std::max(1.0, engine->totalDuration());
    job->trimStartSec = trimStartSec;
    job->trimEndSec = trimEndSec;
    job->trimSilence = trimSilence || (preset == LibreConnect::ExportPreset::AudioReview);
    job->hasScreenshare = engine->hasScreenshare();
    job->hasWhiteboard = wbEngine && wbEngine->hasContent();
    job->webcamLayout = audioOnly ? LibreConnect::WebcamExportLayout::Off
                                  : LibreConnect::parseWebcamExportLayout(webcamLayout);
    job->audioSegments = engine->audioSegments();
    job->videoSegments = engine->videoSegments();
    job->webcamSegments = engine->webcamSegments();
    job->chatMessages = chatModel ? chatModel->messages() : QVector<LibreConnect::ChatEntry>{};
    if (!job->hasScreenshare && job->hasWhiteboard && !audioOnly && wbEngine) {
        job->wbSnapshot = wbEngine->createExportSnapshot();
    }
    job->sourceTempDir = engine->tempDirHandle();

    m_cancelToken = cancelToken;
    m_exporting = true;
    m_completed = false;
    m_progress = 0.0;
    m_stageText = tr("Preparing export...");
    m_speedText.clear();
    m_etaText.clear();
    m_outputFilePath = outPath;
    m_outputSizeText.clear();
    m_errorMessage.clear();
    emit stateChanged();
    emit progressChanged();

    const QPointer<VideoExporter> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    auto postProgress = [self, alive, gen = job->generation](double prog,
                                                             const QString &stage,
                                                             const QString &speed,
                                                             const QString &eta) {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen, prog, stage, speed, eta]() {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_jobGeneration != gen || !self->m_exporting) {
                        return;
                    }
                    self->m_progress = std::clamp(prog, 0.0, 1.0);
                    self->m_stageText = stage;
                    self->m_speedText = speed;
                    self->m_etaText = eta;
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

        const auto isCancelled = [&job]() -> bool {
            return job->cancelToken && job->cancelToken->load(std::memory_order_relaxed);
        };

        const LibreConnect::ExportTrimRange trimRange =
            LibreConnect::normalizeTrimRange(job->trimStartSec, job->trimEndSec, job->totalDuration);

        QTemporaryDir workTemp;
        QString srtPath;
        if (job->includeChatSubtitles && !job->chatMessages.isEmpty() && workTemp.isValid()) {
            QVector<LibreConnect::ChatEntry> trimmedChat;
            if (trimRange.isTrimmed) {
                trimmedChat.reserve(job->chatMessages.size());
                for (LibreConnect::ChatEntry msg : job->chatMessages) {
                    if (msg.recordingTimeSec < trimRange.startSec || msg.recordingTimeSec > trimRange.endSec) {
                        continue;
                    }
                    msg.recordingTimeSec = std::max(0.0, msg.recordingTimeSec - trimRange.startSec);
                    trimmedChat.append(std::move(msg));
                }
            }
            const auto &chatSrc = trimRange.isTrimmed ? trimmedChat : job->chatMessages;
            const QString candidateSrt = QDir(workTemp.path()).filePath(QStringLiteral("chat.srt"));
            if (!chatSrc.isEmpty()
                && LibreConnect::writeChatSrtFile(chatSrc, trimRange.durationSec, candidateSrt)) {
                srtPath = candidateSrt;
            }
        }
        QString speechSrtPath;
        if (job->includeSpeechSubtitles && !job->speechWords.isEmpty() && workTemp.isValid()) {
            QVector<LibreConnect::TranscriptWord> trimmedWords;
            if (trimRange.isTrimmed) {
                trimmedWords.reserve(job->speechWords.size());
                for (LibreConnect::TranscriptWord w : job->speechWords) {
                    if (w.endSec < trimRange.startSec || w.startSec > trimRange.endSec) {
                        continue;
                    }
                    w.startSec = std::max(0.0, w.startSec - trimRange.startSec);
                    w.endSec = std::min(trimRange.durationSec, std::max(w.startSec, w.endSec - trimRange.startSec));
                    trimmedWords.append(std::move(w));
                }
            }
            const auto &wordsSrc = trimRange.isTrimmed ? trimmedWords : job->speechWords;
            const QString candidateSpeechSrt = QDir(workTemp.path()).filePath(QStringLiteral("speech.srt"));
            if (!wordsSrc.isEmpty()
                && LibreConnect::writeSpeechSrtFile(wordsSrc, trimRange.durationSec, candidateSpeechSrt)) {
                speechSrtPath = candidateSpeechSrt;
            }
        }

        const QString stagedPath = job->outputPath + QStringLiteral(".libreconnect.part");
        QFile::remove(stagedPath);

        const LibreConnect::VoiceEnhanceMode enhanceMode = LibreConnect::clampVoiceEnhanceMode(job->voiceEnhanceMode);
        QVector<LibreConnect::MediaSegment> inRangeWebcams;
        if (!LibreConnect::isAudioOnlyPreset(job->preset)
            && job->webcamLayout != LibreConnect::WebcamExportLayout::Off
            && !job->webcamSegments.isEmpty()) {
            inRangeWebcams.reserve(job->webcamSegments.size());
            for (const auto &wc : job->webcamSegments) {
                if (wc.endSec() <= trimRange.startSec + 0.05 || wc.recordingOffsetSec >= trimRange.endSec - 0.05) {
                    continue;
                }
                inRangeWebcams.push_back(wc);
            }
        }

        // Deduplicated parallel pre-flight probe across audio, screenshare, and active webcam segments.
        QVector<QString> uniqueProbePaths;
        QSet<QString> seenProbePaths;
        auto collectPaths = [&](const QVector<LibreConnect::MediaSegment> &segs) {
            for (const auto &seg : segs) {
                if (!seg.filePath.isEmpty() && !seenProbePaths.contains(seg.filePath)) {
                    seenProbePaths.insert(seg.filePath);
                    uniqueProbePaths.push_back(seg.filePath);
                }
            }
        };
        collectPaths(job->audioSegments);
        if (job->hasScreenshare) {
            collectPaths(job->videoSegments);
        }
        collectPaths(inRangeWebcams);

        const QHash<QString, StreamProbeFlags> probeCache =
            probeUniquePathsParallel(job->ffmpegExe, uniqueProbePaths, isCancelled);
        const QVector<LibreConnect::MediaSegment> decodableAudioSegments =
            filterSegmentsByProbeCache(job->audioSegments, probeCache, /*wantAudio=*/true);
        const QVector<LibreConnect::MediaSegment> decodableVideoSegments =
            job->hasScreenshare
                ? filterSegmentsByProbeCache(job->videoSegments, probeCache, /*wantAudio=*/false)
                : job->videoSegments;
        const QVector<LibreConnect::MediaSegment> decodableWebcamSegments =
            filterSegmentsByProbeCache(inRangeWebcams, probeCache, /*wantAudio=*/false);
        QVector<LibreConnect::MediaSegment> effectiveAudioSegments = decodableAudioSegments;
        bool skipDenoiserStage = false;

        if (enhanceMode == LibreConnect::VoiceEnhanceMode::Studio
            && job->deepFilterEnabled
            && !job->deepFilterCliPath.isEmpty()
            && !effectiveAudioSegments.isEmpty()
            && workTemp.isValid()) {
            skipDenoiserStage = runDeepFilterPrepass(
                job->ffmpegExe,
                job->deepFilterCliPath,
                workTemp.path(),
                effectiveAudioSegments,
                postProgress,
                isCancelled,
                cancelled);
            if (!cancelled && !skipDenoiserStage) {
                qWarning() << "[VideoExporter] DeepFilterNet3 CLI pre-pass failed; falling back to Layer 1 denoiser";
                effectiveAudioSegments = decodableAudioSegments;
            }
        }

        if (!cancelled) {
        const QString rnnModelPath = (enhanceMode == LibreConnect::VoiceEnhanceMode::Studio && !skipDenoiserStage)
                                         ? LibreConnect::ensureBundledRnnoiseModel()
                                         : QString();
        bool allowArnndn = (enhanceMode == LibreConnect::VoiceEnhanceMode::Studio && !skipDenoiserStage)
                           && !rnnModelPath.isEmpty()
                           && LibreConnect::probeFfmpegFilter(job->ffmpegExe, QStringLiteral("arnndn"));

        const bool isAudioPreset = LibreConnect::isAudioOnlyPreset(job->preset);
        const QString encodersOut = isAudioPreset
                                        ? QString()
                                        : LibreConnect::FfmpegLocator::queryEncodersOutput(job->ffmpegExe, true);

        LibreConnect::ExportPlanInput planInput;
        planInput.preset = job->preset;
        planInput.videoEncoder = isAudioPreset
                                     ? LibreConnect::VideoEncoderKind::Libx264
                                     : LibreConnect::selectVideoEncoderFromOutput(encodersOut);
        planInput.hasScreenshare = job->hasScreenshare && !decodableVideoSegments.isEmpty();
        planInput.hasWhiteboard = job->hasWhiteboard;
        planInput.webcamLayout = job->webcamLayout;
        planInput.voiceEnhanceMode = enhanceMode;
        planInput.rnnModelPath = rnnModelPath;
        planInput.allowArnndn = allowArnndn;
        planInput.skipDenoiserStage = skipDenoiserStage;
        planInput.totalDuration = job->totalDuration;
        planInput.trimStartSec = trimRange.isTrimmed ? trimRange.startSec : 0.0;
        planInput.trimEndSec = trimRange.isTrimmed ? trimRange.endSec : 0.0;
        planInput.trimSilence = job->trimSilence;
        planInput.audioSegments = effectiveAudioSegments;
        planInput.videoSegments = decodableVideoSegments;
        planInput.webcamSegments = decodableWebcamSegments;
        planInput.srtPath = srtPath;
        planInput.speechSrtPath = speechSrtPath;
        planInput.outputPath = stagedPath;

        const bool willBeWebcamMainStage = !isAudioPreset
                                           && !planInput.hasScreenshare
                                           && !planInput.hasWhiteboard
                                           && !decodableWebcamSegments.isEmpty();
        if (!isAudioPreset
            && !planInput.hasScreenshare
            && !willBeWebcamMainStage
            && decodableWebcamSegments.isEmpty()
            && workTemp.isValid()) {
            const LibreConnect::PresetSpec wbSpec = LibreConnect::presetSpec(job->preset);
            QVector<double> eventTimes;
            if (job->hasWhiteboard) {
                eventTimes.reserve(job->wbSnapshot.events.size());
                for (const auto &ev : job->wbSnapshot.events) {
                    eventTimes.push_back(ev.timeSec);
                }
            }
            const QVector<LibreConnect::WhiteboardKeyframeSpan> spans =
                LibreConnect::buildWhiteboardKeyframeSpans(
                    eventTimes, trimRange.startSec, trimRange.endSec, wbSpec.wbFps);

            const QString kfDir = QDir(workTemp.path()).filePath(QStringLiteral("wb_keyframes"));
            if (!spans.isEmpty() && QDir().mkpath(kfDir)) {
                WhiteboardEngine localWb;
                if (job->hasWhiteboard) {
                    localWb.loadFromExportSnapshot(job->wbSnapshot);
                }
                QImage frameImg(wbSpec.width, wbSpec.height, QImage::Format_ARGB32);
                if (!job->hasWhiteboard) {
                    paintAudioOnlyTitleCard(frameImg, job->archiveName, trimRange.durationSec);
                }

                QVector<LibreConnect::WhiteboardConcatEntry> concatEntries;
                concatEntries.reserve(spans.size());
                int lastAppliedIdx = -999999;
                int savedCount = 0;
                bool kfOk = true;
                QElapsedTimer kfThrottle;
                kfThrottle.start();

                for (qsizetype i = 0; i < spans.size(); ++i) {
                    if (isCancelled()) {
                        cancelled = true;
                        kfOk = false;
                        break;
                    }
                    const auto &span = spans.at(i);
                    bool needRender = (i == 0);
                    if (job->hasWhiteboard) {
                        localWb.updatePosition(span.sampleTimeSec);
                        if (i == 0 || localWb.appliedIndex() != lastAppliedIdx) {
                            lastAppliedIdx = localWb.appliedIndex();
                            needRender = true;
                        }
                    }

                    if (!needRender && !concatEntries.isEmpty()) {
                        concatEntries.last().durationSec += span.durationSec;
                    } else {
                        if (job->hasWhiteboard) {
                            QPainter painter(&frameImg);
                            WhiteboardRenderer::paintFrame(
                                &painter,
                                QRectF(0.0, 0.0, static_cast<double>(wbSpec.width), static_cast<double>(wbSpec.height)),
                                &localWb,
                                job->darkBoard,
                                job->followPdfZoom);
                        }
                        const QString imgPath = QDir(kfDir).filePath(
                            QStringLiteral("kf_%1.png").arg(savedCount++, 6, 10, QLatin1Char('0')));
                        // PNG quality=100 selects fastest zlib compression in Qt for high throughput.
                        if (!frameImg.save(imgPath, "PNG", 100)) {
                            kfOk = false;
                            break;
                        }
                        concatEntries.push_back(LibreConnect::WhiteboardConcatEntry{imgPath, span.durationSec});
                    }

                    if (kfThrottle.elapsed() >= 200) {
                        kfThrottle.restart();
                        const double frac = 0.01 + 0.34 * (static_cast<double>(i + 1) / static_cast<double>(spans.size()));
                        postProgress(frac,
                                     VideoExporter::tr("Rendering whiteboard and PDF frames..."),
                                     QString(),
                                     QString());
                    }
                }

                if (kfOk && !concatEntries.isEmpty()) {
                    const QString concatPath = QDir(workTemp.path()).filePath(QStringLiteral("slides.ffconcat"));
                    QFile concatFile(concatPath);
                    if (concatFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                        const QByteArray manifest = LibreConnect::formatFfconcatManifest(concatEntries).toUtf8();
                        if (concatFile.write(manifest) == manifest.size()) {
                            concatFile.close();
                            planInput.whiteboardConcatPath = concatPath;
                        }
                    }
                }
            }
        }

        if (!cancelled) {
        LibreConnect::FfmpegPlan plan = LibreConnect::buildFfmpegPlan(planInput);

        QElapsedTimer wallClock;
        wallClock.start();

        QByteArray stderrTail;

        auto tryPrepareFallback = [&]() -> bool {
            const QString stderrStr = QString::fromUtf8(stderrTail);
            const QString errLower = stderrStr.toLower();
            if (planInput.allowArnndn
                && (errLower.contains(QLatin1String("arnndn"))
                    || errLower.contains(QLatin1String("no such filter")))) {
                qWarning() << "[VideoExporter] arnndn failed in FFmpeg, retrying with afftdn fallback";
                QFile::remove(stagedPath);
                errMsg.clear();
                planInput.allowArnndn = false;
                plan = LibreConnect::buildFfmpegPlan(planInput);
                return true;
            }
            if (!isAudioPreset && LibreConnect::isVideoEncoderError(stderrStr)) {
                if (const auto nextEnc = LibreConnect::nextFallbackVideoEncoder(planInput.videoEncoder, encodersOut)) {
                    qWarning() << "[VideoExporter] video encoder failed in FFmpeg, retrying with fallback encoder";
                    QFile::remove(stagedPath);
                    errMsg.clear();
                    planInput.videoEncoder = *nextEnc;
                    plan = LibreConnect::buildFfmpegPlan(planInput);
                    return true;
                }
            }
            return false;
        };

        if (plan.pipeline == LibreConnect::ExportPipelineKind::AudioOnly
            || plan.pipeline == LibreConnect::ExportPipelineKind::Screenshare
            || plan.pipeline == LibreConnect::ExportPipelineKind::WhiteboardConcat) {
            const bool isAudioOnly = (plan.pipeline == LibreConnect::ExportPipelineKind::AudioOnly);
            const bool isWbConcat = (plan.pipeline == LibreConnect::ExportPipelineKind::WhiteboardConcat);
            const double progressFloor = isWbConcat ? 0.35 : 0.02;
            postProgress(progressFloor,
                         isAudioOnly
                             ? VideoExporter::tr("Mixing and building audio file...")
                             : (isWbConcat
                                    ? VideoExporter::tr("Rendering video...")
                                    : VideoExporter::tr("Rendering screen-share video with FFmpeg...")),
                         QString(),
                         QString());

            auto runFfmpegPass = [&](const QStringList &ffmpegArgs) {
                stderrTail.clear();
                ScopedFfmpegProcess scopedProc;
                QProcess &proc = scopedProc.process();
                proc.start(job->ffmpegExe, ffmpegArgs);
                if (!proc.waitForStarted(8000)) {
                    errMsg = VideoExporter::tr("Failed to start FFmpeg: %1").arg(proc.errorString());
                    return;
                }
                LibreConnect::FfmpegProgressParser progressParser;
                QElapsedTimer uiThrottle;
                uiThrottle.start();

                while (proc.state() != QProcess::NotRunning) {
                    if (isCancelled()) {
                        cancelled = true;
                        scopedProc.terminateNow();
                        break;
                    }
                    proc.waitForReadyRead(150);
                    progressParser.feed(proc.readAllStandardOutput());
                    appendBoundedTail(stderrTail, proc.readAllStandardError());

                    if (uiThrottle.elapsed() >= 220 && progressParser.outTimeSec() > 0.0) {
                        uiThrottle.restart();
                        const double elapsedSec = static_cast<double>(wallClock.elapsed()) / 1000.0;
                        const LibreConnect::ProgressEstimate est = LibreConnect::computeProgress(
                            progressParser.outTimeSec(),
                            trimRange.durationSec,
                            elapsedSec,
                            progressFloor,
                            0.98);
                        postProgress(est.fraction,
                                     isAudioOnly
                                         ? VideoExporter::tr("Exporting audio...")
                                         : VideoExporter::tr("Rendering video..."),
                                     progressParser.speedText(),
                                     est.hasEta ? VideoExporter::formatDurationCompact(est.remainingSec) : QString());
                    }
                }

                if (!cancelled) {
                    proc.waitForFinished(5000);
                    progressParser.feed(proc.readAllStandardOutput());
                    appendBoundedTail(stderrTail, proc.readAllStandardError());
                    if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
                        ok = true;
                    } else {
                        const QString stderrStr = QString::fromUtf8(stderrTail).trimmed();
                        errMsg = stderrStr.isEmpty()
                                     ? VideoExporter::tr("FFmpeg export stopped with exit code %1.").arg(proc.exitCode())
                                     : VideoExporter::tr("FFmpeg error: %1").arg(stderrStr.right(240));
                    }
                }
            };

            for (int attempt = 0; attempt < 4 && !ok && !cancelled; ++attempt) {
                if (attempt > 0) {
                    wallClock.restart();
                }
                runFfmpegPass(plan.arguments);
                if (!ok && !cancelled && !tryPrepareFallback()) {
                    break;
                }
            }
        } else {
            // Hybrid Offscreen Qt Whiteboard/PDF (or Audio Title Card) -> FFmpeg Raw Pipe
            const int outW = plan.spec.width;
            const int outH = plan.spec.height;
            const int fps = std::max(1, plan.fps);
            const qint64 totalFrames = std::max<qint64>(1, static_cast<qint64>(std::ceil(trimRange.durationSec * fps)));

            auto runWhiteboardPipePass = [&](const QStringList &ffmpegArgs) {
                stderrTail.clear();
                postProgress(0.01,
                             VideoExporter::tr("Starting whiteboard and PDF renderer..."),
                             QString(),
                             QString());

                ScopedFfmpegProcess scopedProc;
                QProcess &proc = scopedProc.process();
                proc.start(job->ffmpegExe, ffmpegArgs);
                if (!proc.waitForStarted(8000)) {
                    errMsg = VideoExporter::tr("Failed to start FFmpeg: %1").arg(proc.errorString());
                    return;
                }

                WhiteboardEngine localWb;
                if (job->hasWhiteboard) {
                    localWb.loadFromExportSnapshot(job->wbSnapshot);
                }

                QImage frameImg(outW, outH, QImage::Format_ARGB32);
                const qint64 frameBytes = static_cast<qint64>(frameImg.sizeInBytes());
                int lastAppliedIdx = -999999;

                if (!job->hasWhiteboard) {
                    paintAudioOnlyTitleCard(frameImg, job->archiveName, trimRange.durationSec);
                }

                QElapsedTimer uiThrottle;
                uiThrottle.start();
                bool writeFailed = false;

                for (qint64 f = 0; f < totalFrames; ++f) {
                    if (isCancelled()) {
                        cancelled = true;
                        scopedProc.terminateNow();
                        break;
                    }
                    appendBoundedTail(stderrTail, proc.readAllStandardError());
                    if (proc.state() != QProcess::Running) {
                        writeFailed = true;
                        break;
                    }

                    const double t = trimRange.startSec + static_cast<double>(f) / static_cast<double>(fps);
                    if (job->hasWhiteboard) {
                        localWb.updatePosition(t);
                        if (f == 0 || localWb.appliedIndex() != lastAppliedIdx) {
                            lastAppliedIdx = localWb.appliedIndex();
                            QPainter painter(&frameImg);
                            WhiteboardRenderer::paintFrame(&painter,
                                                           QRectF(0.0, 0.0, static_cast<double>(outW), static_cast<double>(outH)),
                                                           &localWb,
                                                           job->darkBoard,
                                                           job->followPdfZoom);
                        }
                    }

                    const char *rawPtr = reinterpret_cast<const char *>(frameImg.constBits());
                    qint64 writtenTotal = 0;
                    while (writtenTotal < frameBytes) {
                        if (isCancelled()) {
                            cancelled = true;
                            scopedProc.terminateNow();
                            break;
                        }
                        appendBoundedTail(stderrTail, proc.readAllStandardError());
                        const qint64 chunk = proc.write(rawPtr + writtenTotal, frameBytes - writtenTotal);
                        if (chunk < 0) {
                            writeFailed = true;
                            break;
                        }
                        writtenTotal += chunk;

                        while (proc.bytesToWrite() > frameBytes * 2) {
                            if (isCancelled()) {
                                cancelled = true;
                                scopedProc.terminateNow();
                                break;
                            }
                            appendBoundedTail(stderrTail, proc.readAllStandardError());
                            proc.waitForBytesWritten(200);
                            if (proc.state() != QProcess::Running) {
                                writeFailed = true;
                                break;
                            }
                        }
                        if (cancelled || writeFailed) {
                            break;
                        }
                    }
                    if (cancelled || writeFailed) {
                        break;
                    }

                    if (uiThrottle.elapsed() >= 240) {
                        uiThrottle.restart();
                        const double curSec = static_cast<double>(f + 1) / static_cast<double>(fps);
                        const double elapsedSec = static_cast<double>(wallClock.elapsed()) / 1000.0;
                        const LibreConnect::ProgressEstimate est = LibreConnect::computeProgress(
                            curSec,
                            trimRange.durationSec,
                            elapsedSec,
                            0.01,
                            0.96);
                        const QString spStr = est.rate > 0.05
                                                  ? QStringLiteral("\u2066%1x\u2069").arg(QString::number(est.rate, 'f', 1))
                                                  : QString();
                        postProgress(est.fraction,
                                     VideoExporter::tr("Rendering whiteboard and PDF frames..."),
                                     spStr,
                                     est.hasEta ? VideoExporter::formatDurationCompact(est.remainingSec) : QString());
                    }
                }

                if (!cancelled) {
                    postProgress(0.97,
                                 VideoExporter::tr("Finalizing MP4 file (FastStart)..."),
                                 QString(),
                                 QString());
                    proc.closeWriteChannel();
                    while (proc.state() != QProcess::NotRunning) {
                        if (isCancelled()) {
                            cancelled = true;
                            scopedProc.terminateNow();
                            break;
                        }
                        appendBoundedTail(stderrTail, proc.readAllStandardError());
                        proc.waitForFinished(250);
                    }
                    appendBoundedTail(stderrTail, proc.readAllStandardError());
                    if (!cancelled) {
                        if (!writeFailed && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
                            ok = true;
                        } else {
                            const QString stderrStr = QString::fromUtf8(stderrTail).trimmed();
                            errMsg = stderrStr.isEmpty()
                                         ? VideoExporter::tr("Video render stopped with FFmpeg error (code %1).").arg(proc.exitCode())
                                         : VideoExporter::tr("FFmpeg error: %1").arg(stderrStr.right(240));
                        }
                    }
                }
            };

            for (int attempt = 0; attempt < 4 && !ok && !cancelled; ++attempt) {
                if (attempt > 0) {
                    wallClock.restart();
                }
                runWhiteboardPipePass(plan.arguments);
                if (!ok && !cancelled && !tryPrepareFallback()) {
                    break;
                }
            }
        }
        } // if (!cancelled) after whiteboard keyframe pre-render
        }

        if (ok) {
            const QFileInfo stagedFi(stagedPath);
            if (stagedFi.exists() && stagedFi.size() > 1024) {
                QString renameErr;
                if (atomicReplaceFile(stagedPath, job->outputPath, renameErr)) {
                    finalBytes = stagedFi.size();
                } else {
                    ok = false;
                    errMsg = VideoExporter::tr("Failed to move final export file: %1").arg(renameErr);
                }
            } else {
                ok = false;
                errMsg = VideoExporter::tr("The output file was not created or its size is invalid.");
            }
        }

        if (!ok) {
            QFile::remove(stagedPath);
        }

        if (alive->load(std::memory_order_acquire)) {
            if (QCoreApplication *app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(
                    app,
                    [self, alive, gen = job->generation, ok, cancelled, errMsg, finalBytes, outPath = job->outputPath]() {
                        if (!alive->load(std::memory_order_acquire) || !self || self->m_jobGeneration != gen) {
                            return;
                        }
                        self->m_exporting = false;
                        if (ok) {
                            self->m_completed = true;
                            self->m_progress = 1.0;
                            self->m_stageText = VideoExporter::tr("Export completed successfully.");
                            self->m_speedText.clear();
                            self->m_etaText.clear();
                            self->m_outputSizeText = VideoExporter::formatBytes(finalBytes);
                            self->m_errorMessage.clear();
                            emit self->progressChanged();
                            emit self->stateChanged();
                            emit self->exportCompleted(outPath);
                        } else if (cancelled) {
                            self->m_completed = false;
                            self->m_progress = 0.0;
                            self->m_stageText = VideoExporter::tr("Export canceled.");
                            self->m_speedText.clear();
                            self->m_etaText.clear();
                            self->m_errorMessage.clear();
                            emit self->progressChanged();
                            emit self->stateChanged();
                        } else {
                            self->m_completed = false;
                            self->m_errorMessage = errMsg;
                            self->m_stageText.clear();
                            self->m_speedText.clear();
                            self->m_etaText.clear();
                            emit self->progressChanged();
                            emit self->stateChanged();
                            emit self->exportFailed(errMsg);
                        }
                    },
                    Qt::QueuedConnection);
            }
        }
    });

    m_worker = worker;
    connect(worker, &QThread::finished, this, [self, worker]() {
        if (self && self->m_worker == worker) {
            self->m_worker = nullptr;
        }
        worker->deleteLater();
    });
    worker->start();
}
