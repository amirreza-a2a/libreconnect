#include "SilenceSkipper.h"
#include "FfmpegLocator.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kMinEffectiveWindowSec = 0.75;

QVector<LibreConnect::SilenceInterval> mergeIntervals(QVector<LibreConnect::SilenceInterval> intervals)
{
    if (intervals.isEmpty()) {
        return {};
    }
    std::sort(intervals.begin(), intervals.end(),
              [](const LibreConnect::SilenceInterval &a, const LibreConnect::SilenceInterval &b) {
                  if (a.startSec != b.startSec) {
                      return a.startSec < b.startSec;
                  }
                  return a.endSec < b.endSec;
              });

    QVector<LibreConnect::SilenceInterval> merged;
    merged.reserve(intervals.size());
    for (const LibreConnect::SilenceInterval &iv : intervals) {
        if (!std::isfinite(iv.startSec) || !std::isfinite(iv.endSec) || iv.endSec <= iv.startSec) {
            continue;
        }
        if (merged.isEmpty() || iv.startSec > merged.last().endSec + 1e-4) {
            merged.append(iv);
        } else {
            merged.last().endSec = std::max(merged.last().endSec, iv.endSec);
        }
    }
    return merged;
}

QVector<LibreConnect::SilenceInterval> applyThresholdAndGuard(
    const QVector<LibreConnect::SilenceInterval> &rawSilences,
    double totalDurationSec,
    double minSilenceSec,
    double guardMarginSec)
{
    const double safeMin = std::max(0.25, minSilenceSec);
    const double safeGuard = std::max(0.0, guardMarginSec);
    const double safeTotal = (std::isfinite(totalDurationSec) && totalDurationSec > 0.0) ? totalDurationSec : 0.0;

    QVector<LibreConnect::SilenceInterval> out;
    out.reserve(rawSilences.size());
    for (const LibreConnect::SilenceInterval &iv : rawSilences) {
        const double rawStart = std::max(0.0, iv.startSec);
        const double rawEnd = safeTotal > 0.0 ? std::min(safeTotal, iv.endSec) : iv.endSec;
        const double rawDur = rawEnd - rawStart;
        if (rawDur < safeMin) {
            continue;
        }
        // Preserve a small speech guard margin on both sides (skipping leading
        // margin only when silence starts at t=0, and trailing margin at EOF).
        const double startPad = (rawStart <= 0.05) ? 0.0 : safeGuard;
        const double endPad = (safeTotal > 0.0 && rawEnd >= safeTotal - 0.05) ? 0.0 : safeGuard;
        const double adjStart = rawStart + startPad;
        const double adjEnd = rawEnd - endPad;
        if (adjEnd - adjStart >= std::min(kMinEffectiveWindowSec, safeMin)) {
            out.append({adjStart, adjEnd});
        }
    }
    return mergeIntervals(std::move(out));
}

} // namespace

SilenceSkipper::SilenceSkipper(QObject *parent)
    : QObject(parent)
{
}

SilenceSkipper::~SilenceSkipper()
{
    m_alive->store(false, std::memory_order_release);
    cancelAnalysisInternal();
}

QVector<LibreConnect::SilenceInterval> SilenceSkipper::extractSilencesFromWords(
    const QVector<LibreConnect::TranscriptWord> &words,
    double totalDurationSec,
    double minSilenceSec,
    double guardMarginSec)
{
    if (words.isEmpty()) {
        return {};
    }

    QVector<LibreConnect::SilenceInterval> speech;
    speech.reserve(words.size());
    double maxWordEnd = 0.0;
    for (const LibreConnect::TranscriptWord &w : words) {
        if (!std::isfinite(w.startSec)) {
            continue;
        }
        const double s = std::max(0.0, w.startSec);
        const double e = (std::isfinite(w.endSec) && w.endSec >= s) ? w.endSec : (s + 0.1);
        speech.append({s, e});
        maxWordEnd = std::max(maxWordEnd, e);
    }

    const QVector<LibreConnect::SilenceInterval> mergedSpeech = mergeIntervals(std::move(speech));
    if (mergedSpeech.isEmpty()) {
        return {};
    }

    const double effectiveTotal = (std::isfinite(totalDurationSec) && totalDurationSec > maxWordEnd)
        ? totalDurationSec
        : maxWordEnd;

    QVector<LibreConnect::SilenceInterval> rawSilences;
    double cursor = 0.0;
    for (const LibreConnect::SilenceInterval &sp : mergedSpeech) {
        if (sp.startSec > cursor) {
            rawSilences.append({cursor, sp.startSec});
        }
        cursor = std::max(cursor, sp.endSec);
    }
    if (effectiveTotal > cursor) {
        rawSilences.append({cursor, effectiveTotal});
    }

    return applyThresholdAndGuard(rawSilences, effectiveTotal, minSilenceSec, guardMarginSec);
}

QVector<LibreConnect::SilenceInterval> SilenceSkipper::parseFfmpegSilenceDetectOutput(
    const QByteArray &stderrBytes,
    double segmentOffsetSec,
    double segmentDurationSec)
{
    if (stderrBytes.isEmpty()) {
        return {};
    }

    static const QRegularExpression kStartRe(QStringLiteral(R"(silence_start:\s*(-?[0-9]+(?:\.[0-9]+)?))"));
    static const QRegularExpression kEndRe(QStringLiteral(R"(silence_end:\s*(-?[0-9]+(?:\.[0-9]+)?))"));

    const QString text = QString::fromUtf8(stderrBytes);
    const QStringList lines = text.split(QLatin1Char('\n'));

    QVector<LibreConnect::SilenceInterval> silences;
    const double baseOff = (std::isfinite(segmentOffsetSec) && segmentOffsetSec > 0.0) ? segmentOffsetSec : 0.0;
    const double safeDur = (std::isfinite(segmentDurationSec) && segmentDurationSec > 0.0) ? segmentDurationSec : 0.0;

    bool hasOpenStart = false;
    double openStart = 0.0;

    for (const QString &line : lines) {
        const QRegularExpressionMatch sm = kStartRe.match(line);
        if (sm.hasMatch()) {
            bool ok = false;
            const double val = sm.captured(1).toDouble(&ok);
            if (ok && std::isfinite(val)) {
                openStart = std::max(0.0, val);
                hasOpenStart = true;
            }
            continue;
        }
        const QRegularExpressionMatch em = kEndRe.match(line);
        if (em.hasMatch()) {
            bool ok = false;
            const double val = em.captured(1).toDouble(&ok);
            if (ok && std::isfinite(val)) {
                const double s = hasOpenStart ? openStart : 0.0;
                const double e = std::max(s, val);
                if (e > s) {
                    silences.append({baseOff + s, baseOff + e});
                }
                hasOpenStart = false;
            }
        }
    }

    // Handle files that end in silence (FFmpeg emits silence_start without a matching silence_end).
    if (hasOpenStart && safeDur > openStart) {
        silences.append({baseOff + openStart, baseOff + safeDur});
    }

    return mergeIntervals(std::move(silences));
}

QVector<LibreConnect::SilenceInterval> SilenceSkipper::computeGlobalSilencesFromTracks(
    const QVector<QVector<LibreConnect::SilenceInterval>> &perTrackSilences,
    const QVector<LibreConnect::MediaSegment> &audioSegments,
    double totalDurationSec,
    double minSilenceSec,
    double guardMarginSec)
{
    if (audioSegments.isEmpty() || totalDurationSec <= 0.0) {
        return {};
    }

    // Convert each track's silence intervals into speech intervals, union all speech
    // across tracks, and take the complement over [0, totalDurationSec].
    // This guarantees silence is only detected where EVERY audio track is silent.
    QVector<LibreConnect::SilenceInterval> allSpeech;
    const qsizetype count = audioSegments.size();
    for (qsizetype i = 0; i < count; ++i) {
        const LibreConnect::MediaSegment &seg = audioSegments.at(i);
        const double segStart = std::max(0.0, seg.recordingOffsetSec);
        const double segEnd = std::min(totalDurationSec, std::max(segStart, seg.endSec()));
        if (segEnd <= segStart) {
            continue;
        }

        const QVector<LibreConnect::SilenceInterval> trackSilences =
            (i < perTrackSilences.size()) ? mergeIntervals(perTrackSilences.at(i)) : QVector<LibreConnect::SilenceInterval>{};

        double cursor = segStart;
        for (const LibreConnect::SilenceInterval &sil : trackSilences) {
            const double s = std::clamp(sil.startSec, segStart, segEnd);
            const double e = std::clamp(sil.endSec, segStart, segEnd);
            if (s > cursor) {
                allSpeech.append({cursor, s});
            }
            cursor = std::max(cursor, e);
        }
        if (segEnd > cursor) {
            allSpeech.append({cursor, segEnd});
        }
    }

    const QVector<LibreConnect::SilenceInterval> mergedSpeech = mergeIntervals(std::move(allSpeech));
    QVector<LibreConnect::SilenceInterval> rawGlobalSilences;
    double cursor = 0.0;
    for (const LibreConnect::SilenceInterval &sp : mergedSpeech) {
        if (sp.startSec > cursor) {
            rawGlobalSilences.append({cursor, sp.startSec});
        }
        cursor = std::max(cursor, sp.endSec);
    }
    if (totalDurationSec > cursor) {
        rawGlobalSilences.append({cursor, totalDurationSec});
    }

    return applyThresholdAndGuard(rawGlobalSilences, totalDurationSec, minSilenceSec, guardMarginSec);
}

double SilenceSkipper::findSilenceEnd(const QVector<LibreConnect::SilenceInterval> &intervals,
                                      double positionSec)
{
    if (intervals.isEmpty() || !std::isfinite(positionSec) || positionSec < 0.0) {
        return -1.0;
    }

    auto it = std::upper_bound(
        intervals.cbegin(),
        intervals.cend(),
        positionSec,
        [](double pos, const LibreConnect::SilenceInterval &iv) {
            return pos < iv.startSec;
        });

    if (it == intervals.cbegin()) {
        return -1.0;
    }
    --it;
    if (positionSec >= it->startSec && positionSec < it->endSec) {
        return it->endSec;
    }
    return -1.0;
}

bool SilenceSkipper::binarySearchInSilence(const QVector<LibreConnect::SilenceInterval> &intervals,
                                           double positionSec)
{
    return findSilenceEnd(intervals, positionSec) > 0.0;
}

bool SilenceSkipper::isInSilence(double positionSec) const
{
    if (!m_ready || m_intervals.isEmpty()) {
        return false;
    }
    return binarySearchInSilence(m_intervals, positionSec);
}

double SilenceSkipper::silenceEndAt(double positionSec) const
{
    if (!m_ready || m_intervals.isEmpty()) {
        return -1.0;
    }
    return findSilenceEnd(m_intervals, positionSec);
}

void SilenceSkipper::clear()
{
    cancelAnalysisInternal();
    const bool changed = m_ready || m_analyzing || !m_intervals.isEmpty() || !m_sourceKind.isEmpty();
    m_intervals.clear();
    m_totalSilenceSec = 0.0;
    m_sessionDurationSec = 0.0;
    m_archivePath.clear();
    m_sourceKind.clear();
    m_ready = false;
    m_analyzing = false;
    if (changed) {
        emit stateChanged();
    }
}

void SilenceSkipper::applyIntervals(QVector<LibreConnect::SilenceInterval> intervals, const QString &sourceKind)
{
    m_intervals = std::move(intervals);
    double total = 0.0;
    for (const LibreConnect::SilenceInterval &iv : m_intervals) {
        total += iv.durationSec();
    }
    m_totalSilenceSec = total;
    m_sourceKind = sourceKind;
    m_ready = true;
    m_analyzing = false;
    emit stateChanged();
}

void SilenceSkipper::loadSession(TimelineEngine *timeline, TranscriptEngine *transcriptEngine)
{
    clear();
    if (!timeline || !timeline->loaded()) {
        return;
    }
    m_archivePath = timeline->archivePath();
    m_sessionDurationSec = timeline->totalDuration();

    if (transcriptEngine && transcriptEngine->hasTranscript() && transcriptEngine->model()) {
        const QVector<LibreConnect::TranscriptWord> words = transcriptEngine->model()->words();
        if (!words.isEmpty()) {
            applyIntervals(extractSilencesFromWords(words, m_sessionDurationSec),
                           QStringLiteral("vad_transcript"));
            return;
        }
    }
}

void SilenceSkipper::syncFromTranscript(TranscriptEngine *transcriptEngine, double totalDurationSec)
{
    if (!transcriptEngine || !transcriptEngine->hasTranscript() || !transcriptEngine->model()) {
        return;
    }
    const QVector<LibreConnect::TranscriptWord> words = transcriptEngine->model()->words();
    if (words.isEmpty()) {
        return;
    }
    cancelAnalysisInternal();
    const double dur = (std::isfinite(totalDurationSec) && totalDurationSec > 0.0)
        ? totalDurationSec
        : m_sessionDurationSec;
    m_sessionDurationSec = dur;
    applyIntervals(extractSilencesFromWords(words, dur), QStringLiteral("vad_transcript"));
}

void SilenceSkipper::analyzeAudioIfNeeded(TimelineEngine *timeline)
{
    if (!timeline || !timeline->loaded() || timeline->audioSegments().isEmpty()) {
        return;
    }
    if (m_ready && m_archivePath == timeline->archivePath()) {
        return;
    }
    if (m_analyzing && m_archivePath == timeline->archivePath()) {
        return;
    }

    const QString ffmpegExe = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    if (ffmpegExe.isEmpty()) {
        return;
    }

    cancelAnalysisInternal();
    m_archivePath = timeline->archivePath();
    m_sessionDurationSec = timeline->totalDuration();
    m_analyzing = true;
    m_ready = false;
    ++m_jobGeneration;
    const quint64 gen = m_jobGeneration;

    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    m_cancelToken = cancelToken;
    auto alive = m_alive;
    QPointer<SilenceSkipper> self(this);

    const QVector<LibreConnect::MediaSegment> audioSegments = timeline->audioSegments();
    const std::shared_ptr<QTemporaryDir> tempDirKeepAlive = timeline->tempDirHandle();
    const double totalDuration = timeline->totalDuration();

    emit stateChanged();

    QThread *worker = QThread::create([self, alive, cancelToken, gen, ffmpegExe,
                                       audioSegments, tempDirKeepAlive, totalDuration]() {
        QVector<QVector<LibreConnect::SilenceInterval>> perTrack;
        perTrack.reserve(audioSegments.size());

        for (const LibreConnect::MediaSegment &seg : audioSegments) {
            if (cancelToken->load(std::memory_order_acquire) || !alive->load(std::memory_order_acquire)) {
                return;
            }
            if (seg.filePath.isEmpty() || !QFileInfo::exists(seg.filePath)) {
                perTrack.emplaceBack();
                continue;
            }

            QProcess proc;
            proc.setProcessChannelMode(QProcess::SeparateChannels);
            const QStringList args = {
                QStringLiteral("-hide_banner"),
                QStringLiteral("-nostats"),
                QStringLiteral("-vn"),
                QStringLiteral("-i"), seg.filePath,
                QStringLiteral("-af"), QStringLiteral("silencedetect=noise=-34dB:d=1.2"),
                QStringLiteral("-f"), QStringLiteral("null"),
                QStringLiteral("-")
            };
            proc.start(ffmpegExe, args, QIODevice::ReadOnly);
            if (!proc.waitForStarted(5000)) {
                perTrack.emplaceBack();
                continue;
            }

            QByteArray stderrBuf;
            QByteArray lineCarry;
            auto consumeStderrChunk = [&](const QByteArray &chunk) {
                if (chunk.isEmpty()) {
                    return;
                }
                lineCarry.append(chunk);
                int nl = -1;
                while ((nl = lineCarry.indexOf('\n')) >= 0) {
                    const QByteArray line = lineCarry.left(nl + 1);
                    lineCarry.remove(0, nl + 1);
                    if (line.contains("silence_")) {
                        stderrBuf.append(line);
                    }
                }
                if (lineCarry.size() > 65536) {
                    lineCarry.clear();
                }
            };
            while (proc.state() != QProcess::NotRunning) {
                if (cancelToken->load(std::memory_order_acquire) || !alive->load(std::memory_order_acquire)) {
                    proc.kill();
                    proc.waitForFinished(1000);
                    return;
                }
                proc.waitForReadyRead(100);
                consumeStderrChunk(proc.readAllStandardError());
            }
            proc.waitForFinished(1000);
            consumeStderrChunk(proc.readAllStandardError());
            if (lineCarry.contains("silence_")) {
                stderrBuf.append(lineCarry);
            }

            perTrack.append(parseFfmpegSilenceDetectOutput(stderrBuf, seg.recordingOffsetSec, seg.durationSec));
        }

        if (cancelToken->load(std::memory_order_acquire) || !alive->load(std::memory_order_acquire)) {
            return;
        }

        QVector<LibreConnect::SilenceInterval> globalSilences =
            computeGlobalSilencesFromTracks(perTrack, audioSegments, totalDuration);

        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [self, alive, gen, globalSilences = std::move(globalSilences)]() mutable {
                if (!alive->load(std::memory_order_acquire) || !self || self->m_jobGeneration != gen) {
                    return;
                }
                self->applyIntervals(std::move(globalSilences), QStringLiteral("ffmpeg"));
            }, Qt::QueuedConnection);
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

void SilenceSkipper::cancelAnalysisInternal()
{
    ++m_jobGeneration;
    if (m_cancelToken) {
        m_cancelToken->store(true, std::memory_order_release);
    }
    if (m_worker && m_worker->isRunning()) {
        m_worker->wait(2000);
    }
    m_worker.clear();
    m_analyzing = false;
}
