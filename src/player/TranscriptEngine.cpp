#include "TranscriptEngine.h"
#include "FfmpegLocator.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef LIBRECONNECT_HAS_TINYASR
#include <tinyasr.h>
#endif

namespace {

constexpr int kSampleRate = 16000;
constexpr qsizetype kChunkSamples = kSampleRate * 5; // 5-second PCM chunks
constexpr qsizetype kChunkBytes = kChunkSamples * static_cast<qsizetype>(sizeof(float));

#ifdef LIBRECONNECT_HAS_TINYASR
struct TinyAsrModelsDeleter {
    void operator()(tinyasr_models *m) const noexcept
    {
        if (m) {
            tinyasr_free(m);
        }
    }
};

struct TinyAsrFileDeleter {
    void operator()(tinyasr_file *f) const noexcept
    {
        if (f) {
            tinyasr_file_free(f);
        }
    }
};

using UniqueTinyAsrModels = std::unique_ptr<tinyasr_models, TinyAsrModelsDeleter>;
using UniqueTinyAsrFile = std::unique_ptr<tinyasr_file, TinyAsrFileDeleter>;
#endif

QString defaultCacheDir()
{
    const QString cacheLoc = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheLoc.isEmpty()) {
        return {};
    }
    return QDir(cacheLoc).filePath(QStringLiteral("transcripts"));
}

} // namespace

TranscriptEngine::TranscriptEngine(QObject *parent)
    : QObject(parent)
{
}

TranscriptEngine::~TranscriptEngine()
{
    m_alive->store(false);
    cancelInternal(false);
}

void TranscriptEngine::setOverrideCacheDirForTest(const QString &cacheDir)
{
    m_overrideCacheDir = cacheDir;
}

QVector<LibreConnect::TranscriptWord> TranscriptEngine::parseTinyAsrWordsJson(
    const QByteArray &jsonBytes,
    double timeOffsetSec,
    bool &pendingParagraphBreak)
{
    QVector<LibreConnect::TranscriptWord> out;
    if (jsonBytes.isEmpty()) {
        return out;
    }

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        return out;
    }

    const QJsonArray arr = doc.array();
    out.reserve(arr.size());

    for (const QJsonValue &val : arr) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const QString rawText = obj.value(QStringLiteral("text")).toString();
        const bool explicitPara = obj.value(QStringLiteral("para")).toBool(false);

        if (rawText.contains(QLatin1Char('\n'))) {
            pendingParagraphBreak = true;
            const QString cleaned = rawText.trimmed();
            if (cleaned.isEmpty()) {
                continue;
            }
        }

        const QString token = rawText.trimmed();
        if (token.isEmpty()) {
            if (explicitPara) {
                pendingParagraphBreak = true;
            }
            continue;
        }

        const double s = obj.value(QStringLiteral("start")).toDouble(0.0);
        const double e = obj.value(QStringLiteral("end")).toDouble(s);
        LibreConnect::TranscriptWord w;
        w.text = token;
        w.startSec = (std::max)(0.0, s + timeOffsetSec);
        w.endSec = (std::max)(w.startSec, e + timeOffsetSec);
        w.paragraphBreak = pendingParagraphBreak || explicitPara;
        pendingParagraphBreak = false;
        out.append(std::move(w));
    }

    return out;
}

QString TranscriptEngine::buildContextHint(const QString &archiveName,
                                           const QVector<LibreConnect::ChatEntry> &chatEntries)
{
    QStringList terms;
    QSet<QString> seen;

    auto addTokensFrom = [&](const QString &text, int maxTokens) {
        const QStringList split = text.split(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}_-]+")),
                                             Qt::SkipEmptyParts);
        for (const QString &tok : split) {
            if (tok.size() < 3 || tok.size() > 40) {
                continue;
            }
            const QString key = tok.toLower();
            if (!seen.contains(key)) {
                seen.insert(key);
                terms.append(tok);
                if (terms.size() >= maxTokens) {
                    return;
                }
            }
        }
    };

    addTokensFrom(archiveName, 20);
    for (const LibreConnect::ChatEntry &entry : chatEntries) {
        addTokensFrom(entry.text, 120);
        if (terms.size() >= 120) {
            break;
        }
    }

    return terms.join(QLatin1Char(' '));
}

QStringList TranscriptEngine::buildFfmpegDecodeArgs(const QString &inputPath)
{
    // Preserve container PTS discontinuities (Adobe Connect VoIP DTX silence
    // suppression, mic mute/unmute pauses, packet drops, and late audio start
    // relative to container start_time) by padding digital silence so decoded
    // 16 kHz PCM samples stay 1:1 with mpv's playback clock.
    return {
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-i"), inputPath,
        QStringLiteral("-vn"),
        QStringLiteral("-af"), QStringLiteral("aresample=%1:async=1:first_pts=0").arg(kSampleRate),
        QStringLiteral("-ac"), QStringLiteral("1"),
        QStringLiteral("-ar"), QString::number(kSampleRate),
        QStringLiteral("-f"), QStringLiteral("f32le"),
        QStringLiteral("pipe:1")
    };
}

namespace {

QString cacheFilePathForKey(const QString &resolvedPath,
                            qint64 fileSize,
                            const QString &modelId,
                            const QString &overrideCacheDir)
{
    if (resolvedPath.isEmpty()) {
        return {};
    }
    const QString baseDir = overrideCacheDir.isEmpty() ? defaultCacheDir() : overrideCacheDir;
    if (baseDir.isEmpty()) {
        return {};
    }

    const QByteArray keyInput = resolvedPath.toUtf8()
        + '|' + QByteArray::number(fileSize)
        + '|' + TinyAsrManager::normalizeModelId(modelId).toUtf8();
    const QString hashHex = QString::fromLatin1(
        QCryptographicHash::hash(keyInput, QCryptographicHash::Sha256).toHex().left(24));

    return QDir(baseDir).filePath(hashHex + QStringLiteral(".transcript.json"));
}

} // namespace

QString TranscriptEngine::cacheFilePathFor(const QString &archivePath,
                                           const QString &modelId,
                                           const QString &overrideCacheDir)
{
    if (archivePath.isEmpty()) {
        return {};
    }
    const QFileInfo fi(archivePath);
    const QString resolved = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
    return cacheFilePathForKey(resolved, fi.size(), modelId, overrideCacheDir);
}

bool TranscriptEngine::saveCacheFile(const QString &cachePath,
                                     const QString &modelId,
                                     const QVector<LibreConnect::TranscriptWord> &words)
{
    if (cachePath.isEmpty() || words.isEmpty()) {
        return false;
    }

    const QFileInfo fi(cachePath);
    if (!QDir().mkpath(fi.absolutePath())) {
        return false;
    }

    QJsonArray wordsArr;
    for (const LibreConnect::TranscriptWord &w : words) {
        QJsonObject obj;
        obj.insert(QStringLiteral("t"), w.text);
        obj.insert(QStringLiteral("s"), std::round(w.startSec * 100.0) / 100.0);
        obj.insert(QStringLiteral("e"), std::round(w.endSec * 100.0) / 100.0);
        if (w.paragraphBreak) {
            obj.insert(QStringLiteral("p"), true);
        }
        wordsArr.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kCacheFormatVersion);
    root.insert(QStringLiteral("model"), TinyAsrManager::normalizeModelId(modelId));
    root.insert(QStringLiteral("words"), wordsArr);

    QSaveFile file(cachePath);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool TranscriptEngine::loadCacheFile(const QString &cachePath,
                                     QString *modelIdOut,
                                     QVector<LibreConnect::TranscriptWord> *wordsOut)
{
    if (cachePath.isEmpty() || !wordsOut) {
        return false;
    }

    QFile file(cachePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }

    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("version")).toInt() != kCacheFormatVersion) {
        return false;
    }

    const QJsonArray arr = root.value(QStringLiteral("words")).toArray();
    if (arr.isEmpty()) {
        return false;
    }

    QVector<LibreConnect::TranscriptWord> loaded;
    loaded.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) {
            continue;
        }
        const QJsonObject o = v.toObject();
        const QString text = o.value(QStringLiteral("t")).toString().trimmed();
        if (text.isEmpty()) {
            continue;
        }
        LibreConnect::TranscriptWord w;
        w.text = text;
        w.startSec = (std::max)(0.0, o.value(QStringLiteral("s")).toDouble(0.0));
        w.endSec = (std::max)(w.startSec, o.value(QStringLiteral("e")).toDouble(w.startSec));
        w.paragraphBreak = o.value(QStringLiteral("p")).toBool(false);
        loaded.append(std::move(w));
    }

    if (loaded.isEmpty()) {
        return false;
    }

    if (modelIdOut) {
        *modelIdOut = TinyAsrManager::normalizeModelId(root.value(QStringLiteral("model")).toString());
    }
    *wordsOut = std::move(loaded);
    return true;
}

bool TranscriptEngine::hasCachedTranscript(const QString &archivePath,
                                           const QString &modelId,
                                           const QString &overrideCacheDir)
{
    const QString cachePath = cacheFilePathFor(archivePath, modelId, overrideCacheDir);
    if (cachePath.isEmpty() || !QFileInfo::exists(cachePath)) {
        return false;
    }
    QString cachedModel;
    QVector<LibreConnect::TranscriptWord> cachedWords;
    return loadCacheFile(cachePath, &cachedModel, &cachedWords) && !cachedWords.isEmpty();
}

bool TranscriptEngine::migrateCacheFiles(const QString &oldArchivePath,
                                         const QString &newArchivePath,
                                         const QString &overrideCacheDir)
{
    if (oldArchivePath.trimmed().isEmpty() || newArchivePath.trimmed().isEmpty()) {
        return false;
    }
    const QFileInfo newInfo(newArchivePath);
    if (!newInfo.exists() || !newInfo.isFile()) {
        return false;
    }
    const qint64 fileSize = newInfo.size();
    const QFileInfo oldInfo(oldArchivePath);
    const QString oldParentCanonical = QFileInfo(oldInfo.absolutePath()).canonicalFilePath();
    const QString oldResolved = oldParentCanonical.isEmpty()
        ? oldInfo.absoluteFilePath()
        : QDir(oldParentCanonical).filePath(oldInfo.fileName());

    bool migrated = false;
    for (const QString &modelId : {QStringLiteral("en-fa"), QStringLiteral("fa")}) {
        const QString oldCache = cacheFilePathForKey(oldResolved, fileSize, modelId, overrideCacheDir);
        const QString newCache = cacheFilePathFor(newArchivePath, modelId, overrideCacheDir);
        if (oldCache.isEmpty() || newCache.isEmpty() || oldCache == newCache) {
            continue;
        }
        if (!QFileInfo::exists(oldCache)) {
            continue;
        }
        if (QFileInfo::exists(newCache)) {
            QFile::remove(newCache);
        }
        if (QFile::rename(oldCache, newCache)) {
            migrated = true;
        } else if (QFile::copy(oldCache, newCache)) {
            QFile::remove(oldCache);
            migrated = true;
        }
    }
    return migrated;
}

void TranscriptEngine::loadSession(TimelineEngine *timeline, const QString &modelId)
{
    cancelInternal(false);
    m_model.clear();
    m_loadedFromCache = false;
    m_errorMessage.clear();
    m_progress = 0.0;
    m_realtimeFactor = 0.0;
    m_statusText.clear();

    const QString preferred = TinyAsrManager::normalizeModelId(modelId);
    m_activeModelId = preferred;

    if (timeline && timeline->loaded() && !timeline->archivePath().isEmpty()) {
        const QStringList candidates = (preferred == QStringLiteral("fa"))
            ? QStringList{QStringLiteral("fa"), QStringLiteral("en-fa")}
            : QStringList{QStringLiteral("en-fa"), QStringLiteral("fa")};

        for (const QString &cand : candidates) {
            const QString cachePath = cacheFilePathFor(timeline->archivePath(), cand, m_overrideCacheDir);
            QString cachedModel;
            QVector<LibreConnect::TranscriptWord> cachedWords;
            if (loadCacheFile(cachePath, &cachedModel, &cachedWords)) {
                m_model.setWords(cachedWords);
                m_activeModelId = cachedModel;
                m_loadedFromCache = true;
                m_progress = 1.0;
                m_statusText = tr("Loaded cached transcript");
                break;
            }
        }
    }

    emit stateChanged();
    emit progressChanged();
}

void TranscriptEngine::startTranscription(TimelineEngine *timeline,
                                          TinyAsrManager *asrManager,
                                          const QString &modelId)
{
    if (!timeline || !timeline->loaded() || timeline->audioSegments().isEmpty()) {
        m_errorMessage = tr("No audio segments available in this class.");
        emit stateChanged();
        emit transcriptionFailed(m_errorMessage);
        return;
    }

#ifndef LIBRECONNECT_HAS_TINYASR
    Q_UNUSED(asrManager);
    Q_UNUSED(modelId);
    m_errorMessage = tr("TinyASR offline transcription is not enabled in this build.");
    emit stateChanged();
    emit transcriptionFailed(m_errorMessage);
    return;
#else
    if (!asrManager) {
        m_errorMessage = tr("TinyASR manager is unavailable.");
        emit stateChanged();
        emit transcriptionFailed(m_errorMessage);
        return;
    }

    const QString effectiveModelId = modelId.trimmed().isEmpty()
        ? asrManager->selectedModel()
        : TinyAsrManager::normalizeModelId(modelId);

    if (asrManager->selectedModel() != effectiveModelId) {
        asrManager->setSelectedModel(effectiveModelId);
    }
    asrManager->refreshStatus();

    if (!asrManager->installed() || asrManager->modelPath().isEmpty() || asrManager->vadPath().isEmpty()) {
        m_errorMessage = tr("TinyASR speech model is not downloaded yet.");
        emit stateChanged();
        emit transcriptionFailed(m_errorMessage);
        return;
    }

    const QString ffmpegExe = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    if (ffmpegExe.isEmpty()) {
        m_errorMessage = tr("FFmpeg was not found; cannot decode class audio.");
        emit stateChanged();
        emit transcriptionFailed(m_errorMessage);
        return;
    }

    cancelInternal(false);
    m_model.clear();
    m_loadedFromCache = false;
    m_errorMessage.clear();
    m_transcribing = true;
    m_progress = 0.0;
    m_realtimeFactor = 0.0;
    m_activeModelId = effectiveModelId;
    m_statusText = tr("Loading speech model...");
    ++m_jobGeneration;
    const quint64 gen = m_jobGeneration;

    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    m_cancelToken = cancelToken;
    auto alive = m_alive;
    QPointer<TranscriptEngine> self(this);

    // Capture all inputs by value for thread safety (including tempDirHandle so files stay alive).
    const QVector<LibreConnect::MediaSegment> audioSegments = timeline->audioSegments();
    const std::shared_ptr<QTemporaryDir> tempDirKeepAlive = timeline->tempDirHandle();
    const QString archivePath = timeline->archivePath();
    const QString archiveName = timeline->archiveName();
    const QString cachePath = cacheFilePathFor(archivePath, effectiveModelId, m_overrideCacheDir);
    const QString contextTitle = archiveName;
    const QString contextDesc = buildContextHint(archiveName, timeline->chatModel()->messages());
    const QString asrPath = asrManager->modelPath();
    const QString vadPath = asrManager->vadPath();
    const QString paraPath = asrManager->paraPath();

    emit stateChanged();
    emit progressChanged();

    QThread *worker = QThread::create([self, alive, cancelToken, gen, audioSegments, tempDirKeepAlive,
                                       ffmpegExe, cachePath, effectiveModelId, contextTitle, contextDesc,
                                       asrPath, vadPath, paraPath]() {
        auto postToUi = [&](auto &&fn) {
            QCoreApplication *app = QCoreApplication::instance();
            if (!app || !alive->load(std::memory_order_acquire)) {
                return;
            }
            QMetaObject::invokeMethod(app, [self, alive, fn = std::forward<decltype(fn)>(fn)]() mutable {
                if (!alive->load(std::memory_order_acquire) || !self) {
                    return;
                }
                fn(self.data());
            }, Qt::QueuedConnection);
        };

        auto postFail = [&](const QString &msg) {
            postToUi([gen, msg](TranscriptEngine *engine) {
                if (gen != engine->m_jobGeneration) {
                    return;
                }
                engine->m_transcribing = false;
                engine->m_errorMessage = msg;
                engine->m_statusText.clear();
                emit engine->stateChanged();
                emit engine->progressChanged();
                emit engine->transcriptionFailed(msg);
            });
        };

        // 1) Load TinyASR models directly from disk (streams tensors without doubling RAM).
        char errBuf[512] = {};
        const QByteArray asrPathUtf8 = QFile::encodeName(asrPath);
        const QByteArray vadPathUtf8 = QFile::encodeName(vadPath);
        UniqueTinyAsrModels models(tinyasr_load_file(asrPathUtf8.constData(),
                                                     vadPathUtf8.constData(),
                                                     errBuf,
                                                     sizeof(errBuf)));
        errBuf[sizeof(errBuf) - 1] = '\0';
        if (!models) {
            postFail(tr("Failed to load TinyASR model: %1").arg(QString::fromUtf8(errBuf)));
            return;
        }

        if (!paraPath.isEmpty()) {
            const QByteArray paraPathUtf8 = QFile::encodeName(paraPath);
            char paraErr[256] = {};
            tinyasr_set_para_file(models.get(), paraPathUtf8.constData(), paraErr, sizeof(paraErr));
            paraErr[sizeof(paraErr) - 1] = '\0';
        }

        const int idealThreads = QThread::idealThreadCount();
        const uint32_t asrThreads = static_cast<uint32_t>(std::clamp(idealThreads > 1 ? idealThreads / 2 : 1, 1, 4));
        tinyasr_set_threads(models.get(), asrThreads);

        // Compute total audio duration across segments for accurate progress bar.
        double totalAudioSec = 0.0;
        for (const LibreConnect::MediaSegment &seg : audioSegments) {
            totalAudioSec += (std::max)(0.0, seg.durationSec);
        }
        if (totalAudioSec <= 0.0) {
            totalAudioSec = 1.0;
        }

        QElapsedTimer wallTimer;
        wallTimer.start();

        QVector<LibreConnect::TranscriptWord> allWords;
        double completedAudioSec = 0.0;
        int decodedSegmentCount = 0;
        QString lastFfmpegError;

        for (qsizetype segIdx = 0; segIdx < audioSegments.size(); ++segIdx) {
            if (cancelToken->load() || !alive->load()) {
                return;
            }

            const LibreConnect::MediaSegment &seg = audioSegments.at(segIdx);
            if (seg.filePath.isEmpty() || !QFileInfo::exists(seg.filePath)) {
                completedAudioSec += (std::max)(0.0, seg.durationSec);
                continue;
            }

            char fileErr[512] = {};
            UniqueTinyAsrFile asrFile(tinyasr_file_new(models.get(), "fa", 4, fileErr, sizeof(fileErr)));
            fileErr[sizeof(fileErr) - 1] = '\0';
            if (!asrFile) {
                postFail(tr("Failed to start TinyASR decoder: %1").arg(QString::fromUtf8(fileErr)));
                return;
            }

            const QByteArray titleUtf8 = contextTitle.toUtf8();
            const QByteArray descUtf8 = contextDesc.toUtf8();
            if (!titleUtf8.isEmpty() || !descUtf8.isEmpty()) {
                tinyasr_file_set_context(asrFile.get(),
                                         titleUtf8.isEmpty() ? nullptr : titleUtf8.constData(),
                                         descUtf8.isEmpty() ? nullptr : descUtf8.constData(),
                                         nullptr,
                                         1.5f);
            }

            QProcess ffmpeg;
            ffmpeg.setProcessChannelMode(QProcess::SeparateChannels);
            const QStringList args = buildFfmpegDecodeArgs(seg.filePath);
            ffmpeg.start(ffmpegExe, args, QIODevice::ReadOnly);
            if (!ffmpeg.waitForStarted(5000)) {
                postFail(tr("Failed to start FFmpeg for audio decoding."));
                return;
            }

            bool pendingParagraph = (segIdx > 0);
            QByteArray pcmCarry;
            pcmCarry.reserve(kChunkBytes + 4096);
            QVector<float> floatBuf;
            double segPushedSec = 0.0;

            auto drainReadyWords = [&]() {
                QVector<LibreConnect::TranscriptWord> batch;
                while (const char *jsonStr = tinyasr_file_next(asrFile.get())) {
                    const QVector<LibreConnect::TranscriptWord> chunkWords =
                        parseTinyAsrWordsJson(QByteArray(jsonStr), seg.recordingOffsetSec, pendingParagraph);
                    batch.append(chunkWords);
                }
                if (!batch.isEmpty()) {
                    allWords.append(batch);
                    if (alive->load(std::memory_order_acquire) && !cancelToken->load()) {
                        const double decodedSec = completedAudioSec + (std::max)(0.0, static_cast<double>(tinyasr_file_position(asrFile.get())));
                        const double prog = std::clamp(decodedSec / totalAudioSec, 0.0, 0.99);
                        const double elapsedSec = (std::max)(0.05, static_cast<double>(wallTimer.elapsed()) / 1000.0);
                        const double xrt = decodedSec / elapsedSec;
                        postToUi([gen, batch, prog, xrt, segIdx, segCount = audioSegments.size()](TranscriptEngine *engine) {
                            if (gen != engine->m_jobGeneration || !engine->m_transcribing) {
                                return;
                            }
                            engine->m_model.appendWords(batch);
                            engine->m_progress = prog;
                            engine->m_realtimeFactor = xrt;
                            engine->m_statusText = (segCount > 1)
                                ? tr("Transcribing audio track %1/%2...").arg(segIdx + 1).arg(segCount)
                                : tr("Transcribing class audio...");
                            emit engine->progressChanged();
                        });
                    }
                }
            };

            auto pushCompleteChunks = [&](bool flushAll) {
                const qsizetype sampleSize = static_cast<qsizetype>(sizeof(float));
                while (pcmCarry.size() >= (flushAll ? sampleSize : kChunkBytes)) {
                    const qsizetype takeBytes = flushAll
                        ? (pcmCarry.size() / sampleSize) * sampleSize
                        : kChunkBytes;
                    if (takeBytes <= 0) {
                        break;
                    }
                    const qsizetype nSamples = takeBytes / sampleSize;
                    floatBuf.resize(nSamples);
                    std::memcpy(floatBuf.data(), pcmCarry.constData(), static_cast<size_t>(takeBytes));
                    pcmCarry.remove(0, takeBytes);

                    tinyasr_file_push(asrFile.get(), floatBuf.constData(), static_cast<size_t>(nSamples));
                    segPushedSec += static_cast<double>(nSamples) / static_cast<double>(kSampleRate);
                    drainReadyWords();

                    if (flushAll) {
                        break;
                    }
                }
            };

            QByteArray ffmpegStderr;
            auto drainStderr = [&]() {
                const QByteArray chunk = ffmpeg.readAllStandardError();
                if (!chunk.isEmpty() && ffmpegStderr.size() < 4096) {
                    ffmpegStderr.append(chunk.left(4096 - ffmpegStderr.size()));
                }
            };

            while (ffmpeg.state() != QProcess::NotRunning || ffmpeg.bytesAvailable() > 0) {
                if (cancelToken->load() || !alive->load(std::memory_order_acquire)) {
                    ffmpeg.kill();
                    ffmpeg.waitForFinished(1000);
                    return;
                }
                drainStderr();
                if (ffmpeg.bytesAvailable() > 0 || ffmpeg.waitForReadyRead(100)) {
                    pcmCarry.append(ffmpeg.readAllStandardOutput());
                    pushCompleteChunks(false);
                }
            }
            ffmpeg.waitForFinished(2000);
            drainStderr();
            pcmCarry.append(ffmpeg.readAllStandardOutput());
            pushCompleteChunks(true);

            if (cancelToken->load() || !alive->load(std::memory_order_acquire)) {
                return;
            }
            if ((ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode() != 0) && segPushedSec <= 0.0) {
                const QString detail = QString::fromUtf8(ffmpegStderr).trimmed();
                lastFfmpegError = detail.isEmpty()
                    ? tr("FFmpeg failed to decode class audio.")
                    : tr("FFmpeg failed to decode class audio: %1").arg(detail);
                // Adobe Connect archives often contain tiny header-only or corrupt
                // trailing cameraVoip FLV segments; skip unreadable segments so the
                // remaining lecture tracks and disk cache are preserved.
                completedAudioSec += (std::max)(0.0, seg.durationSec);
                continue;
            }

            ++decodedSegmentCount;
            tinyasr_file_finish(asrFile.get());
            drainReadyWords();

            // Atomically checkpoint completed segments to disk so multi-track
            // progress is never lost if a later segment fails or the app closes.
            if (!cachePath.isEmpty() && !allWords.isEmpty()) {
                saveCacheFile(cachePath, effectiveModelId, allWords);
            }

            completedAudioSec += (std::max)(seg.durationSec, segPushedSec);
        }

        if (cancelToken->load() || !alive->load()) {
            return;
        }

        if (decodedSegmentCount == 0 && allWords.isEmpty() && !lastFfmpegError.isEmpty()) {
            postFail(lastFfmpegError);
            return;
        }

        // Save local cache for instant reload next time.
        if (!cachePath.isEmpty() && !allWords.isEmpty()) {
            saveCacheFile(cachePath, effectiveModelId, allWords);
        }

        const double elapsedSec = (std::max)(0.05, static_cast<double>(wallTimer.elapsed()) / 1000.0);
        const double finalXrt = totalAudioSec / elapsedSec;

        postToUi([gen, finalXrt](TranscriptEngine *engine) {
            if (gen != engine->m_jobGeneration) {
                return;
            }
            engine->m_transcribing = false;
            engine->m_progress = 1.0;
            engine->m_realtimeFactor = finalXrt;
            engine->m_statusText = engine->m_model.wordCount() > 0
                ? tr("Transcript ready")
                : tr("No speech detected in audio");
            emit engine->stateChanged();
            emit engine->progressChanged();
            emit engine->transcriptionCompleted();
        });
    });

    m_worker = worker;
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_worker == worker) {
            m_worker = nullptr;
        }
    });
    worker->start();
#endif
}

void TranscriptEngine::cancel()
{
    cancelInternal(true);
}

void TranscriptEngine::cancelInternal(bool emitSignals)
{
    ++m_jobGeneration;
    if (m_cancelToken) {
        m_cancelToken->store(true);
    }
    if (m_worker && m_worker->isRunning()) {
        m_worker->wait(3000);
    }
    const bool wasTranscribing = m_transcribing;
    m_transcribing = false;
    if (wasTranscribing) {
        m_statusText = tr("Transcription cancelled");
    }
    if (emitSignals && wasTranscribing) {
        emit stateChanged();
        emit progressChanged();
    }
}

void TranscriptEngine::clearTranscript()
{
    cancelInternal(false);
    m_model.clear();
    m_loadedFromCache = false;
    m_progress = 0.0;
    m_realtimeFactor = 0.0;
    m_statusText.clear();
    m_errorMessage.clear();
    emit stateChanged();
    emit progressChanged();
}

void TranscriptEngine::clearCacheForSession(TimelineEngine *timeline, const QString &modelId)
{
    if (!timeline || timeline->archivePath().isEmpty()) {
        return;
    }
    const QStringList modelsToClear = modelId.trimmed().isEmpty()
        ? QStringList{QStringLiteral("en-fa"), QStringLiteral("fa")}
        : QStringList{TinyAsrManager::normalizeModelId(modelId)};

    for (const QString &m : modelsToClear) {
        const QString path = cacheFilePathFor(timeline->archivePath(), m, m_overrideCacheDir);
        if (!path.isEmpty()) {
            QFile::remove(path);
        }
    }
}

bool TranscriptEngine::migrateCacheForSession(const QString &oldArchivePath, const QString &newArchivePath)
{
    return migrateCacheFiles(oldArchivePath, newArchivePath, m_overrideCacheDir);
}

bool TranscriptEngine::writeSpeechSrtTo(const QString &srtPath, double totalDuration) const
{
    return m_model.exportSrt(srtPath, totalDuration);
}
