#include "TimelineEngine.h"
#include "FfmpegLocator.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QVariantMap>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <array>
#include <limits>
#include <memory>

namespace {

QString resolveRecordingRootDir(const QString &extractedDir)
{
    QString current = extractedDir;
    for (int depth = 0; depth < 3; ++depth) {
        QDir dir(current);
        if (!dir.entryList({QStringLiteral("*.flv"), QStringLiteral("*.xml")}, QDir::Files).isEmpty()) {
            return current;
        }
        const QStringList rawSubDirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QStringList realSubDirs;
        for (const QString &sub : rawSubDirs) {
            if (sub != QLatin1String("__MACOSX")) {
                realSubDirs.append(sub);
            }
        }
        if (realSubDirs.size() != 1) {
            break;
        }
        current = dir.filePath(realSubDirs.first());
    }
    return extractedDir;
}

QString findFfprobeExecutable()
{
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QStringList candidates = {
        appDir + QStringLiteral("/ffprobe.exe"),
        appDir + QStringLiteral("/bin/ffprobe.exe")
    };
#else
    const QStringList candidates = {
        appDir + QStringLiteral("/ffprobe"),
        appDir + QStringLiteral("/bin/ffprobe")
    };
#endif
    for (const QString &candidate : candidates) {
        const QFileInfo fi(candidate);
        if (fi.exists() && fi.isFile()) {
            return fi.absoluteFilePath();
        }
    }
    return QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
}

double probeWithFfprobe(const QString &ffprobeExe, const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut)
{
    hasAudioOut = false;
    hasVideoOut = false;

    LibreConnect::ScopedFfmpegProcess scoped;
    QProcess &proc = scoped.process();
    proc.start(ffprobeExe,
               {QStringLiteral("-v"),
                QStringLiteral("error"),
                QStringLiteral("-analyzeduration"),
                QStringLiteral("20M"),
                QStringLiteral("-probesize"),
                QStringLiteral("20M"),
                QStringLiteral("-show_entries"),
                QStringLiteral("format=duration:stream=codec_type,codec_name,channels,sample_rate"),
                QStringLiteral("-of"),
                QStringLiteral("default=noprint_wrappers=0"),
                flvPath});
    if (!proc.waitForStarted(3000)
        || !proc.waitForFinished(15000)
        || proc.exitStatus() != QProcess::NormalExit
        || proc.exitCode() != 0) {
        scoped.terminateNow(300);
        return 0.0;
    }

    double duration = 0.0;
    bool inStream = false;
    QString codecType;
    QString codecName;
    int channels = 0;
    int sampleRate = 0;

    auto flushStream = [&]() {
        const bool validCodec = !codecName.isEmpty()
            && codecName.compare(QLatin1String("none"), Qt::CaseInsensitive) != 0
            && codecName.compare(QLatin1String("unknown"), Qt::CaseInsensitive) != 0;
        if (codecType == QLatin1String("audio") && validCodec && (channels > 0 || sampleRate > 0)) {
            hasAudioOut = true;
        } else if (codecType == QLatin1String("video") && validCodec) {
            hasVideoOut = true;
        }
        codecType.clear();
        codecName.clear();
        channels = 0;
        sampleRate = 0;
    };

    const QString output = QString::fromUtf8(proc.readAllStandardOutput());
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line == QLatin1String("[STREAM]")) {
            inStream = true;
            codecType.clear();
            codecName.clear();
            channels = 0;
            sampleRate = 0;
        } else if (line == QLatin1String("[/STREAM]")) {
            if (inStream) {
                flushStream();
                inStream = false;
            }
        } else if (inStream) {
            if (line.startsWith(QLatin1String("codec_type="))) {
                codecType = line.mid(11).trimmed();
            } else if (line.startsWith(QLatin1String("codec_name="))) {
                codecName = line.mid(11).trimmed();
            } else if (line.startsWith(QLatin1String("channels="))) {
                channels = line.mid(9).trimmed().toInt();
            } else if (line.startsWith(QLatin1String("sample_rate="))) {
                sampleRate = line.mid(12).trimmed().toInt();
            }
        } else if (line.startsWith(QLatin1String("duration="))) {
            bool ok = false;
            const double val = line.mid(9).trimmed().toDouble(&ok);
            if (ok && val > 0.0) {
                duration = val;
            }
        }
    }
    if (inStream) {
        flushStream();
    }
    return duration;
}

double probeWithFfmpeg(const QString &ffmpegExe, const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut)
{
    hasAudioOut = false;
    hasVideoOut = false;

    LibreConnect::ScopedFfmpegProcess scoped;
    QProcess &proc = scoped.process();
    proc.start(ffmpegExe,
               {QStringLiteral("-hide_banner"),
                QStringLiteral("-analyzeduration"),
                QStringLiteral("20M"),
                QStringLiteral("-probesize"),
                QStringLiteral("20M"),
                QStringLiteral("-i"),
                flvPath});
    // `ffmpeg -i <file>` without an output file normally exits with code 1 after printing stream info to stderr.
    if (!proc.waitForStarted(3000)
        || !proc.waitForFinished(15000)
        || proc.exitStatus() != QProcess::NormalExit) {
        scoped.terminateNow(300);
        return 0.0;
    }

    const QString errText = QString::fromUtf8(proc.readAllStandardError());
    double duration = 0.0;
    static const QRegularExpression durRe(
        QStringLiteral(R"(Duration:\s*(\d+):(\d{2}):(\d{2}(?:\.\d+)?))"));
    const QRegularExpressionMatch durMatch = durRe.match(errText);
    if (durMatch.hasMatch()) {
        const double hours = durMatch.captured(1).toDouble();
        const double mins = durMatch.captured(2).toDouble();
        const double secs = durMatch.captured(3).toDouble();
        duration = hours * 3600.0 + mins * 60.0 + secs;
    }

    static const QRegularExpression audioRe(
        QStringLiteral(R"(Stream\s+#\d+:\d+[^:\n]*:\s*Audio:\s*(?!none\b|unknown\b)\S+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression videoRe(
        QStringLiteral(R"(Stream\s+#\d+:\d+[^:\n]*:\s*Video:\s*(?!none\b|unknown\b)\S+)"),
        QRegularExpression::CaseInsensitiveOption);
    hasAudioOut = audioRe.match(errText).hasMatch();
    hasVideoOut = videoRe.match(errText).hasMatch();
    return duration;
}

QString normalizeMainstreamStreamKey(QString name)
{
    name = name.trimmed();
    const qsizetype slashIdx = name.lastIndexOf(QLatin1Char('/'));
    if (slashIdx >= 0) {
        name = name.mid(slashIdx + 1);
    }
    const qsizetype backslashIdx = name.lastIndexOf(QLatin1Char('\\'));
    if (backslashIdx >= 0) {
        name = name.mid(backslashIdx + 1);
    }
    if (name.endsWith(QLatin1String(".flv"), Qt::CaseInsensitive)) {
        name.chop(4);
    }
    return name.trimmed();
}

double computeMedian(QVector<double> values)
{
    std::sort(values.begin(), values.end());
    const qsizetype n = values.size();
    if (n == 0) {
        return 0.0;
    }
    if ((n % 2) == 1) {
        return values.at(n / 2);
    }
    return 0.5 * (values.at(n / 2 - 1) + values.at(n / 2));
}

struct AsyncZipResult {
    bool ok = false;
    QString errorMessage;
    QString archiveName;
    QString archivePath;
    QString sourceZipDir;
    std::shared_ptr<QTemporaryDir> tempDir;
    QVector<LibreConnect::MediaSegment> audios;
    QVector<LibreConnect::MediaSegment> videos;
    QVector<LibreConnect::MediaSegment> webcams;
    QVector<LibreConnect::ChatEntry> chats;
    LibreConnect::ParsedWhiteboardData wbData;
    double totalDuration = 1.0;
    double elapsedSec = 0.0;
};

} // namespace

TimelineEngine::TimelineEngine(QObject *parent)
    : QObject(parent)
{
}

TimelineEngine::~TimelineEngine()
{
    m_alive->store(false, std::memory_order_release);
}

void TimelineEngine::openZip(const QString &zipPathOrUrl)
{
    QString localPath = zipPathOrUrl.trimmed();
    if (localPath.startsWith(QStringLiteral("file://"))) {
        localPath = QUrl(localPath).toLocalFile();
    }

    QFileInfo info(localPath);
    if (!info.exists() || !info.isFile()) {
        m_errorMessage = tr("ZIP file not found: %1").arg(localPath);
        emit errorMessageChanged();
        return;
    }

    const quint64 gen = ++m_loadGeneration;
    const QString archiveName = info.fileName();
    const QString archivePath = QDir::cleanPath(info.absoluteFilePath());
    const QString sourceZipDir = info.absolutePath();

    m_loading = true;
    m_loadingStage = tr("Step 1 of 4: Extracting ZIP archive (%1)...").arg(archiveName);
    m_errorMessage.clear();
    m_statusMessage = m_loadingStage;
    emit loadingChanged();
    emit errorMessageChanged();
    emit statusMessageChanged();

    const QPointer<TimelineEngine> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    auto updateStage = [self, alive, gen](const QString &stageText) {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen, stageText]() {
                    if (!alive->load(std::memory_order_acquire) || !self || self->m_loadGeneration != gen) {
                        return;
                    }
                    self->m_loadingStage = stageText;
                    self->m_statusMessage = stageText;
                    emit self->loadingChanged();
                    emit self->statusMessageChanged();
                },
                Qt::QueuedConnection);
        }
    };

    QThread *worker = QThread::create([self, alive, gen, localPath, archiveName, archivePath, sourceZipDir, updateStage]() {
        auto result = std::make_shared<AsyncZipResult>();
        result->archiveName = archiveName;
        result->archivePath = archivePath;
        result->sourceZipDir = sourceZipDir;

        QElapsedTimer timer;
        timer.start();

        result->tempDir = std::make_shared<QTemporaryDir>();
        if (!result->tempDir->isValid()) {
            result->errorMessage = TimelineEngine::tr("Failed to create temporary directory.");
        } else {
            QString extractErr;
            if (!extractZip(localPath, result->tempDir->path(), extractErr)) {
                result->errorMessage = extractErr;
            } else if (!alive->load(std::memory_order_acquire)) {
                return;
            } else {
                updateStage(TimelineEngine::tr("Step 2 of 4: Inspecting audio and video tracks..."));

                const QString contentRoot = resolveRecordingRootDir(result->tempDir->path());
                QDir dir(contentRoot);
                const QStringList flvFiles = dir.entryList({QStringLiteral("*.flv")}, QDir::Files, QDir::Name);
                const QStringList xmlFiles = dir.entryList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name);

                QDateTime globalT0;
                auto updateT0 = [&globalT0](const QDateTime &dt) {
                    if (dt.isValid() && (!globalT0.isValid() || dt < globalT0)) {
                        globalT0 = dt;
                    }
                };

                for (const QString &flv : flvFiles) {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    const bool isCamAudio = flv.startsWith(QStringLiteral("cameraVoip"));
                    const bool isScreen = flv.startsWith(QStringLiteral("screenshare"));
                    if (!isCamAudio && !isScreen) {
                        continue;
                    }

                    const QString flvFull = dir.filePath(flv);
                    const QString xmlFull = dir.filePath(QFileInfo(flv).completeBaseName() + QStringLiteral(".xml"));

                    bool hasAudio = false;
                    bool hasVideo = false;
                    const double dur = probeDuration(flvFull, hasAudio, hasVideo);
                    if (dur <= 0.1) {
                        continue;
                    }

                    const QDateTime startDt = parseStartTimeFromXml(xmlFull);
                    updateT0(startDt);

                    LibreConnect::MediaSegment seg;
                    seg.filePath = flvFull;
                    seg.fileName = flv;
                    seg.startDateTime = startDt;
                    seg.durationSec = dur;

                    if (isScreen && hasVideo) {
                        seg.isVideo = true;
                        result->videos.push_back(seg);
                    } else if (isCamAudio) {
                        if (hasAudio) {
                            LibreConnect::MediaSegment audioSeg = seg;
                            audioSeg.isVideo = false;
                            result->audios.push_back(std::move(audioSeg));
                        }
                        if (hasVideo) {
                            LibreConnect::MediaSegment webcamSeg = seg;
                            webcamSeg.isVideo = true;
                            result->webcams.push_back(std::move(webcamSeg));
                        }
                    }
                }

                // Use only the active (largest) ftchat and ftcontent streams for globalT0
                const QStringList activeChatXmls = dir.entryList({QStringLiteral("ftchat*.xml")}, QDir::Files, QDir::Size);
                if (!activeChatXmls.isEmpty()) {
                    updateT0(parseStartTimeFromXml(dir.filePath(activeChatXmls.first())));
                }
                const QStringList activeContentXmls = dir.entryList({QStringLiteral("ftcontent*.xml")}, QDir::Files, QDir::Size);
                if (!activeContentXmls.isEmpty()) {
                    updateT0(parseStartTimeFromXml(dir.filePath(activeContentXmls.first())));
                }

                if (result->audios.isEmpty() && result->videos.isEmpty() && result->webcams.isEmpty()) {
                    result->errorMessage = TimelineEngine::tr("No valid audio or video files were found in this ZIP archive.");
                } else {
                    const QString mainstreamPath = dir.filePath(QStringLiteral("mainstream.xml"));
                    const QHash<QString, double> mainstreamOffsets = parseMainstreamOffsets(mainstreamPath);

                    double mainstreamOriginSec = 0.0;
                    if (!mainstreamOffsets.isEmpty()) {
                        QVector<double> audioImpliedOrigins;
                        QVector<double> allImpliedOrigins;
                        double minMatchedMsStart = std::numeric_limits<double>::infinity();

                        auto collectOriginSamples = [&](const QVector<LibreConnect::MediaSegment> &segs, bool isAudioList) {
                            for (const auto &seg : segs) {
                                const QString key = QFileInfo(seg.fileName).completeBaseName();
                                const auto it = mainstreamOffsets.constFind(key);
                                if (it == mainstreamOffsets.constEnd()) {
                                    continue;
                                }
                                const double msStart = it.value();
                                minMatchedMsStart = std::min(minMatchedMsStart, msStart);
                                if (globalT0.isValid() && seg.startDateTime.isValid()) {
                                    const double wallSec = static_cast<double>(globalT0.msecsTo(seg.startDateTime)) / 1000.0;
                                    const double implied = wallSec - msStart;
                                    allImpliedOrigins.push_back(implied);
                                    if (isAudioList) {
                                        audioImpliedOrigins.push_back(implied);
                                    }
                                }
                            }
                        };

                        collectOriginSamples(result->audios, true);
                        collectOriginSamples(result->videos, false);
                        collectOriginSamples(result->webcams, false);

                        double rawOrigin = 0.0;
                        if (!audioImpliedOrigins.isEmpty()) {
                            rawOrigin = computeMedian(audioImpliedOrigins);
                        } else if (!allImpliedOrigins.isEmpty()) {
                            rawOrigin = computeMedian(allImpliedOrigins);
                        } else if (globalT0.isValid()) {
                            const QDateTime msDate = parseStartTimeFromXml(mainstreamPath);
                            if (msDate.isValid()) {
                                rawOrigin = static_cast<double>(globalT0.msecsTo(msDate)) / 1000.0;
                            }
                        }

                        if (std::isfinite(minMatchedMsStart)) {
                            // Keep every matched stream >= 0.0 without per-stream clamping that would skew A/V sync.
                            mainstreamOriginSec = std::max(rawOrigin, -minMatchedMsStart);
                        }
                    }

                    auto assignTimelineOffsets = [&globalT0, &mainstreamOffsets, mainstreamOriginSec](
                                                     QVector<LibreConnect::MediaSegment> &segs) {
                        std::stable_sort(segs.begin(), segs.end(), [](const auto &a, const auto &b) {
                            return a.startDateTime < b.startDateTime;
                        });
                        double maxEnd = 0.0;
                        QVector<qsizetype> undatedIndices;
                        for (qsizetype i = 0; i < segs.size(); ++i) {
                            auto &seg = segs[i];
                            const QString key = QFileInfo(seg.fileName).completeBaseName();
                            const auto it = mainstreamOffsets.constFind(key);
                            if (it != mainstreamOffsets.constEnd()) {
                                seg.recordingOffsetSec = std::max(0.0, mainstreamOriginSec + it.value());
                                maxEnd = std::max(maxEnd, seg.endSec());
                            } else if (globalT0.isValid() && seg.startDateTime.isValid()) {
                                seg.recordingOffsetSec = std::max(0.0, static_cast<double>(globalT0.msecsTo(seg.startDateTime)) / 1000.0);
                                maxEnd = std::max(maxEnd, seg.endSec());
                            } else {
                                undatedIndices.push_back(i);
                            }
                        }
                        for (const qsizetype idx : undatedIndices) {
                            auto &seg = segs[idx];
                            seg.recordingOffsetSec = maxEnd;
                            maxEnd = std::max(maxEnd, seg.endSec());
                        }
                        std::stable_sort(segs.begin(), segs.end(), [](const auto &a, const auto &b) {
                            return a.recordingOffsetSec < b.recordingOffsetSec;
                        });
                        return maxEnd;
                    };

                    const double maxAudioEnd = assignTimelineOffsets(result->audios);
                    const double maxVideoEnd = assignTimelineOffsets(result->videos);
                    const double maxWebcamEnd = assignTimelineOffsets(result->webcams);

                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }

                    updateStage(TimelineEngine::tr("Step 3 of 4: Processing class chat..."));
                    result->chats = parseChatFromDirectory(contentRoot, globalT0);

                    double maxChatTime = 0.0;
                    if (!result->chats.isEmpty()) {
                        maxChatTime = result->chats.constLast().recordingTimeSec;
                    }

                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }

                    updateStage(TimelineEngine::tr("Step 4 of 4: Analyzing whiteboard and PDF pages..."));
                    result->wbData = WhiteboardEngine::parseFromDirectory(contentRoot, globalT0);
                    result->totalDuration = std::max({maxAudioEnd, maxVideoEnd, maxWebcamEnd, maxChatTime, 1.0});
                    result->elapsedSec = static_cast<double>(timer.elapsed()) / 1000.0;
                    result->ok = true;
                }
            }
        }

        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, gen, result]() {
                if (!alive->load(std::memory_order_acquire) || !self || self->m_loadGeneration != gen) {
                    return;
                }

                if (!result->ok) {
                    self->m_loading = false;
                    self->m_loadingStage.clear();
                    self->m_errorMessage = result->errorMessage;
                    emit self->loadingChanged();
                    emit self->errorMessageChanged();
                    return;
                }

                self->m_tempDir = result->tempDir;
                self->m_pdfEvents = result->wbData.pdfEventCount;
                self->m_whiteboardEvents = result->wbData.whiteboardEventCount;
                self->m_totalDuration = result->totalDuration;
                self->m_audioSegments = std::move(result->audios);
                self->m_videoSegments = std::move(result->videos);
                self->m_webcamSegments = std::move(result->webcams);
                self->m_audioMarkers = buildMarkers(self->m_audioSegments, self->m_totalDuration);
                self->m_videoMarkers = buildMarkers(self->m_videoSegments, self->m_totalDuration);
                self->m_webcamMarkers = buildMarkers(self->m_webcamSegments, self->m_totalDuration);

                self->m_whiteboardEngine.applyParsedData(std::move(result->wbData), result->sourceZipDir);
                self->m_chatModel.setMessages(std::move(result->chats));
                self->m_archiveName = result->archiveName;
                self->m_archivePath = result->archivePath;
                self->m_loaded = true;
                self->m_loading = false;
                self->m_loadingStage.clear();

                self->m_statusMessage = TimelineEngine::tr("Ready in %1 s: %2 audio tracks, %3 video tracks, %4 chat messages")
                                            .arg(QString::number(result->elapsedSec, 'f', 2))
                                            .arg(self->m_audioSegments.size())
                                            .arg(self->m_videoSegments.size())
                                            .arg(self->m_chatModel.totalCount());

                emit self->loadingChanged();
                emit self->loadedChanged();
                emit self->statusMessageChanged();
                emit self->timelineReady();
                },
                Qt::QueuedConnection);
        }
    });

    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

bool TimelineEngine::extractZip(const QString &zipPath, const QString &destDir, QString &errorOut)
{
#ifdef Q_OS_WIN
    const QString nativeZip = QDir::toNativeSeparators(zipPath);
    const QString nativeDest = QDir::toNativeSeparators(destDir);
    const auto isAsciiOnly = [](const QString &s) {
        return std::all_of(s.cbegin(), s.cend(), [](QChar c) { return c.unicode() < 0x80U; });
    };
    const bool asciiPaths = isAsciiOnly(nativeZip) && isAsciiOnly(nativeDest);

    // Windows 10/11 ships with native bsdtar (tar.exe), which is much faster than PowerShell Expand-Archive
    // for ASCII paths; non-ASCII (e.g. Persian) paths can silently mis-decode under non-UTF-8 system ACP.
    if (asciiPaths) {
        QProcess tarProc;
        tarProc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), nativeZip, QStringLiteral("-C"), nativeDest});
        if (tarProc.waitForFinished(120000)
            && tarProc.exitStatus() == QProcess::NormalExit
            && tarProc.exitCode() == 0
            && !QDir(destDir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty()) {
            return true;
        }
        if (tarProc.state() != QProcess::NotRunning) {
            tarProc.terminate();
            if (!tarProc.waitForFinished(3000)) {
                tarProc.kill();
                tarProc.waitForFinished(3000);
            }
        }
    }

    QProcess psProc;
    QString psExe = QStandardPaths::findExecutable(QStringLiteral("powershell"));
    if (psExe.isEmpty()) {
        const QString sysRoot = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"));
        const QString sysPs = QDir(sysRoot).filePath(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
        psExe = QFileInfo::exists(sysPs) ? sysPs : QStringLiteral("powershell");
    }
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ZIP_PATH"), nativeZip);
    env.insert(QStringLiteral("LC_DEST_DIR"), nativeDest);
    psProc.setProcessEnvironment(env);

    const QString psScript = QStringLiteral(
        "$ErrorActionPreference = 'Stop'; "
        "Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        "$destFull = [System.IO.Path]::GetFullPath($env:LC_DEST_DIR); "
        "$destPrefix = $destFull.TrimEnd('\\', '/') + '\\'; "
        "[System.IO.Directory]::CreateDirectory($destFull) | Out-Null; "
        "$zip = [System.IO.Compression.ZipFile]::OpenRead($env:LC_ZIP_PATH); "
        "try { "
        "  foreach ($entry in $zip.Entries) { "
        "    $rel = $entry.FullName.Replace('/', '\\'); "
        "    $target = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($destFull, $rel)); "
        "    if (-not ($target.StartsWith($destPrefix, [System.StringComparison]::OrdinalIgnoreCase) -or $target.Equals($destFull, [System.StringComparison]::OrdinalIgnoreCase))) { "
        "      throw ('Unsafe zip entry: ' + $entry.FullName) "
        "    } "
        "    if ([string]::IsNullOrEmpty($entry.Name) -or $entry.FullName.EndsWith('/') -or $entry.FullName.EndsWith('\\')) { "
        "      [System.IO.Directory]::CreateDirectory($target) | Out-Null; "
        "      continue "
        "    } "
        "    $parent = [System.IO.Path]::GetDirectoryName($target); "
        "    if ($parent) { [System.IO.Directory]::CreateDirectory($parent) | Out-Null } "
        "    [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true) "
        "  } "
        "} finally { $zip.Dispose() }");
    const QByteArray utf16le(reinterpret_cast<const char *>(psScript.utf16()),
                             static_cast<qsizetype>(psScript.size() * sizeof(char16_t)));
    psProc.start(psExe,
                 {QStringLiteral("-NoProfile"),
                  QStringLiteral("-EncodedCommand"),
                  QString::fromLatin1(utf16le.toBase64())});
    if (!psProc.waitForFinished(120000)
        || psProc.exitStatus() != QProcess::NormalExit
        || psProc.exitCode() != 0) {
        if (psProc.state() != QProcess::NotRunning) {
            psProc.kill();
            psProc.waitForFinished(3000);
        }
        const QString errTxt = QString::fromUtf8(psProc.readAllStandardError()).trimmed();
        const QString outTxt = QString::fromUtf8(psProc.readAllStandardOutput()).trimmed();
        errorOut = tr("Failed to extract ZIP file: %1").arg(errTxt.isEmpty() ? outTxt : errTxt);
        return false;
    }
    return true;
#else
    QProcess proc;
    proc.start(QStringLiteral("unzip"), {QStringLiteral("-oq"), zipPath, QStringLiteral("-d"), destDir});
    if (!proc.waitForFinished(120000)
        || proc.exitStatus() != QProcess::NormalExit
        || proc.exitCode() != 0) {
        if (proc.state() != QProcess::NotRunning) {
            proc.kill();
            proc.waitForFinished(3000);
        }
        errorOut = tr("Failed to extract ZIP file: %1").arg(QString::fromUtf8(proc.readAllStandardError()));
        return false;
    }
    return true;
#endif
}

QDateTime TimelineEngine::parseStartTimeFromXml(const QString &xmlPath)
{
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    const QString head = QString::fromUtf8(file.read(4096));
    static const QRegularExpression re(
        QStringLiteral(R"(([A-Z][a-z]{2}\s+[A-Z][a-z]{2}\s+\d{1,2}\s+\d{2}:\d{2}:\d{2}\s+\d{4}))"));
    const auto match = re.match(head);
    if (!match.hasMatch()) {
        return {};
    }
    const QLocale cLocale(QLocale::C);
    const QString raw = match.captured(1).simplified();
    QDateTime dt = cLocale.toDateTime(raw, QStringLiteral("ddd MMM d HH:mm:ss yyyy"));
    if (!dt.isValid()) {
        dt = cLocale.toDateTime(raw, QStringLiteral("ddd MMM dd HH:mm:ss yyyy"));
    }
    return dt;
}

QHash<QString, double> TimelineEngine::parseMainstreamOffsets(const QString &xmlPath)
{
    QHash<QString, double> offsets;
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return offsets;
    }

    QXmlStreamReader xml(&file);
    double msgTimeMs = 0.0;
    bool hasMsgTime = false;
    bool isStreamAdded = false;
    bool inArray = false;
    int arrayObjectDepth = 0;
    QString streamName;
    double startTimeMs = 0.0;
    bool hasStartTime = false;

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            if (name == QLatin1String("Message")) {
                bool ok = false;
                const double parsed = xml.attributes().value(QLatin1String("time")).toDouble(&ok);
                hasMsgTime = ok && std::isfinite(parsed) && parsed >= 0.0;
                msgTimeMs = hasMsgTime ? parsed : 0.0;
                isStreamAdded = false;
                inArray = false;
                arrayObjectDepth = 0;
            } else if (!inArray && name == QLatin1String("String")) {
                if (xml.readElementText().trimmed() == QLatin1String("streamAdded")) {
                    isStreamAdded = true;
                }
            } else if (isStreamAdded && !inArray && name == QLatin1String("Array")) {
                inArray = true;
                arrayObjectDepth = 0;
            } else if (inArray && name == QLatin1String("Object")) {
                ++arrayObjectDepth;
                if (arrayObjectDepth == 1) {
                    streamName.clear();
                    startTimeMs = 0.0;
                    hasStartTime = false;
                }
            } else if (inArray && arrayObjectDepth == 1) {
                if (name == QLatin1String("streamName")) {
                    streamName = xml.readElementText();
                } else if (name == QLatin1String("startTime")) {
                    bool ok = false;
                    const double parsed = xml.readElementText().trimmed().toDouble(&ok);
                    if (ok && std::isfinite(parsed) && parsed >= 0.0) {
                        startTimeMs = parsed;
                        hasStartTime = true;
                    }
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (inArray && name == QLatin1String("Object") && arrayObjectDepth > 0) {
                if (arrayObjectDepth == 1) {
                    const QString key = normalizeMainstreamStreamKey(streamName);
                    if (!key.isEmpty() && (hasStartTime || hasMsgTime)) {
                        const double startSec = (hasStartTime ? startTimeMs : msgTimeMs) / 1000.0;
                        const auto existing = offsets.find(key);
                        if (existing == offsets.end()) {
                            offsets.insert(key, startSec);
                        } else if (startSec < existing.value()) {
                            existing.value() = startSec;
                        }
                    }
                }
                --arrayObjectDepth;
            } else if (inArray && name == QLatin1String("Array")) {
                inArray = false;
                arrayObjectDepth = 0;
            } else if (name == QLatin1String("Message")) {
                isStreamAdded = false;
                inArray = false;
                arrayObjectDepth = 0;
            }
        }
    }

    if (xml.hasError()) {
        qWarning() << "Mainstream XML parse error in" << xmlPath << ":" << xml.errorString();
    }

    return offsets;
}

double TimelineEngine::probeDuration(const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut)
{
    hasAudioOut = false;
    hasVideoOut = false;

    const QString ffprobeExe = findFfprobeExecutable();
    if (!ffprobeExe.isEmpty()) {
        bool audio = false;
        bool video = false;
        const double dur = probeWithFfprobe(ffprobeExe, flvPath, audio, video);
        if (dur > 0.0 && (audio || video)) {
            hasAudioOut = audio;
            hasVideoOut = video;
            return dur;
        }
    }

    const QString ffmpegExe = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    if (!ffmpegExe.isEmpty()) {
        bool audio = false;
        bool video = false;
        const double dur = probeWithFfmpeg(ffmpegExe, flvPath, audio, video);
        if (dur > 0.0 && (audio || video)) {
            hasAudioOut = audio;
            hasVideoOut = video;
            return dur;
        }
    }

    return probeFlvNative(flvPath, hasAudioOut, hasVideoOut);
}

double TimelineEngine::probeFlvNative(const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut)
{
    hasAudioOut = false;
    hasVideoOut = false;

    QFile file(flvPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return 0.0;
    }

    const qint64 fileSize = file.size();
    if (fileSize < 13) {
        return 0.0;
    }

    std::array<quint8, 9> hdr{};
    if (file.read(reinterpret_cast<char *>(hdr.data()), static_cast<qint64>(hdr.size())) != 9) {
        return 0.0;
    }
    if (hdr[0] != 'F' || hdr[1] != 'L' || hdr[2] != 'V') {
        return 0.0;
    }

    const bool hdrHasAudio = (hdr[4] & 0x04U) != 0;
    const bool hdrHasVideo = (hdr[4] & 0x01U) != 0;
    const quint32 dataOffset = (static_cast<quint32>(hdr[5]) << 24)
                             | (static_cast<quint32>(hdr[6]) << 16)
                             | (static_cast<quint32>(hdr[7]) << 8)
                             | static_cast<quint32>(hdr[8]);
    if (dataOffset < 9 || static_cast<qint64>(dataOffset) + 4 > fileSize) {
        return 0.0;
    }

    qint64 pos = static_cast<qint64>(dataOffset) + 4; // skip PreviousTagSize0
    constexpr qsizetype kChunkSize = 65536;
    QByteArray buf;
    qint64 bufStart = 0;

    bool seenAudioTag = false;
    bool seenVideoTag = false;
    bool haveTimestamp = false;
    quint32 minTs = std::numeric_limits<quint32>::max();
    quint32 maxTs = 0;

    while (pos + 11 <= fileSize) {
        if (pos < bufStart || pos + 11 > bufStart + buf.size()) {
            if (!file.seek(pos)) {
                break;
            }
            bufStart = pos;
            buf = file.read(kChunkSize);
            if (buf.size() < 11) {
                break;
            }
        }

        const auto *tag = reinterpret_cast<const quint8 *>(buf.constData() + (pos - bufStart));
        const quint8 tagType = tag[0] & 0x1FU;
        const quint32 dataSize = (static_cast<quint32>(tag[1]) << 16)
                               | (static_cast<quint32>(tag[2]) << 8)
                               | static_cast<quint32>(tag[3]);

        if (pos + 11 + static_cast<qint64>(dataSize) > fileSize) {
            break;
        }

        const quint32 ts24 = (static_cast<quint32>(tag[4]) << 16)
                           | (static_cast<quint32>(tag[5]) << 8)
                           | static_cast<quint32>(tag[6]);
        const quint32 tsExt = static_cast<quint32>(tag[7]);
        const quint32 tsMs = (tsExt << 24) | ts24;

        if (tagType == 0x08U && dataSize > 1U) {
            seenAudioTag = true;
            minTs = std::min(minTs, tsMs);
            maxTs = std::max(maxTs, tsMs);
            haveTimestamp = true;
        } else if (tagType == 0x09U) {
            seenVideoTag = true;
            minTs = std::min(minTs, tsMs);
            maxTs = std::max(maxTs, tsMs);
            haveTimestamp = true;
        }

        pos += 11 + static_cast<qint64>(dataSize) + 4;
    }

    if (!haveTimestamp) {
        return 0.0;
    }

    hasAudioOut = seenAudioTag || (!seenVideoTag && hdrHasAudio);
    hasVideoOut = seenVideoTag || (!seenAudioTag && hdrHasVideo);

    return (maxTs > minTs) ? static_cast<double>(maxTs - minTs) / 1000.0 : 0.0;
}

namespace {

struct ParsedChatItem {
    LibreConnect::ChatEntry entry;
    bool fromHistory = false;
};

QVector<ParsedChatItem> parseChatXmlDetailed(const QString &xmlPath, const QDateTime &t0)
{
    QVector<ParsedChatItem> items;
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return items;
    }

    const QDateTime chatStart = TimelineEngine::parseStartTimeFromXml(xmlPath);
    const double baseOffsetSec = (t0.isValid() && chatStart.isValid())
                                     ? static_cast<double>(t0.msecsTo(chatStart)) / 1000.0
                                     : 0.0;

    QXmlStreamReader xml(&file);
    double currentMsgSec = 0.0;
    bool isChatMessage = false;
    bool isHistoryReplay = false;
    bool inChatObject = false;
    QString fromName;
    QString fromPid;
    QString text;
    QString color;

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            if (name == QLatin1String("Message")) {
                const auto timeAttr = xml.attributes().value(QLatin1String("time"));
                currentMsgSec = baseOffsetSec + (timeAttr.toDouble() / 1000.0);
                isChatMessage = false;
                isHistoryReplay = false;
            } else if (name == QLatin1String("String")) {
                const QString val = xml.readElementText();
                if (val == QLatin1String("sendMessage6")) {
                    isChatMessage = true;
                    isHistoryReplay = false;
                } else if (val == QLatin1String("setHistory6")) {
                    isChatMessage = true;
                    isHistoryReplay = true;
                }
            } else if (isChatMessage && name == QLatin1String("Object")) {
                inChatObject = true;
                fromName.clear();
                fromPid.clear();
                text.clear();
                color.clear();
            } else if (inChatObject) {
                if (name == QLatin1String("fromName")) {
                    fromName = xml.readElementText().trimmed();
                } else if (name == QLatin1String("fromPID")) {
                    fromPid = xml.readElementText().trimmed();
                } else if (name == QLatin1String("text")) {
                    text = xml.readElementText().trimmed();
                } else if (name == QLatin1String("color")) {
                    color = xml.readElementText().trimmed();
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (inChatObject && name == QLatin1String("Object")) {
                inChatObject = false;
                if (!text.isEmpty()) {
                    ParsedChatItem item;
                    item.fromHistory = isHistoryReplay;
                    item.entry.recordingTimeSec = std::max(0.0, currentMsgSec);
                    if (!fromName.isEmpty()) {
                        item.entry.sender = fromName;
                    } else if (fromPid.size() >= 4) {
                        item.entry.sender = TimelineEngine::tr("User #%1").arg(fromPid.right(4));
                    } else {
                        item.entry.sender = TimelineEngine::tr("User");
                    }
                    item.entry.text = text;
                    item.entry.color = color;
                    items.push_back(std::move(item));
                }
            } else if (name == QLatin1String("Message")) {
                isChatMessage = false;
                isHistoryReplay = false;
                inChatObject = false;
            }
        }
    }

    if (xml.hasError()) {
        qWarning() << "Chat XML parse error in" << xmlPath << ":" << xml.errorString();
    }

    return items;
}

} // namespace

QVector<LibreConnect::ChatEntry> TimelineEngine::parseChatXml(const QString &xmlPath, const QDateTime &t0)
{
    auto detailed = parseChatXmlDetailed(xmlPath, t0);
    QVector<LibreConnect::ChatEntry> entries;
    entries.reserve(detailed.size());
    for (auto &item : detailed) {
        entries.push_back(std::move(item.entry));
    }
    return entries;
}

QVector<LibreConnect::ChatEntry> TimelineEngine::parseChatFromDirectory(const QString &extractedDir, const QDateTime &t0)
{
    QDir dir(extractedDir);
    const QStringList chatFiles = dir.entryList({QStringLiteral("ftchat*.xml")}, QDir::Files);
    if (chatFiles.isEmpty()) {
        return {};
    }

    struct ChatFileEntry {
        QString path;
        QDateTime startTime;
        int numericSuffix = 0;
        QString fileName;
    };

    QVector<ChatFileEntry> ordered;
    ordered.reserve(chatFiles.size());
    static const QRegularExpression suffixRe(QStringLiteral(R"((\d+)\.xml$)"));
    for (const QString &fileName : chatFiles) {
        ChatFileEntry entry;
        entry.path = dir.filePath(fileName);
        entry.startTime = parseStartTimeFromXml(entry.path);
        entry.fileName = fileName;
        const auto m = suffixRe.match(fileName);
        if (m.hasMatch()) {
            entry.numericSuffix = m.captured(1).toInt();
        }
        ordered.push_back(std::move(entry));
    }

    std::stable_sort(ordered.begin(), ordered.end(), [](const ChatFileEntry &a, const ChatFileEntry &b) {
        if (a.startTime.isValid() && b.startTime.isValid() && a.startTime != b.startTime) {
            return a.startTime < b.startTime;
        }
        if (a.startTime.isValid() != b.startTime.isValid()) {
            return a.startTime.isValid();
        }
        if (a.numericSuffix != b.numericSuffix) {
            return a.numericSuffix < b.numericSuffix;
        }
        return a.fileName < b.fileName;
    });

    // When an instructor pauses and resumes recording, each resumed ftchatN.xml starts with a
    // setHistory6 snapshot replaying every message from earlier segments at time=0. Track prior
    // (sender, text) counts so exact history replays are suppressed while messages sent during
    // the pause (absent from earlier streams) and all live sendMessage6 entries are preserved.
    QHash<QString, int> priorMessageCounts;
    QVector<LibreConnect::ChatEntry> allEntries;

    for (const ChatFileEntry &fileEntry : ordered) {
        auto items = parseChatXmlDetailed(fileEntry.path, t0);
        QHash<QString, int> replayBudget = priorMessageCounts;
        for (auto &item : items) {
            const QString key = item.entry.sender + QChar(QChar::Null) + item.entry.text;
            if (item.fromHistory) {
                const auto it = replayBudget.find(key);
                if (it != replayBudget.end() && it.value() > 0) {
                    --it.value();
                    continue;
                }
            }
            ++priorMessageCounts[key];
            allEntries.push_back(std::move(item.entry));
        }
    }

    std::stable_sort(allEntries.begin(), allEntries.end(), [](const auto &a, const auto &b) {
        return a.recordingTimeSec < b.recordingTimeSec;
    });

    return allEntries;
}

void TimelineEngine::updateArchivePathIfMatching(const QString &oldPath, const QString &newPath)
{
    const QString cleanOld = QDir::cleanPath(oldPath.trimmed());
    const QString cleanNew = QDir::cleanPath(newPath.trimmed());
    if (cleanOld.isEmpty() || cleanNew.isEmpty() || cleanOld == cleanNew) {
        return;
    }
    if (QDir::cleanPath(m_archivePath) != cleanOld) {
        return;
    }
    const QFileInfo info(cleanNew);
    m_archivePath = cleanNew;
    m_archiveName = info.fileName();
    emit loadedChanged();
}

QVariantList TimelineEngine::buildMarkers(const QVector<LibreConnect::MediaSegment> &segments, double totalDuration)
{
    QVariantList list;
    if (totalDuration <= 0.0) {
        return list;
    }
    for (const auto &seg : segments) {
        QVariantMap item;
        item.insert(QStringLiteral("name"), seg.fileName);
        item.insert(QStringLiteral("startRatio"), std::clamp(seg.recordingOffsetSec / totalDuration, 0.0, 1.0));
        item.insert(QStringLiteral("widthRatio"), std::clamp(seg.durationSec / totalDuration, 0.004, 1.0));
        item.insert(QStringLiteral("startSec"), seg.recordingOffsetSec);
        item.insert(QStringLiteral("endSec"), seg.endSec());
        list.append(item);
    }
    return list;
}
