#include "FfmpegPlanBuilder.h"
#include "FfmpegLocator.h"

#include <algorithm>
#include <cmath>

namespace LibreConnect {

ExportPreset parseExportPreset(QStringView id)
{
    const QStringView trimmed = id.trimmed();
    if (trimmed.compare(QLatin1String("hd"), Qt::CaseInsensitive) == 0) {
        return ExportPreset::Hd;
    }
    if (trimmed.compare(QLatin1String("audio"), Qt::CaseInsensitive) == 0) {
        return ExportPreset::Audio;
    }
    return ExportPreset::Telegram;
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

QString buildAudioFilterGraph(int firstAudioInputIdx,
                              const QVector<MediaSegment> &audioSegments,
                              VoiceEnhanceMode voiceEnhanceMode,
                              const QString &rnnModelPath,
                              bool allowArnndn,
                              bool skipDenoiserStage)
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
            parts << QStringLiteral("[amixed]%1[aout]").arg(res.filterExpression);
        } else {
            parts << QStringLiteral("[amixed]anull[aout]");
        }
    } else {
        parts << QStringLiteral("[amixed]anull[aout]");
    }

    return parts.join(QLatin1Char(';'));
}

FfmpegPlan buildFfmpegPlan(const ExportPlanInput &input)
{
    FfmpegPlan plan;
    plan.spec = presetSpec(input.preset);
    plan.videoEncoder = input.videoEncoder;

    const bool isAudioOnly = (input.preset == ExportPreset::Audio);
    if (isAudioOnly) {
        plan.pipeline = ExportPipelineKind::AudioOnly;
        plan.fps = plan.spec.screenshareFps;
    } else if (input.hasScreenshare) {
        plan.pipeline = ExportPipelineKind::Screenshare;
        plan.fps = plan.spec.screenshareFps;
    } else {
        plan.pipeline = ExportPipelineKind::WhiteboardPipe;
        plan.fps = plan.spec.wbFps;
    }

    const double safeDuration = (std::isfinite(input.totalDuration) && input.totalDuration > 0.0)
                                    ? input.totalDuration
                                    : 1.0;
    const QString durStr = QString::number(safeDuration, 'f', 3);

    QStringList &args = plan.arguments;
    args << QStringLiteral("-y")
         << QStringLiteral("-hide_banner")
         << QStringLiteral("-loglevel") << QStringLiteral("error");

    if (plan.pipeline != ExportPipelineKind::WhiteboardPipe) {
        args << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats");
    }

    int nextInputIdx = 0;
    const int firstVideoIdx = nextInputIdx;

    if (plan.pipeline == ExportPipelineKind::WhiteboardPipe) {
        args << QStringLiteral("-f") << QStringLiteral("rawvideo")
             << QStringLiteral("-pix_fmt") << QStringLiteral("bgra")
             << QStringLiteral("-s") << QStringLiteral("%1x%2").arg(plan.spec.width).arg(plan.spec.height)
             << QStringLiteral("-r") << QString::number(plan.fps)
             << QStringLiteral("-i") << QStringLiteral("pipe:0");
        ++nextInputIdx;
    } else if (plan.pipeline == ExportPipelineKind::Screenshare) {
        for (const MediaSegment &v : input.videoSegments) {
            args << QStringLiteral("-i") << v.filePath;
            ++nextInputIdx;
        }
    }

    const int firstAudioIdx = nextInputIdx;
    for (const MediaSegment &a : input.audioSegments) {
        args << QStringLiteral("-i") << a.filePath;
        ++nextInputIdx;
    }

    int srtInputIdx = -1;
    if (!isAudioOnly && !input.srtPath.isEmpty()) {
        srtInputIdx = nextInputIdx;
        args << QStringLiteral("-sub_charenc") << QStringLiteral("UTF-8")
             << QStringLiteral("-i") << input.srtPath;
        ++nextInputIdx;
    }

    QStringList filterParts;
    QString videoMapLabel;

    if (plan.pipeline == ExportPipelineKind::Screenshare) {
        filterParts << QStringLiteral("color=c=#0b0e14:s=%1x%2:r=%3:d=%4[base0]")
                           .arg(plan.spec.width)
                           .arg(plan.spec.height)
                           .arg(plan.fps)
                           .arg(durStr);

        const int videoCount = static_cast<int>(input.videoSegments.size());
        for (int k = 0; k < videoCount; ++k) {
            const MediaSegment &v = input.videoSegments.at(k);
            const QString offStr = QString::number(std::max(0.0, v.recordingOffsetSec), 'f', 3);
            const QString endStr = QString::number(std::max(v.recordingOffsetSec + 0.1, v.endSec()), 'f', 3);
            filterParts << QStringLiteral("[%1:v]scale=%2:%3:force_original_aspect_ratio=decrease,"
                                          "pad=%2:%3:(ow-iw)/2:(oh-ih)/2:color=#0b0e14,"
                                          "fps=%4,setpts=PTS-STARTPTS+%5/TB[v%6]")
                               .arg(firstVideoIdx + k)
                               .arg(plan.spec.width)
                               .arg(plan.spec.height)
                               .arg(plan.fps)
                               .arg(offStr)
                               .arg(k);
            filterParts << QStringLiteral("[base%1][v%2]overlay=eof_action=pass:enable='between(t,%3,%4)'[base%5]")
                               .arg(k)
                               .arg(k)
                               .arg(offStr)
                               .arg(endStr)
                               .arg(k + 1);
        }
        videoMapLabel = QStringLiteral("[base%1]").arg(videoCount);
    } else if (plan.pipeline == ExportPipelineKind::WhiteboardPipe) {
        videoMapLabel = QStringLiteral("0:v");
    }

    filterParts << buildAudioFilterGraph(firstAudioIdx,
                                        input.audioSegments,
                                        input.voiceEnhanceMode,
                                        input.rnnModelPath,
                                        input.allowArnndn,
                                        input.skipDenoiserStage);
    args << QStringLiteral("-filter_complex") << filterParts.join(QLatin1Char(';'));

    if (!isAudioOnly) {
        args << QStringLiteral("-map") << videoMapLabel;
        switch (input.videoEncoder) {
        case VideoEncoderKind::Libx264:
            args << QStringLiteral("-c:v") << QStringLiteral("libx264")
                 << QStringLiteral("-preset") << QStringLiteral("veryfast")
                 << QStringLiteral("-tune") << QStringLiteral("stillimage")
                 << QStringLiteral("-crf") << QString::number(plan.spec.crf)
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

    if (srtInputIdx >= 0) {
        args << QStringLiteral("-map") << QStringLiteral("%1:0").arg(srtInputIdx)
             << QStringLiteral("-c:s") << QStringLiteral("mov_text")
             << QStringLiteral("-metadata:s:s:0") << QStringLiteral("language=fas")
             << QStringLiteral("-metadata:s:s:0") << QStringLiteral("title=Chat");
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
