#pragma once

#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>

#include <optional>

#include "AudioFilterChain.h"
#include "TimelineModels.h"

namespace LibreConnect {

enum class ExportPreset {
    Telegram,
    Hd,
    Audio
};

enum class ExportPipelineKind {
    AudioOnly,
    Screenshare,
    WhiteboardPipe
};

enum class VideoEncoderKind {
    Libx264,
    Libopenh264,
    Mpeg4
};

struct PresetSpec {
    int width = 1280;
    int height = 720;
    int screenshareFps = 15;
    int wbFps = 10;
    int crf = 27;
    QString openh264Bitrate;
    int mpeg4Qscale = 6;
    QString audioBitrate;
    int audioChannels = 1;
    QString extension;
    QString label;
};

struct ExportPlanInput {
    ExportPreset preset = ExportPreset::Telegram;
    VideoEncoderKind videoEncoder = VideoEncoderKind::Libx264;
    bool hasScreenshare = false;
    VoiceEnhanceMode voiceEnhanceMode = VoiceEnhanceMode::Off;
    QString rnnModelPath;
    bool allowArnndn = true;
    bool skipDenoiserStage = false;
    double totalDuration = 1.0;
    QVector<MediaSegment> audioSegments;
    QVector<MediaSegment> videoSegments;
    QString srtPath;
    QString outputPath;
};

struct FfmpegPlan {
    ExportPipelineKind pipeline = ExportPipelineKind::AudioOnly;
    VideoEncoderKind videoEncoder = VideoEncoderKind::Libx264;
    PresetSpec spec;
    int fps = 0;
    QStringList arguments;
};

ExportPreset parseExportPreset(QStringView id);
PresetSpec presetSpec(ExportPreset preset);

VideoEncoderKind selectVideoEncoderFromOutput(const QString &encodersOutput);
std::optional<VideoEncoderKind> nextFallbackVideoEncoder(VideoEncoderKind current,
                                                         const QString &encodersOutput);
bool isVideoEncoderError(const QString &stderrText);

QString buildAudioFilterGraph(int firstAudioInputIdx,
                              const QVector<MediaSegment> &audioSegments,
                              VoiceEnhanceMode voiceEnhanceMode,
                              const QString &rnnModelPath = QString(),
                              bool allowArnndn = true,
                              bool skipDenoiserStage = false);

FfmpegPlan buildFfmpegPlan(const ExportPlanInput &input);
QStringList buildDeepFilterCliArgs(const QString &inputWavPath, const QString &outputDir);

} // namespace LibreConnect
