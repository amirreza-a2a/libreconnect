#pragma once

#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>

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

struct PresetSpec {
    int width = 1280;
    int height = 720;
    int screenshareFps = 15;
    int wbFps = 10;
    int crf = 27;
    QString audioBitrate;
    int audioChannels = 1;
    QString extension;
    QString label;
};

struct ExportPlanInput {
    ExportPreset preset = ExportPreset::Telegram;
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
    PresetSpec spec;
    int fps = 0;
    QStringList arguments;
};

ExportPreset parseExportPreset(QStringView id);
PresetSpec presetSpec(ExportPreset preset);

QString buildAudioFilterGraph(int firstAudioInputIdx,
                              const QVector<MediaSegment> &audioSegments,
                              VoiceEnhanceMode voiceEnhanceMode,
                              const QString &rnnModelPath = QString(),
                              bool allowArnndn = true,
                              bool skipDenoiserStage = false);

FfmpegPlan buildFfmpegPlan(const ExportPlanInput &input);
QStringList buildDeepFilterCliArgs(const QString &inputWavPath, const QString &outputDir);

} // namespace LibreConnect
