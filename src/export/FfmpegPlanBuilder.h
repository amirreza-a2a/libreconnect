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
    Audio,
    AudioReview
};

enum class ExportPipelineKind {
    AudioOnly,
    Screenshare,
    WhiteboardPipe,
    WhiteboardConcat
};

enum class VideoEncoderKind {
    Libx264,
    Libopenh264,
    Mpeg4
};

enum class WebcamExportLayout {
    Off = 0,
    PipBottomRight = 1,
    PipTopRight = 2,
    PipBottomLeft = 3,
    PipTopLeft = 4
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
    bool hasWhiteboard = false;
    WebcamExportLayout webcamLayout = WebcamExportLayout::Off;
    VoiceEnhanceMode voiceEnhanceMode = VoiceEnhanceMode::Off;
    QString rnnModelPath;
    bool allowArnndn = true;
    bool skipDenoiserStage = false;
    double totalDuration = 1.0;
    double trimStartSec = 0.0;
    double trimEndSec = 0.0;
    bool trimSilence = false;
    QVector<MediaSegment> audioSegments;
    QVector<MediaSegment> videoSegments;
    QVector<MediaSegment> webcamSegments;
    QString whiteboardConcatPath;
    QString srtPath;
    QString speechSrtPath;
    QString outputPath;
};

struct WhiteboardKeyframeSpan {
    double sampleTimeSec = 0.0;
    double durationSec = 0.0;
};

struct WhiteboardConcatEntry {
    QString imagePath;
    double durationSec = 0.0;
};

struct ExportTrimRange {
    double startSec = 0.0;
    double endSec = 1.0;
    double durationSec = 1.0;
    bool isTrimmed = false;
};

struct FfmpegPlan {
    ExportPipelineKind pipeline = ExportPipelineKind::AudioOnly;
    VideoEncoderKind videoEncoder = VideoEncoderKind::Libx264;
    PresetSpec spec;
    int fps = 0;
    QStringList arguments;
};

ExportPreset parseExportPreset(QStringView id);
WebcamExportLayout parseWebcamExportLayout(QStringView id);
bool isAudioOnlyPreset(ExportPreset preset);
PresetSpec presetSpec(ExportPreset preset);

ExportTrimRange normalizeTrimRange(double trimStartSec, double trimEndSec, double totalDuration);
bool parseTimestampSeconds(QStringView text, double *outSec);
QString formatTimestampSeconds(double seconds);

VideoEncoderKind selectVideoEncoderFromOutput(const QString &encodersOutput);
std::optional<VideoEncoderKind> nextFallbackVideoEncoder(VideoEncoderKind current,
                                                         const QString &encodersOutput);
bool isVideoEncoderError(const QString &stderrText);

QString buildAudioFilterGraph(int firstAudioInputIdx,
                              const QVector<MediaSegment> &audioSegments,
                              VoiceEnhanceMode voiceEnhanceMode,
                              const QString &rnnModelPath = QString(),
                              bool allowArnndn = true,
                              bool skipDenoiserStage = false,
                              double trimStartSec = 0.0,
                              double trimEndSec = 0.0,
                              bool trimSilence = false);

QVector<WhiteboardKeyframeSpan> buildWhiteboardKeyframeSpans(const QVector<double> &eventTimesSec,
                                                             double trimStartSec,
                                                             double trimEndSec,
                                                             int maxFps);
QString formatFfconcatManifest(const QVector<WhiteboardConcatEntry> &entries);

FfmpegPlan buildFfmpegPlan(const ExportPlanInput &input);
QStringList buildDeepFilterCliArgs(const QString &inputWavPath, const QString &outputDir);

} // namespace LibreConnect
