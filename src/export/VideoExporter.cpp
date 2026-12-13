#include "VideoExporter.h"

#include "ChatModel.h"
#include "TimelineEngine.h"
#include "TimelineModels.h"
#include "WhiteboardEngine.h"
#include "WhiteboardRenderer.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QMetaObject>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

struct ExportJob {
    quint64 generation = 0;
    QString ffmpegExe;
    QString outputPath;
    QString archiveName;
    QString presetId; // "telegram" | "hd" | "audio"
    bool voiceBoost = false;
    bool includeChatSubtitles = false;
    bool darkBoard = false;
    bool followPdfZoom = true;

    double totalDuration = 1.0;
    bool hasScreenshare = false;
    bool hasWhiteboard = false;

    QVector<LibreConnect::MediaSegment> audioSegments;
    QVector<LibreConnect::MediaSegment> videoSegments;
    QVector<LibreConnect::ChatEntry> chatMessages;
    LibreConnect::WhiteboardExportSnapshot wbSnapshot;
    std::shared_ptr<QTemporaryDir> sourceTempDir; // Keeps extracted FLV/PNG files alive even if user switches ZIP
};

QString formatSrtTime(double sec)
{
    const qint64 totalMs = std::max<qint64>(0, static_cast<qint64>(std::llround(sec * 1000.0)));
    const qint64 ms = totalMs % 1000;
    const qint64 totalSec = totalMs / 1000;
    const qint64 s = totalSec % 60;
    const qint64 m = (totalSec / 60) % 60;
    const qint64 h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3,%4")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(ms, 3, 10, QLatin1Char('0'));
}

bool writeChatSrt(const QVector<LibreConnect::ChatEntry> &messages,
                  double totalDuration,
                  const QString &srtPath)
{
    if (messages.isEmpty()) {
        return false;
    }
    QFile f(srtPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }
    QTextStream out(&f);
    out.setEncoding(QStringConverter::Utf8);

    int idx = 0;
    for (int i = 0; i < messages.size(); ++i) {
        const auto &msg = messages.at(i);
        const QString cleanText = msg.text.trimmed();
        if (cleanText.isEmpty()) {
            continue;
        }
        const double startSec = std::clamp(msg.recordingTimeSec, 0.0, std::max(0.0, totalDuration - 0.5));
        double endSec = startSec + 5.0;
        if (i + 1 < messages.size()) {
            const double nextSec = messages.at(i + 1).recordingTimeSec;
            if (nextSec > startSec + 1.5) {
                endSec = std::min(endSec, nextSec - 0.1);
            }
        }
        endSec = std::clamp(endSec, startSec + 1.5, std::max(startSec + 1.5, totalDuration));

        ++idx;
        out << idx << "\n";
        out << formatSrtTime(startSec) << " --> " << formatSrtTime(endSec) << "\n";
        if (!msg.sender.trimmed().isEmpty()) {
            out << msg.sender.trimmed() << ": " << cleanText << "\n\n";
        } else {
            out << cleanText << "\n\n";
        }
    }
    f.close();
    return idx > 0;
}

QString buildAudioFilterGraph(int firstAudioInputIdx,
                              const QVector<LibreConnect::MediaSegment> &audioSegments,
                              bool voiceBoost)
{
    QStringList parts;
    const int count = audioSegments.size();

    if (count == 0) {
        parts << QStringLiteral("anullsrc=channel_layout=mono:sample_rate=44100[amixed]");
    } else if (count == 1) {
        const qint64 delayMs = std::max<qint64>(0, static_cast<qint64>(std::llround(audioSegments.at(0).recordingOffsetSec * 1000.0)));
        if (delayMs > 0) {
            parts << QStringLiteral("[%1:a]aresample=44100:async=1,adelay=delays=%2:all=1[amixed]").arg(firstAudioInputIdx).arg(delayMs);
        } else {
            parts << QStringLiteral("[%1:a]aresample=44100:async=1[amixed]").arg(firstAudioInputIdx);
        }
    } else {
        QString mixInputs;
        for (int i = 0; i < count; ++i) {
            const int inIdx = firstAudioInputIdx + i;
            const qint64 delayMs = std::max<qint64>(0, static_cast<qint64>(std::llround(audioSegments.at(i).recordingOffsetSec * 1000.0)));
            if (delayMs > 0) {
                parts << QStringLiteral("[%1:a]aresample=44100:async=1,adelay=delays=%2:all=1[a%3]").arg(inIdx).arg(delayMs).arg(i);
            } else {
                parts << QStringLiteral("[%1:a]aresample=44100:async=1[a%2]").arg(inIdx).arg(i);
            }
            mixInputs += QStringLiteral("[a%1]").arg(i);
        }
        parts << QStringLiteral("%1amix=inputs=%2:duration=longest:dropout_transition=0:normalize=0[amixed]")
                     .arg(mixInputs)
                     .arg(count);
    }

    if (voiceBoost && count > 0) {
        parts << QStringLiteral("[amixed]highpass=f=80,dynaudnorm=f=150:g=15:p=0.9[aout]");
    } else {
        parts << QStringLiteral("[amixed]anull[aout]");
    }

    return parts.join(QLatin1Char(';'));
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

} // namespace

VideoExporter::VideoExporter(QObject *parent)
    : QObject(parent)
    , m_ffmpegExecutable(findFfmpegExecutable())
{
}

VideoExporter::~VideoExporter()
{
    cancelExport();
    if (m_worker) {
        m_worker->wait(5000);
        m_worker = nullptr;
    }
}

QString VideoExporter::findFfmpegExecutable()
{
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QStringList candidates = {
        appDir + QStringLiteral("/ffmpeg.exe"),
        appDir + QStringLiteral("/bin/ffmpeg.exe")
    };
#else
    const QStringList candidates = {
        appDir + QStringLiteral("/ffmpeg"),
        appDir + QStringLiteral("/bin/ffmpeg")
    };
#endif
    for (const QString &candidate : candidates) {
        const QFileInfo fi(candidate);
        if (fi.exists() && fi.isFile()) {
            return fi.absoluteFilePath();
        }
    }
    return QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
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

    if (engine && engine->loaded()) {
        const QFileInfo zipInfo(engine->archivePath());
        if (!zipInfo.completeBaseName().isEmpty()) {
            baseName = zipInfo.completeBaseName();
        }
        if (zipInfo.exists() && !zipInfo.absolutePath().isEmpty()) {
            dirPath = zipInfo.absolutePath();
        }
    }

    if (dirPath.isEmpty()) {
        dirPath = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        if (dirPath.isEmpty()) {
            dirPath = QDir::homePath();
        }
    }

    const QString ext = (presetId == QLatin1String("audio")) ? QStringLiteral(".m4a") : QStringLiteral(".mp4");
    return QDir::cleanPath(QDir(dirPath).filePath(baseName + ext));
}

QString VideoExporter::urlToLocalPath(const QString &pathOrUrl) const
{
    const QString trimmed = pathOrUrl.trimmed();
    if (trimmed.startsWith(QStringLiteral("file://"))) {
        return QDir::cleanPath(QUrl(trimmed).toLocalFile());
    }
    return trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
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
    m_cancelRequested.store(true);
    if (m_exporting) {
        m_stageText = tr("در حال لغو خروجی...");
        emit progressChanged();
    }
}

void VideoExporter::openOutputFolder() const
{
    if (m_outputFilePath.isEmpty()) {
        return;
    }
    const QString dir = QFileInfo(m_outputFilePath).absolutePath();
    if (!dir.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    }
}

void VideoExporter::openOutputFile() const
{
    if (m_outputFilePath.isEmpty() || !QFileInfo::exists(m_outputFilePath)) {
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_outputFilePath));
}

void VideoExporter::startExport(TimelineEngine *engine,
                                const QString &outputPathOrUrl,
                                const QString &presetId,
                                bool voiceBoost,
                                bool includeChatSubtitles,
                                bool darkBoard,
                                bool followPdfZoom)
{
    if (m_exporting) {
        return;
    }

    if (m_ffmpegExecutable.isEmpty()) {
        m_ffmpegExecutable = findFfmpegExecutable();
    }
    if (m_ffmpegExecutable.isEmpty()) {
        m_errorMessage = tr("ابزار FFmpeg روی سیستم پیدا نشد. در اوبونتو با دستور sudo apt install ffmpeg نصب کنید.");
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    if (!engine || !engine->loaded()) {
        m_errorMessage = tr("ابتدا یک فایل زیپ کلاس را در پخش‌کننده باز کنید.");
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    QString outPath = outputPathOrUrl.trimmed();
    if (outPath.startsWith(QStringLiteral("file://"))) {
        outPath = QUrl(outPath).toLocalFile();
    }
    if (outPath.isEmpty()) {
        m_errorMessage = tr("مسیر ذخیرهٔ فایل خروجی مشخص نشده است.");
        emit stateChanged();
        emit exportFailed(m_errorMessage);
        return;
    }

    const QString requiredExt = (presetId == QLatin1String("audio")) ? QStringLiteral(".m4a") : QStringLiteral(".mp4");
    if (!outPath.endsWith(requiredExt, Qt::CaseInsensitive)) {
        outPath += requiredExt;
    }
    outPath = QDir::cleanPath(outPath);

    QDir().mkpath(QFileInfo(outPath).absolutePath());

    auto job = std::make_shared<ExportJob>();
    job->generation = ++m_jobGeneration;
    job->ffmpegExe = m_ffmpegExecutable;
    job->outputPath = outPath;
    job->archiveName = engine->archiveName();
    job->presetId = presetId;
    job->voiceBoost = voiceBoost;
    job->includeChatSubtitles = includeChatSubtitles && (presetId != QLatin1String("audio"));
    job->darkBoard = darkBoard;
    job->followPdfZoom = followPdfZoom;
    job->totalDuration = std::max(1.0, engine->totalDuration());
    job->hasScreenshare = engine->hasScreenshare();
    job->hasWhiteboard = engine->whiteboardEngine()->hasContent();
    job->audioSegments = engine->audioSegments();
    job->videoSegments = engine->videoSegments();
    job->chatMessages = engine->chatModel()->messages();
    if (!job->hasScreenshare && job->hasWhiteboard && presetId != QLatin1String("audio")) {
        job->wbSnapshot = engine->whiteboardEngine()->createExportSnapshot();
    }
    job->sourceTempDir = engine->tempDirHandle();

    m_cancelRequested.store(false);
    m_exporting = true;
    m_completed = false;
    m_progress = 0.0;
    m_stageText = tr("در حال آماده‌سازی خروجی...");
    m_speedText.clear();
    m_etaText.clear();
    m_outputFilePath = outPath;
    m_outputSizeText.clear();
    m_errorMessage.clear();
    emit stateChanged();
    emit progressChanged();

    auto postProgress = [this, gen = job->generation](double prog, const QString &stage, const QString &speed, const QString &eta) {
        QMetaObject::invokeMethod(
            this,
            [this, gen, prog, stage, speed, eta]() {
                if (m_jobGeneration != gen || !m_exporting) {
                    return;
                }
                m_progress = std::clamp(prog, 0.0, 1.0);
                m_stageText = stage;
                m_speedText = speed;
                m_etaText = eta;
                emit progressChanged();
            },
            Qt::QueuedConnection);
    };

    QThread *worker = QThread::create([this, job, postProgress]() {
        bool ok = false;
        bool cancelled = false;
        QString errMsg;
        qint64 finalBytes = 0;

        QTemporaryDir workTemp;
        QString srtPath;
        bool hasSrt = false;
        if (job->includeChatSubtitles && !job->chatMessages.isEmpty() && workTemp.isValid()) {
            srtPath = QDir(workTemp.path()).filePath(QStringLiteral("chat.srt"));
            hasSrt = writeChatSrt(job->chatMessages, job->totalDuration, srtPath);
        }

        const bool isAudioOnly = (job->presetId == QLatin1String("audio"));
        const bool isHd = (job->presetId == QLatin1String("hd"));
        const int outW = isHd ? 1920 : 1280;
        const int outH = isHd ? 1080 : 720;
        const int crf = isHd ? 23 : 27;
        const QString audioBitrate = isHd ? QStringLiteral("96k") : QStringLiteral("64k");
        const QString audioChannels = isHd ? QStringLiteral("2") : QStringLiteral("1");

        QElapsedTimer wallClock;
        wallClock.start();

        // Remove any previous output file before starting
        QFile::remove(job->outputPath);

        if (isAudioOnly || job->hasScreenshare) {
            // === PIPELINE 1 (Audio-Only M4A) & PIPELINE 2 (Pure FFmpeg Screenshare MP4) ===
            const int fps = isHd ? 20 : 15;
            QStringList args;
            args << QStringLiteral("-y")
                 << QStringLiteral("-hide_banner")
                 << QStringLiteral("-loglevel") << QStringLiteral("error")
                 << QStringLiteral("-progress") << QStringLiteral("pipe:1")
                 << QStringLiteral("-nostats");

            int nextInputIdx = 0;
            const int firstVideoIdx = nextInputIdx;
            if (!isAudioOnly) {
                for (const auto &v : job->videoSegments) {
                    args << QStringLiteral("-i") << v.filePath;
                    ++nextInputIdx;
                }
            }
            const int firstAudioIdx = nextInputIdx;
            for (const auto &a : job->audioSegments) {
                args << QStringLiteral("-i") << a.filePath;
                ++nextInputIdx;
            }
            int srtInputIdx = -1;
            if (hasSrt) {
                srtInputIdx = nextInputIdx;
                args << QStringLiteral("-sub_charenc") << QStringLiteral("UTF-8")
                     << QStringLiteral("-i") << srtPath;
                ++nextInputIdx;
            }

            QStringList filterParts;
            QString videoOutLabel;
            if (!isAudioOnly) {
                const QString durStr = QString::number(job->totalDuration, 'f', 3);
                filterParts << QStringLiteral("color=c=#0b0e14:s=%1x%2:r=%3:d=%4[base0]")
                                   .arg(outW)
                                   .arg(outH)
                                   .arg(fps)
                                   .arg(durStr);

                for (int k = 0; k < job->videoSegments.size(); ++k) {
                    const auto &v = job->videoSegments.at(k);
                    const QString offStr = QString::number(std::max(0.0, v.recordingOffsetSec), 'f', 3);
                    const QString endStr = QString::number(std::max(v.recordingOffsetSec + 0.1, v.endSec()), 'f', 3);
                    filterParts << QStringLiteral("[%1:v]scale=%2:%3:force_original_aspect_ratio=decrease,"
                                                  "pad=%2:%3:(ow-iw)/2:(oh-ih)/2:color=#0b0e14,"
                                                  "fps=%4,setpts=PTS-STARTPTS+%5/TB[v%6]")
                                       .arg(firstVideoIdx + k)
                                       .arg(outW)
                                       .arg(outH)
                                       .arg(fps)
                                       .arg(offStr)
                                       .arg(k);
                    filterParts << QStringLiteral("[base%1][v%2]overlay=eof_action=pass:enable='between(t,%3,%4)'[base%5]")
                                       .arg(k)
                                       .arg(k)
                                       .arg(offStr)
                                       .arg(endStr)
                                       .arg(k + 1);
                }
                videoOutLabel = QStringLiteral("[base%1]").arg(job->videoSegments.size());
            }

            filterParts << buildAudioFilterGraph(firstAudioIdx, job->audioSegments, job->voiceBoost);
            args << QStringLiteral("-filter_complex") << filterParts.join(QLatin1Char(';'));

            if (!isAudioOnly) {
                args << QStringLiteral("-map") << videoOutLabel
                     << QStringLiteral("-c:v") << QStringLiteral("libx264")
                     << QStringLiteral("-preset") << QStringLiteral("veryfast")
                     << QStringLiteral("-tune") << QStringLiteral("stillimage")
                     << QStringLiteral("-crf") << QString::number(crf)
                     << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
            }

            args << QStringLiteral("-map") << QStringLiteral("[aout]")
                 << QStringLiteral("-c:a") << QStringLiteral("aac")
                 << QStringLiteral("-b:a") << audioBitrate
                 << QStringLiteral("-ac") << audioChannels
                 << QStringLiteral("-ar") << QStringLiteral("44100");

            if (hasSrt && srtInputIdx >= 0) {
                args << QStringLiteral("-map") << QStringLiteral("%1:0").arg(srtInputIdx)
                     << QStringLiteral("-c:s") << QStringLiteral("mov_text")
                     << QStringLiteral("-metadata:s:s:0") << QStringLiteral("language=fas")
                     << QStringLiteral("-metadata:s:s:0") << QStringLiteral("title=Chat");
            }

            args << QStringLiteral("-t") << QString::number(job->totalDuration, 'f', 3)
                 << QStringLiteral("-movflags") << QStringLiteral("+faststart")
                 << job->outputPath;

            postProgress(0.02,
                         isAudioOnly ? tr("در حال میکس و ساخت فایل صوتی...") : tr("در حال رندر ویدیوی اسکرین‌شیر با FFmpeg..."),
                         QString(),
                         QString());

            QProcess proc;
            proc.start(job->ffmpegExe, args);
            if (!proc.waitForStarted(8000)) {
                errMsg = tr("اجرای FFmpeg با خطا مواجه شد: %1").arg(proc.errorString());
            } else {
                QByteArray lineBuf;
                QString curSpeed;
                double curOutSec = 0.0;
                QElapsedTimer uiThrottle;
                uiThrottle.start();

                while (proc.state() != QProcess::NotRunning) {
                    if (m_cancelRequested.load()) {
                        cancelled = true;
                        terminateProcessSafely(proc);
                        break;
                    }
                    proc.waitForReadyRead(150);
                    lineBuf += proc.readAllStandardOutput();
                    int nl = -1;
                    while ((nl = lineBuf.indexOf('\n')) >= 0) {
                        const QString line = QString::fromUtf8(lineBuf.left(nl)).trimmed();
                        lineBuf.remove(0, nl + 1);
                        if (line.startsWith(QStringLiteral("out_time_us="))) {
                            const qint64 us = line.mid(12).toLongLong();
                            if (us > 0) {
                                curOutSec = static_cast<double>(us) / 1000000.0;
                            }
                        } else if (line.startsWith(QStringLiteral("speed="))) {
                            const QString sp = line.mid(6).trimmed();
                            if (sp != QLatin1String("N/A") && !sp.isEmpty()) {
                                curSpeed = QStringLiteral("\u2066%1\u2069").arg(sp);
                            }
                        }
                    }

                    if (uiThrottle.elapsed() >= 220 && curOutSec > 0.0) {
                        uiThrottle.restart();
                        const double frac = std::clamp(curOutSec / job->totalDuration, 0.02, 0.98);
                        const double elapsedSec = std::max(0.1, static_cast<double>(wallClock.elapsed()) / 1000.0);
                        const double rate = curOutSec / elapsedSec;
                        const double remainSec = (rate > 0.05) ? std::max(0.0, (job->totalDuration - curOutSec) / rate) : 0.0;
                        postProgress(frac,
                                     isAudioOnly ? tr("در حال خروجی صدا...") : tr("در حال رندر ویدیو..."),
                                     curSpeed,
                                     remainSec > 0.5 ? formatDurationCompact(remainSec) : QString());
                    }
                }

                if (!cancelled) {
                    proc.waitForFinished(5000);
                    if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
                        ok = true;
                    } else {
                        const QString stderrStr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
                        errMsg = stderrStr.isEmpty()
                                     ? tr("خروجی FFmpeg با کد خطای %1 متوقف شد.").arg(proc.exitCode())
                                     : tr("خطای FFmpeg: %1").arg(stderrStr.left(240));
                    }
                }
            }
        } else {
            // === PIPELINE 3: Hybrid Offscreen Qt Whiteboard/PDF (or Audio Title Card) -> FFmpeg Raw Pipe ===
            const int fps = isHd ? 15 : 10;
            const qint64 totalFrames = std::max<qint64>(1, static_cast<qint64>(std::ceil(job->totalDuration * fps)));

            QStringList args;
            args << QStringLiteral("-y")
                 << QStringLiteral("-hide_banner")
                 << QStringLiteral("-loglevel") << QStringLiteral("error")
                 << QStringLiteral("-f") << QStringLiteral("rawvideo")
                 << QStringLiteral("-pix_fmt") << QStringLiteral("bgra")
                 << QStringLiteral("-s") << QStringLiteral("%1x%2").arg(outW).arg(outH)
                 << QStringLiteral("-r") << QString::number(fps)
                 << QStringLiteral("-i") << QStringLiteral("pipe:0");

            const int firstAudioIdx = 1;
            int nextInputIdx = 1;
            for (const auto &a : job->audioSegments) {
                args << QStringLiteral("-i") << a.filePath;
                ++nextInputIdx;
            }
            int srtInputIdx = -1;
            if (hasSrt) {
                srtInputIdx = nextInputIdx;
                args << QStringLiteral("-sub_charenc") << QStringLiteral("UTF-8")
                     << QStringLiteral("-i") << srtPath;
                ++nextInputIdx;
            }

            args << QStringLiteral("-filter_complex")
                 << buildAudioFilterGraph(firstAudioIdx, job->audioSegments, job->voiceBoost);

            args << QStringLiteral("-map") << QStringLiteral("0:v")
                 << QStringLiteral("-c:v") << QStringLiteral("libx264")
                 << QStringLiteral("-preset") << QStringLiteral("veryfast")
                 << QStringLiteral("-tune") << QStringLiteral("stillimage")
                 << QStringLiteral("-crf") << QString::number(crf)
                 << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
                 << QStringLiteral("-map") << QStringLiteral("[aout]")
                 << QStringLiteral("-c:a") << QStringLiteral("aac")
                 << QStringLiteral("-b:a") << audioBitrate
                 << QStringLiteral("-ac") << audioChannels
                 << QStringLiteral("-ar") << QStringLiteral("44100");

            if (hasSrt && srtInputIdx >= 0) {
                args << QStringLiteral("-map") << QStringLiteral("%1:0").arg(srtInputIdx)
                     << QStringLiteral("-c:s") << QStringLiteral("mov_text")
                     << QStringLiteral("-metadata:s:s:0") << QStringLiteral("language=fas")
                     << QStringLiteral("-metadata:s:s:0") << QStringLiteral("title=Chat");
            }

            args << QStringLiteral("-t") << QString::number(job->totalDuration, 'f', 3)
                 << QStringLiteral("-movflags") << QStringLiteral("+faststart")
                 << job->outputPath;

            postProgress(0.01, tr("در حال راه‌اندازی موتور رندر وایت‌برد و PDF..."), QString(), QString());

            QProcess proc;
            proc.start(job->ffmpegExe, args);
            if (!proc.waitForStarted(8000)) {
                errMsg = tr("اجرای FFmpeg با خطا مواجه شد: %1").arg(proc.errorString());
            } else {
                WhiteboardEngine localWb;
                if (job->hasWhiteboard) {
                    localWb.loadFromExportSnapshot(job->wbSnapshot);
                }

                QImage frameImg(outW, outH, QImage::Format_ARGB32);
                const qint64 frameBytes = static_cast<qint64>(frameImg.sizeInBytes());
                int lastAppliedIdx = -999999;

                if (!job->hasWhiteboard) {
                    paintAudioOnlyTitleCard(frameImg, job->archiveName, job->totalDuration);
                }

                QElapsedTimer uiThrottle;
                uiThrottle.start();
                bool writeFailed = false;

                for (qint64 f = 0; f < totalFrames; ++f) {
                    if (m_cancelRequested.load()) {
                        cancelled = true;
                        terminateProcessSafely(proc);
                        break;
                    }
                    if (proc.state() != QProcess::Running) {
                        writeFailed = true;
                        break;
                    }

                    const double t = static_cast<double>(f) / static_cast<double>(fps);
                    if (job->hasWhiteboard) {
                        localWb.updatePosition(t);
                        if (f == 0 || localWb.appliedIndex() != lastAppliedIdx) {
                            lastAppliedIdx = localWb.appliedIndex();
                            QPainter painter(&frameImg);
                            WhiteboardRenderer::paintFrame(&painter,
                                                           QRectF(0.0, 0.0, outW, outH),
                                                           &localWb,
                                                           job->darkBoard,
                                                           job->followPdfZoom);
                        }
                    }

                    const char *rawPtr = reinterpret_cast<const char *>(frameImg.constBits());
                    qint64 writtenTotal = 0;
                    while (writtenTotal < frameBytes) {
                        if (m_cancelRequested.load()) {
                            cancelled = true;
                            terminateProcessSafely(proc);
                            break;
                        }
                        const qint64 chunk = proc.write(rawPtr + writtenTotal, frameBytes - writtenTotal);
                        if (chunk < 0) {
                            writeFailed = true;
                            break;
                        }
                        writtenTotal += chunk;
                        if (proc.bytesToWrite() > frameBytes * 2) {
                            if (!proc.waitForBytesWritten(10000)) {
                                if (proc.state() != QProcess::Running) {
                                    writeFailed = true;
                                    break;
                                }
                            }
                        }
                    }
                    if (cancelled || writeFailed) {
                        break;
                    }

                    if (uiThrottle.elapsed() >= 240) {
                        uiThrottle.restart();
                        const double frac = std::clamp(static_cast<double>(f + 1) / static_cast<double>(totalFrames), 0.01, 0.96);
                        const double elapsedSec = std::max(0.1, static_cast<double>(wallClock.elapsed()) / 1000.0);
                        const double rate = t / elapsedSec;
                        const double remainSec = (rate > 0.05) ? std::max(0.0, (job->totalDuration - t) / rate) : 0.0;
                        const QString spStr = rate > 0.05
                                                  ? QStringLiteral("\u2066%1x\u2069").arg(QString::number(rate, 'f', 1))
                                                  : QString();
                        postProgress(frac,
                                     tr("در حال رندر فریم‌های تخته و PDF..."),
                                     spStr,
                                     remainSec > 0.5 ? formatDurationCompact(remainSec) : QString());
                    }
                }

                if (!cancelled) {
                    postProgress(0.97, tr("در حال نهایی‌سازی فایل MP4 (FastStart)..."), QString(), QString());
                    proc.closeWriteChannel();
                    while (proc.state() != QProcess::NotRunning) {
                        if (m_cancelRequested.load()) {
                            cancelled = true;
                            terminateProcessSafely(proc);
                            break;
                        }
                        proc.waitForFinished(250);
                    }
                    if (!cancelled) {
                        if (!writeFailed && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
                            ok = true;
                        } else {
                            const QString stderrStr = QString::fromUtf8(proc.readAllStandardError()).trimmed();
                            errMsg = stderrStr.isEmpty()
                                         ? tr("رندر ویدیو با خطای FFmpeg (کد %1) متوقف شد.").arg(proc.exitCode())
                                         : tr("خطای FFmpeg: %1").arg(stderrStr.left(240));
                        }
                    }
                }
            }
        }

        if (ok) {
            const QFileInfo outFi(job->outputPath);
            if (outFi.exists() && outFi.size() > 1024) {
                finalBytes = outFi.size();
            } else {
                ok = false;
                errMsg = tr("فایل خروجی ساخته نشد یا حجم آن معتبر نیست.");
            }
        }

        if (!ok) {
            QFile::remove(job->outputPath);
        }

        QMetaObject::invokeMethod(
            this,
            [this, gen = job->generation, ok, cancelled, errMsg, finalBytes, outPath = job->outputPath]() {
                if (m_jobGeneration != gen) {
                    return;
                }
                m_exporting = false;
                if (ok) {
                    m_completed = true;
                    m_progress = 1.0;
                    m_stageText = tr("خروجی با موفقیت ساخته شد!");
                    m_speedText.clear();
                    m_etaText.clear();
                    m_outputSizeText = formatBytes(finalBytes);
                    m_errorMessage.clear();
                    emit progressChanged();
                    emit stateChanged();
                    emit exportCompleted(outPath);
                } else if (cancelled) {
                    m_completed = false;
                    m_progress = 0.0;
                    m_stageText = tr("خروجی توسط شما لغو شد.");
                    m_speedText.clear();
                    m_etaText.clear();
                    m_errorMessage.clear();
                    emit progressChanged();
                    emit stateChanged();
                } else {
                    m_completed = false;
                    m_errorMessage = errMsg;
                    m_stageText.clear();
                    m_speedText.clear();
                    m_etaText.clear();
                    emit progressChanged();
                    emit stateChanged();
                    emit exportFailed(errMsg);
                }
            },
            Qt::QueuedConnection);
    });

    m_worker = worker;
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_worker == worker) {
            m_worker = nullptr;
        }
        worker->deleteLater();
    });
    worker->start();
}
