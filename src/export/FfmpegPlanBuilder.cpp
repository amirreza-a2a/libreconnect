#include "FfmpegPlanBuilder.h"
#include "FfmpegLocator.h"

#include <QHash>

#include <algorithm>
#include <cmath>

namespace LibreConnect {

ExportPreset parseExportPreset(QStringView id)
{
    const QStringView trimmed = id.trimmed();
    if (trimmed.compare(QLatin1String("hd"), Qt::CaseInsensitive) == 0) {
        return ExportPreset::Hd;
    }
    if (trimmed.compare(QLatin1String("audio_review"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("podcast"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("review"), Qt::CaseInsensitive) == 0) {
        return ExportPreset::AudioReview;
    }
    if (trimmed.compare(QLatin1String("audio"), Qt::CaseInsensitive) == 0) {
        return ExportPreset::Audio;
    }
    return ExportPreset::Telegram;
}

WebcamExportLayout parseWebcamExportLayout(QStringView id)
{
    const QStringView trimmed = id.trimmed();
    if (trimmed.compare(QLatin1String("pip_tr"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("top_right"), Qt::CaseInsensitive) == 0) {
        return WebcamExportLayout::PipTopRight;
    }
    if (trimmed.compare(QLatin1String("pip_bl"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("bottom_left"), Qt::CaseInsensitive) == 0) {
        return WebcamExportLayout::PipBottomLeft;
    }
    if (trimmed.compare(QLatin1String("pip_tl"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("top_left"), Qt::CaseInsensitive) == 0) {
        return WebcamExportLayout::PipTopLeft;
    }
    if (trimmed.compare(QLatin1String("pip_br"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("bottom_right"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0
        || trimmed.compare(QLatin1String("pip"), Qt::CaseInsensitive) == 0) {
        return WebcamExportLayout::PipBottomRight;
    }
    return WebcamExportLayout::Off;
}

bool isAudioOnlyPreset(ExportPreset preset)
{
    return preset == ExportPreset::Audio || preset == ExportPreset::AudioReview;
}

PresetSpec presetSpec(ExportPreset preset)
{
    switch (preset) {
    case ExportPreset::Hd:
        return PresetSpec{
            1920,
            1080,
            20,
            15,
            23,
            QStringLiteral("2500k"),
            4,
            QStringLiteral("96k"),
            2,
            QStringLiteral(".mp4"),
            QStringLiteral("HD 1080p")
        };
    case ExportPreset::Audio:
        return PresetSpec{
            1280,
            720,
            15,
            10,
            27,
            QStringLiteral("1200k"),
            6,
            QStringLiteral("64k"),
            1,
            QStringLiteral(".m4a"),
            QStringLiteral("Audio M4A")
        };
    case ExportPreset::AudioReview:
        return PresetSpec{
            1280,
            720,
            15,
            10,
            27,
            QStringLiteral("1200k"),
            6,
            QStringLiteral("48k"),
            1,
            QStringLiteral(".m4a"),
            QStringLiteral("Audio Review M4A")
        };
    case ExportPreset::Telegram:
        break;
    }
    return PresetSpec{
        1280,
        720,
        15,
        10,
        27,
        QStringLiteral("1200k"),
        6,
        QStringLiteral("64k"),
        1,
        QStringLiteral(".mp4"),
        QStringLiteral("Telegram 720p")
    };
}

VideoEncoderKind selectVideoEncoderFromOutput(const QString &encodersOutput)
{
    if (encodersOutput.isEmpty()) {
        return VideoEncoderKind::Libx264;
    }
    if (FfmpegLocator::hasEncoderInOutput(encodersOutput, QStringLiteral("libx264"))) {
        return VideoEncoderKind::Libx264;
    }
    if (FfmpegLocator::hasEncoderInOutput(encodersOutput, QStringLiteral("libopenh264"))) {
        return VideoEncoderKind::Libopenh264;
    }
    if (FfmpegLocator::hasEncoderInOutput(encodersOutput, QStringLiteral("mpeg4"))) {
        return VideoEncoderKind::Mpeg4;
    }
    return VideoEncoderKind::Libx264;
}

std::optional<VideoEncoderKind> nextFallbackVideoEncoder(VideoEncoderKind current,
                                                         const QString &encodersOutput)
{
    switch (current) {
    case VideoEncoderKind::Libx264:
        if (FfmpegLocator::hasEncoderInOutput(encodersOutput, QStringLiteral("libopenh264"))) {
            return VideoEncoderKind::Libopenh264;
        }
        return VideoEncoderKind::Mpeg4;
    case VideoEncoderKind::Libopenh264:
        return VideoEncoderKind::Mpeg4;
    case VideoEncoderKind::Mpeg4:
        return std::nullopt;
    }
    return std::nullopt;
}

bool isVideoEncoderError(const QString &stderrText)
{
    const QString lower = stderrText.toLower();
    return lower.contains(QLatin1String("unknown encoder"))
        || lower.contains(QLatin1String("encoder not found"))
        || lower.contains(QLatin1String("error selecting an encoder"))
        || lower.contains(QLatin1String("error while opening encoder"))
        || lower.contains(QLatin1String("libx264"))
        || lower.contains(QLatin1String("libopenh264"))
        || lower.contains(QLatin1String("openh264"))
        || lower.contains(QLatin1String("noopenh264"));
}

ExportTrimRange normalizeTrimRange(double trimStartSec, double trimEndSec, double totalDuration)
{
    const double safeTotal = (std::isfinite(totalDuration) && totalDuration > 0.0) ? totalDuration : 1.0;
    const bool hasExplicitEnd = std::isfinite(trimEndSec) && trimEndSec > 0.0;
    const bool hasExplicitStart = std::isfinite(trimStartSec) && trimStartSec > 0.0;

    // Reject inverted ranges (start >= end) cleanly by falling back to the full duration.
    if (hasExplicitStart && hasExplicitEnd && trimStartSec >= trimEndSec) {
        return ExportTrimRange{0.0, safeTotal, safeTotal, false};
    }

    const double maxStart = std::max(0.0, safeTotal - 0.5);
    const double start = hasExplicitStart ? std::clamp(trimStartSec, 0.0, maxStart) : 0.0;

    double end = safeTotal;
    if (hasExplicitEnd && trimEndSec < safeTotal) {
        end = std::clamp(trimEndSec, std::min(safeTotal, start + 0.5), safeTotal);
    }

    ExportTrimRange range;
    range.startSec = start;
    range.endSec = std::min(safeTotal, std::max(start + 0.5, end));
    range.durationSec = std::max(0.5, range.endSec - range.startSec);
    range.isTrimmed = (range.startSec > 0.05) || (range.endSec < safeTotal - 0.05);
    return range;
}

bool parseTimestampSeconds(QStringView text, double *outSec)
{
    QString normalized;
    normalized.reserve(text.size());
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (u >= 0x06F0 && u <= 0x06F9) { // Persian digits ۰-۹
            normalized.append(QChar(QLatin1Char('0').unicode() + (u - 0x06F0)));
        } else if (u >= 0x0660 && u <= 0x0669) { // Arabic-Indic digits ٠-٩
            normalized.append(QChar(QLatin1Char('0').unicode() + (u - 0x0660)));
        } else if (!ch.isSpace()) {
            normalized.append(ch);
        }
    }
    if (normalized.isEmpty()) {
        return false;
    }

    const QStringList parts = normalized.split(QLatin1Char(':'));
    if (parts.size() < 1 || parts.size() > 3) {
        return false;
    }

    double total = 0.0;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        bool ok = false;
        const double val = parts.at(i).toDouble(&ok);
        if (!ok || !std::isfinite(val) || val < 0.0) {
            return false;
        }
        if (i > 0 && val >= 60.0) {
            return false;
        }
        total = total * 60.0 + val;
    }

    if (outSec) {
        *outSec = total;
    }
    return true;
}

QString formatTimestampSeconds(double seconds)
{
    const qint64 total = std::max<qint64>(0, static_cast<qint64>(std::llround(std::isfinite(seconds) ? seconds : 0.0)));
    const qint64 h = total / 3600;
    const qint64 m = (total % 3600) / 60;
    const qint64 s = total % 60;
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

QString buildAudioFilterGraph(int firstAudioInputIdx,
                              const QVector<MediaSegment> &audioSegments,
                              VoiceEnhanceMode voiceEnhanceMode,
                              const QString &rnnModelPath,
                              bool allowArnndn,
                              bool skipDenoiserStage,
                              double trimStartSec,
                              double trimEndSec,
                              bool trimSilence)
{
    QStringList parts;
    const int count = static_cast<int>(audioSegments.size());

    if (count == 0) {
        parts << QStringLiteral("anullsrc=channel_layout=mono:sample_rate=44100[amixed]");
    } else if (count == 1) {
        const qint64 delayMs = std::max<qint64>(
            0,
            static_cast<qint64>(std::llround(audioSegments.at(0).recordingOffsetSec * 1000.0)));
        if (delayMs > 0) {
            parts << QStringLiteral("[%1:a]aresample=44100:async=1,adelay=delays=%2:all=1[amixed]")
                         .arg(firstAudioInputIdx)
                         .arg(delayMs);
        } else {
            parts << QStringLiteral("[%1:a]aresample=44100:async=1[amixed]")
                         .arg(firstAudioInputIdx);
        }
    } else {
        QString mixInputs;
        for (int i = 0; i < count; ++i) {
            const int inIdx = firstAudioInputIdx + i;
            const qint64 delayMs = std::max<qint64>(
                0,
                static_cast<qint64>(std::llround(audioSegments.at(i).recordingOffsetSec * 1000.0)));
            if (delayMs > 0) {
                parts << QStringLiteral("[%1:a]aresample=44100:async=1,adelay=delays=%2:all=1[a%3]")
                             .arg(inIdx)
                             .arg(delayMs)
                             .arg(i);
            } else {
                parts << QStringLiteral("[%1:a]aresample=44100:async=1[a%2]")
                             .arg(inIdx)
                             .arg(i);
            }
            mixInputs += QStringLiteral("[a%1]").arg(i);
        }
        parts << QStringLiteral("%1amix=inputs=%2:duration=longest:dropout_transition=0:normalize=0[amixed]")
                     .arg(mixInputs)
                     .arg(count);
    }

    QString currentLabel = QStringLiteral("[amixed]");

    const bool hasTrim = (std::isfinite(trimStartSec) && trimStartSec > 0.05)
        || (std::isfinite(trimEndSec) && trimEndSec > 0.05);
    if (hasTrim) {
        const double safeStart = (std::isfinite(trimStartSec) && trimStartSec > 0.0) ? trimStartSec : 0.0;
        if (std::isfinite(trimEndSec) && trimEndSec > safeStart) {
            parts << QStringLiteral("%1atrim=start=%2:end=%3,asetpts=PTS-STARTPTS[atrimmed]")
                         .arg(currentLabel)
                         .arg(QString::number(safeStart, 'f', 3))
                         .arg(QString::number(trimEndSec, 'f', 3));
        } else {
            parts << QStringLiteral("%1atrim=start=%2,asetpts=PTS-STARTPTS[atrimmed]")
                         .arg(currentLabel)
                         .arg(QString::number(safeStart, 'f', 3));
        }
        currentLabel = QStringLiteral("[atrimmed]");
    }

    QStringList postFilters;
    if (voiceEnhanceMode != VoiceEnhanceMode::Off && count > 0) {
        AudioFilterOptions opts;
        opts.mode = voiceEnhanceMode;
        opts.rnnModelPath = rnnModelPath;
        opts.allowArnndn = allowArnndn;
        opts.allowLadspa = false;
        opts.skipDenoiserStage = skipDenoiserStage;
        opts.forExport = true;
        const AudioFilterResult res = buildVoiceFilterChain(opts);
        if (!res.filterExpression.isEmpty()) {
            postFilters << res.filterExpression;
        }
    }

    if (trimSilence && count > 0) {
        postFilters << QStringLiteral(
            "silenceremove=start_periods=1:start_duration=0.4:start_threshold=-35dB:"
            "stop_periods=-1:stop_duration=0.8:stop_threshold=-35dB:detection=rms");
    }

    if (!postFilters.isEmpty()) {
        parts << QStringLiteral("%1%2[aout]").arg(currentLabel, postFilters.join(QLatin1Char(',')));
    } else {
        parts << QStringLiteral("%1anull[aout]").arg(currentLabel);
    }

    return parts.join(QLatin1Char(';'));
}

QVector<WhiteboardKeyframeSpan> buildWhiteboardKeyframeSpans(const QVector<double> &eventTimesSec,
                                                             double trimStartSec,
                                                             double trimEndSec,
                                                             int maxFps)
{
    const double safeStart = (std::isfinite(trimStartSec) && trimStartSec >= 0.0) ? trimStartSec : 0.0;
    const double safeEnd = (std::isfinite(trimEndSec) && trimEndSec > safeStart + 0.05)
                               ? trimEndSec
                               : (safeStart + 0.1);
    const double minStep = 1.0 / static_cast<double>(std::max(1, maxFps));

    QVector<double> inside;
    inside.reserve(eventTimesSec.size());
    for (double t : eventTimesSec) {
        if (std::isfinite(t) && t > safeStart + 1e-4 && t < safeEnd - 1e-4) {
            inside.push_back(t);
        }
    }
    std::sort(inside.begin(), inside.end());

    // Coalesce rapid stroke/pointer bursts into buckets of width minStep,
    // emitting the LAST event timestamp in each bucket so final ink state is preserved.
    QVector<double> sampleTimes;
    sampleTimes.reserve(inside.size() + 1);
    sampleTimes.push_back(safeStart);

    int i = 0;
    while (i < inside.size()) {
        const double bucketStart = inside.at(i);
        double bucketEnd = bucketStart;
        int j = i + 1;
        while (j < inside.size() && (inside.at(j) - bucketStart) < minStep) {
            bucketEnd = inside.at(j);
            ++j;
        }
        if (bucketEnd > sampleTimes.constLast() + 1e-4 && bucketEnd < safeEnd - 1e-4) {
            sampleTimes.push_back(bucketEnd);
        }
        i = j;
    }

    QVector<WhiteboardKeyframeSpan> spans;
    spans.reserve(sampleTimes.size());
    for (int k = 0; k < sampleTimes.size(); ++k) {
        const double t0 = sampleTimes.at(k);
        const double t1 = (k + 1 < sampleTimes.size()) ? sampleTimes.at(k + 1) : safeEnd;
        const double dur = std::max(0.001, t1 - t0);
        spans.push_back(WhiteboardKeyframeSpan{t0, dur});
    }
    return spans;
}

QString formatFfconcatManifest(const QVector<WhiteboardConcatEntry> &entries)
{
    QString out = QStringLiteral("ffconcat version 1.0\n");
    QString lastEscaped;
    for (const WhiteboardConcatEntry &e : entries) {
        if (e.imagePath.isEmpty() || !std::isfinite(e.durationSec) || e.durationSec <= 0.0) {
            continue;
        }
        QString escaped = e.imagePath;
        escaped.replace(QLatin1Char('\\'), QLatin1Char('/'));
        escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
        out += QStringLiteral("file '%1'\nduration %2\n")
                   .arg(escaped, QString::number(e.durationSec, 'f', 3));
        lastEscaped = escaped;
    }
    if (!lastEscaped.isEmpty()) {
        // FFmpeg concat demuxer requires repeating the final file entry so its duration is honored.
        out += QStringLiteral("file '%1'\n").arg(lastEscaped);
    }
    return out;
}

FfmpegPlan buildFfmpegPlan(const ExportPlanInput &input)
{
    FfmpegPlan plan;
    plan.spec = presetSpec(input.preset);
    plan.videoEncoder = input.videoEncoder;

    const bool isAudioOnly = isAudioOnlyPreset(input.preset);
    const ExportTrimRange trim = normalizeTrimRange(input.trimStartSec, input.trimEndSec, input.totalDuration);
    const QString durStr = QString::number(trim.durationSec, 'f', 3);
    const QString canvasDurStr = QString::number(trim.endSec, 'f', 3);
    const bool effectiveTrimSilence = isAudioOnly && (input.trimSilence || input.preset == ExportPreset::AudioReview);

    QVector<MediaSegment> activeWebcamSegments;
    if (!isAudioOnly && input.webcamLayout != WebcamExportLayout::Off && !input.webcamSegments.isEmpty()) {
        activeWebcamSegments.reserve(input.webcamSegments.size());
        for (const MediaSegment &wc : input.webcamSegments) {
            if (wc.filePath.isEmpty()) {
                continue;
            }
            if (wc.endSec() <= trim.startSec + 0.05 || wc.recordingOffsetSec >= trim.endSec - 0.05) {
                continue;
            }
            activeWebcamSegments.push_back(wc);
        }
    }

    const bool isWebcamMainStage = !isAudioOnly
                                   && !input.hasScreenshare
                                   && !input.hasWhiteboard
                                   && !activeWebcamSegments.isEmpty();

    const bool useWhiteboardConcat = !isAudioOnly
                                     && !input.hasScreenshare
                                     && !isWebcamMainStage
                                     && !input.whiteboardConcatPath.isEmpty()
                                     && activeWebcamSegments.isEmpty();

    if (isAudioOnly) {
        plan.pipeline = ExportPipelineKind::AudioOnly;
        plan.fps = plan.spec.screenshareFps;
    } else if (input.hasScreenshare || isWebcamMainStage) {
        plan.pipeline = ExportPipelineKind::Screenshare;
        plan.fps = plan.spec.screenshareFps;
    } else if (useWhiteboardConcat) {
        plan.pipeline = ExportPipelineKind::WhiteboardConcat;
        plan.fps = plan.spec.wbFps;
    } else {
        plan.pipeline = ExportPipelineKind::WhiteboardPipe;
        plan.fps = plan.spec.wbFps;
    }

    struct ScreenshareSlot {
        bool isGap = false;
        int inputIdx = -1;
        double clipStartSec = 0.0;
        double clipEndSec = 0.0;
        bool needsTrim = false;
        double durationSec = 0.0;
    };

    QVector<MediaSegment> activeVideoSegments;
    if (!isAudioOnly && input.hasScreenshare && !isWebcamMainStage) {
        activeVideoSegments.reserve(input.videoSegments.size());
        for (const MediaSegment &v : input.videoSegments) {
            if (v.filePath.isEmpty()) {
                continue;
            }
            if (v.endSec() <= trim.startSec + 0.05 || v.recordingOffsetSec >= trim.endSec - 0.05) {
                continue;
            }
            activeVideoSegments.push_back(v);
        }
        std::stable_sort(activeVideoSegments.begin(), activeVideoSegments.end(),
                         [](const MediaSegment &a, const MediaSegment &b) {
                             return a.recordingOffsetSec < b.recordingOffsetSec;
                         });
    }

    QStringList &args = plan.arguments;
    args << QStringLiteral("-y")
         << QStringLiteral("-hide_banner")
         << QStringLiteral("-loglevel") << QStringLiteral("error");

    if (plan.pipeline != ExportPipelineKind::WhiteboardPipe) {
        args << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats");
    }

    int nextInputIdx = 0;
    QHash<QString, int> mediaInputIndexByPath;
    auto addOrReuseMediaInput = [&](const QString &filePath) -> int {
        if (const auto it = mediaInputIndexByPath.constFind(filePath); it != mediaInputIndexByPath.cend()) {
            return it.value();
        }
        const int idx = nextInputIdx++;
        args << QStringLiteral("-analyzeduration") << QStringLiteral("20M")
             << QStringLiteral("-probesize") << QStringLiteral("20M")
             << QStringLiteral("-i") << filePath;
        mediaInputIndexByPath.insert(filePath, idx);
        return idx;
    };

    QVector<ScreenshareSlot> screenshareSlots;
    if (plan.pipeline == ExportPipelineKind::WhiteboardConcat) {
        args << QStringLiteral("-f") << QStringLiteral("concat")
             << QStringLiteral("-safe") << QStringLiteral("0")
             << QStringLiteral("-i") << input.whiteboardConcatPath;
        ++nextInputIdx;
    } else if (plan.pipeline == ExportPipelineKind::WhiteboardPipe) {
        args << QStringLiteral("-f") << QStringLiteral("rawvideo")
             << QStringLiteral("-pix_fmt") << QStringLiteral("bgra")
             << QStringLiteral("-s") << QStringLiteral("%1x%2").arg(plan.spec.width).arg(plan.spec.height)
             << QStringLiteral("-r") << QString::number(plan.fps)
             << QStringLiteral("-i") << QStringLiteral("pipe:0");
        ++nextInputIdx;
    } else if (input.hasScreenshare && !isWebcamMainStage) {
        double cursor = trim.startSec;
        for (const MediaSegment &v : activeVideoSegments) {
            const double segStart = std::max(v.recordingOffsetSec, cursor);
            const double segEnd = std::min(v.endSec(), trim.endSec);
            if (segEnd <= segStart + 0.05) {
                continue;
            }
            if (segStart > cursor + 0.05) {
                ScreenshareSlot gap;
                gap.isGap = true;
                gap.durationSec = segStart - cursor;
                screenshareSlots.push_back(gap);
            }
            ScreenshareSlot slot;
            slot.isGap = false;
            slot.inputIdx = addOrReuseMediaInput(v.filePath);
            slot.clipStartSec = std::max(0.0, segStart - v.recordingOffsetSec);
            slot.clipEndSec = std::max(slot.clipStartSec + 0.05, segEnd - v.recordingOffsetSec);
            slot.needsTrim = (slot.clipStartSec > 0.001) || (segEnd < v.endSec() - 0.05);
            slot.durationSec = segEnd - segStart;
            screenshareSlots.push_back(slot);
            cursor = segEnd;
        }
        if (screenshareSlots.isEmpty() || trim.endSec > cursor + 0.05) {
            ScreenshareSlot tailGap;
            tailGap.isGap = true;
            tailGap.durationSec = std::max(0.1, trim.endSec - cursor);
            screenshareSlots.push_back(tailGap);
        }
    }

    const int firstAudioIdx = nextInputIdx;
    for (const MediaSegment &a : input.audioSegments) {
        const int idx = nextInputIdx++;
        args << QStringLiteral("-analyzeduration") << QStringLiteral("20M")
             << QStringLiteral("-probesize") << QStringLiteral("20M")
             << QStringLiteral("-i") << a.filePath;
        if (!mediaInputIndexByPath.contains(a.filePath)) {
            mediaInputIndexByPath.insert(a.filePath, idx);
        }
    }

    QVector<int> webcamInputIndices;
    if (!activeWebcamSegments.isEmpty()) {
        webcamInputIndices.reserve(activeWebcamSegments.size());
        for (const MediaSegment &wc : activeWebcamSegments) {
            webcamInputIndices.push_back(addOrReuseMediaInput(wc.filePath));
        }
    }

    int srtInputIdx = -1;
    if (!isAudioOnly && !input.srtPath.isEmpty()) {
        srtInputIdx = nextInputIdx;
        args << QStringLiteral("-sub_charenc") << QStringLiteral("UTF-8")
             << QStringLiteral("-i") << input.srtPath;
        ++nextInputIdx;
    }

    int speechSrtInputIdx = -1;
    if (!isAudioOnly && !input.speechSrtPath.isEmpty()) {
        speechSrtInputIdx = nextInputIdx;
        args << QStringLiteral("-sub_charenc") << QStringLiteral("UTF-8")
             << QStringLiteral("-i") << input.speechSrtPath;
        ++nextInputIdx;
    }

    auto pipOverlayCoords = [&](WebcamExportLayout layout) -> QString {
        const int margin = std::max(12, plan.spec.width / 80);
        switch (layout) {
        case WebcamExportLayout::PipTopRight:
            return QStringLiteral("x=W-w-%1:y=%1").arg(margin);
        case WebcamExportLayout::PipBottomLeft:
            return QStringLiteral("x=%1:y=H-h-%1").arg(margin);
        case WebcamExportLayout::PipTopLeft:
            return QStringLiteral("x=%1:y=%1").arg(margin);
        case WebcamExportLayout::PipBottomRight:
        case WebcamExportLayout::Off:
        default:
            return QStringLiteral("x=W-w-%1:y=H-h-%1").arg(margin);
        }
    };

    const int pipWidth = std::max(160, ((plan.spec.width * 22 / 100) / 2) * 2);
    const int pipHeight = std::max(120, ((pipWidth * 3 / 4) / 2) * 2);
    const QString pipCoords = pipOverlayCoords(input.webcamLayout);

    QStringList filterParts;
    QString videoMapLabel;
    bool useVfrVideo = false;

    auto appendTrimAlignedWebcamOverlays = [&](QString baseLabel, int overlayFps) -> QString {
        QString currentVideoLabel = std::move(baseLabel);
        for (int k = 0; k < activeWebcamSegments.size(); ++k) {
            const MediaSegment &wc = activeWebcamSegments.at(k);
            const double clipStartInSeg = std::max(0.0, trim.startSec - wc.recordingOffsetSec);
            const double clipEndInSeg = std::max(
                clipStartInSeg + 0.05,
                std::min(wc.endSec(), trim.endSec) - wc.recordingOffsetSec);
            const double relStart = std::max(0.0, wc.recordingOffsetSec - trim.startSec);
            const double relEnd = std::max(
                relStart + 0.05,
                std::min(wc.endSec(), trim.endSec) - trim.startSec);

            const QString trimPrefix = (clipStartInSeg > 0.001)
                                           ? QStringLiteral("trim=start=%1:end=%2,")
                                                 .arg(QString::number(clipStartInSeg, 'f', 3))
                                                 .arg(QString::number(clipEndInSeg, 'f', 3))
                                           : QString();
            const QString relStartStr = QString::number(relStart, 'f', 3);
            const QString relEndStr = QString::number(relEnd, 'f', 3);

            filterParts << QStringLiteral("[%1:v]%2scale=%3:%4:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=fast_bilinear,"
                                          "pad=iw+4:ih+4:2:2:color=#1e293b,"
                                          "fps=%5,setpts=PTS-STARTPTS+%6/TB[wc%7]")
                               .arg(webcamInputIndices.at(k))
                               .arg(trimPrefix)
                               .arg(pipWidth)
                               .arg(pipHeight)
                               .arg(overlayFps)
                               .arg(relStartStr)
                               .arg(k);
            const QString nextLabel = QStringLiteral("[wcbase%1]").arg(k + 1);
            filterParts << QStringLiteral("%1[wc%2]overlay=%3:eof_action=pass:enable='between(t,%4,%5)'%6")
                               .arg(currentVideoLabel)
                               .arg(k)
                               .arg(pipCoords)
                               .arg(relStartStr)
                               .arg(relEndStr)
                               .arg(nextLabel);
            currentVideoLabel = nextLabel;
        }
        return currentVideoLabel;
    };

    if (isWebcamMainStage) {
        filterParts << QStringLiteral("color=c=#0b0e14:s=%1x%2:r=%3:d=%4[base0]")
                           .arg(plan.spec.width)
                           .arg(plan.spec.height)
                           .arg(plan.fps)
                           .arg(canvasDurStr);

        const int wcCount = static_cast<int>(activeWebcamSegments.size());
        for (int k = 0; k < wcCount; ++k) {
            const MediaSegment &wc = activeWebcamSegments.at(k);
            const QString offStr = QString::number(std::max(0.0, wc.recordingOffsetSec), 'f', 3);
            const QString endStr = QString::number(std::max(wc.recordingOffsetSec + 0.1, wc.endSec()), 'f', 3);
            filterParts << QStringLiteral("[%1:v]scale=%2:%3:force_original_aspect_ratio=decrease,"
                                          "pad=%2:%3:(ow-iw)/2:(oh-ih)/2:color=#0b0e14,"
                                          "fps=%4,setpts=PTS-STARTPTS+%5/TB[wc%6]")
                               .arg(webcamInputIndices.at(k))
                               .arg(plan.spec.width)
                               .arg(plan.spec.height)
                               .arg(plan.fps)
                               .arg(offStr)
                               .arg(k);
            filterParts << QStringLiteral("[base%1][wc%2]overlay=eof_action=pass:enable='between(t,%3,%4)'[base%5]")
                               .arg(k)
                               .arg(k)
                               .arg(offStr)
                               .arg(endStr)
                               .arg(k + 1);
        }
        if (trim.isTrimmed) {
            filterParts << QStringLiteral("[base%1]trim=start=%2:end=%3,setpts=PTS-STARTPTS[vtrimmed]")
                               .arg(wcCount)
                               .arg(QString::number(trim.startSec, 'f', 3))
                               .arg(QString::number(trim.endSec, 'f', 3));
            videoMapLabel = QStringLiteral("[vtrimmed]");
        } else {
            videoMapLabel = QStringLiteral("[base%1]").arg(wcCount);
        }
    } else if (plan.pipeline == ExportPipelineKind::Screenshare) {
        // Timeline concat avoids N chained full-frame overlays and preserves native VFR
        // of Adobe Connect screenshare FLVs (often 1-3 fps) when no webcam PiP is active.
        const int slotCount = static_cast<int>(screenshareSlots.size());
        QString concatInputs;
        for (int k = 0; k < slotCount; ++k) {
            const ScreenshareSlot &slot = screenshareSlots.at(k);
            if (slot.isGap) {
                filterParts << QStringLiteral("color=c=#0b0e14:s=%1x%2:r=1:d=%3,"
                                              "setsar=1,format=yuv420p,settb=1/1000,setpts=PTS-STARTPTS[v%4]")
                                   .arg(plan.spec.width)
                                   .arg(plan.spec.height)
                                   .arg(QString::number(slot.durationSec, 'f', 3))
                                   .arg(k);
            } else {
                const QString trimPrefix = slot.needsTrim
                                               ? QStringLiteral("trim=start=%1:end=%2,")
                                                     .arg(QString::number(slot.clipStartSec, 'f', 3))
                                                     .arg(QString::number(slot.clipEndSec, 'f', 3))
                                               : QString();
                filterParts << QStringLiteral("[%1:v]%2scale=%3:%4:force_original_aspect_ratio=decrease:flags=fast_bilinear,"
                                              "pad=%3:%4:(ow-iw)/2:(oh-ih)/2:color=#0b0e14,"
                                              "setsar=1,format=yuv420p,settb=1/1000,setpts=PTS-STARTPTS[v%5]")
                                   .arg(slot.inputIdx)
                                   .arg(trimPrefix)
                                   .arg(plan.spec.width)
                                   .arg(plan.spec.height)
                                   .arg(k);
            }
            concatInputs += QStringLiteral("[v%1]").arg(k);
        }

        QString mainLabel;
        if (slotCount == 1) {
            mainLabel = QStringLiteral("[v0]");
        } else {
            filterParts << QStringLiteral("%1concat=n=%2:v=1:a=0[vmain]")
                               .arg(concatInputs)
                               .arg(slotCount);
            mainLabel = QStringLiteral("[vmain]");
        }

        if (activeWebcamSegments.isEmpty()) {
            videoMapLabel = mainLabel;
            useVfrVideo = true;
        } else {
            // Convert concatenated screenshare to constant fps once so PiP webcam frames play smoothly.
            filterParts << QStringLiteral("%1fps=%2[vpipbase]")
                               .arg(mainLabel)
                               .arg(plan.fps);
            videoMapLabel = appendTrimAlignedWebcamOverlays(QStringLiteral("[vpipbase]"), plan.fps);
        }
    } else if (plan.pipeline == ExportPipelineKind::WhiteboardConcat) {
        videoMapLabel = QStringLiteral("0:v");
        useVfrVideo = true;
    } else if (plan.pipeline == ExportPipelineKind::WhiteboardPipe) {
        if (activeWebcamSegments.isEmpty()) {
            videoMapLabel = QStringLiteral("0:v");
        } else {
            videoMapLabel = appendTrimAlignedWebcamOverlays(QStringLiteral("[0:v]"), plan.fps);
        }
    }

    filterParts << buildAudioFilterGraph(firstAudioIdx,
                                        input.audioSegments,
                                        input.voiceEnhanceMode,
                                        input.rnnModelPath,
                                        input.allowArnndn,
                                        input.skipDenoiserStage,
                                        trim.isTrimmed ? trim.startSec : 0.0,
                                        trim.isTrimmed ? trim.endSec : 0.0,
                                        effectiveTrimSilence);
    args << QStringLiteral("-filter_complex") << filterParts.join(QLatin1Char(';'));

    if (!isAudioOnly) {
        args << QStringLiteral("-map") << videoMapLabel;
        if (useVfrVideo) {
            args << QStringLiteral("-vsync") << QStringLiteral("vfr");
        }
        switch (input.videoEncoder) {
        case VideoEncoderKind::Libx264:
            args << QStringLiteral("-c:v") << QStringLiteral("libx264")
                 << QStringLiteral("-preset") << QStringLiteral("veryfast");
            if (!isWebcamMainStage) {
                args << QStringLiteral("-tune") << QStringLiteral("stillimage");
            }
            if (useVfrVideo) {
                args << QStringLiteral("-g") << QStringLiteral("60");
            }
            args << QStringLiteral("-crf") << QString::number(plan.spec.crf)
                 << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
            break;
        case VideoEncoderKind::Libopenh264:
            args << QStringLiteral("-c:v") << QStringLiteral("libopenh264")
                 << QStringLiteral("-b:v") << plan.spec.openh264Bitrate
                 << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
            break;
        case VideoEncoderKind::Mpeg4:
            args << QStringLiteral("-c:v") << QStringLiteral("mpeg4")
                 << QStringLiteral("-q:v") << QString::number(plan.spec.mpeg4Qscale)
                 << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
            break;
        }
    }

    args << QStringLiteral("-map") << QStringLiteral("[aout]")
         << QStringLiteral("-c:a") << QStringLiteral("aac")
         << QStringLiteral("-b:a") << plan.spec.audioBitrate
         << QStringLiteral("-ac") << QString::number(plan.spec.audioChannels)
         << QStringLiteral("-ar") << QStringLiteral("44100");

    if (srtInputIdx >= 0 || speechSrtInputIdx >= 0) {
        int subOutIdx = 0;
        if (srtInputIdx >= 0) {
            args << QStringLiteral("-map") << QStringLiteral("%1:0").arg(srtInputIdx);
        }
        if (speechSrtInputIdx >= 0) {
            args << QStringLiteral("-map") << QStringLiteral("%1:0").arg(speechSrtInputIdx);
        }
        args << QStringLiteral("-c:s") << QStringLiteral("mov_text");
        if (srtInputIdx >= 0) {
            args << QStringLiteral("-metadata:s:s:%1").arg(subOutIdx) << QStringLiteral("language=fas")
                 << QStringLiteral("-metadata:s:s:%1").arg(subOutIdx) << QStringLiteral("title=Chat");
            ++subOutIdx;
        }
        if (speechSrtInputIdx >= 0) {
            args << QStringLiteral("-metadata:s:s:%1").arg(subOutIdx) << QStringLiteral("language=fas")
                 << QStringLiteral("-metadata:s:s:%1").arg(subOutIdx) << QStringLiteral("title=Speech");
            ++subOutIdx;
        }
    }

    // Explicit container format so staged ".libreconnect.part" filenames mux reliably.
    const QString muxerFormat = isAudioOnly ? QStringLiteral("ipod") : QStringLiteral("mp4");
    args << QStringLiteral("-t") << durStr
         << QStringLiteral("-movflags") << QStringLiteral("+faststart")
         << QStringLiteral("-f") << muxerFormat
         << input.outputPath;

    return plan;
}

QStringList buildDeepFilterCliArgs(const QString &inputWavPath, const QString &outputDir)
{
    return {
        QStringLiteral("--compensate-delay"),
        QStringLiteral("--atten-lim-db"),
        QStringLiteral("85"),
        QStringLiteral("-o"),
        outputDir,
        inputWavPath
    };
}

} // namespace LibreConnect
