#pragma once

#include "DeckSlide.h"
#include "TimelineModels.h"

#include <QRectF>
#include <QString>
#include <QVector>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace LibreConnect {

enum class ScreenshareSensitivity {
    Conservative,
    Balanced,
    Sensitive
};

struct ScreenshareDetectConfig {
    int thumbWidth = 160;
    int thumbHeight = 90;
    int gridCols = 8;
    int gridRows = 6;
    double sampleFps = 1.0;

    double blockSadThreshold = 18.0;
    double changedBlockRatioThreshold = 0.22;
    double motionStableP75Threshold = 4.5;
    double minSlideDurationSec = 2.0;

    bool deduplicateRevisits = true;
    int dedupHammingThreshold = 5;
    bool mergeSmallScrolls = true;
    int maxSmallScrollShiftPx = 32;
    double smallScrollMatchSadThreshold = 8.5;
    QRectF cropRect = QRectF(0.0, 0.0, 1.0, 1.0);
};

struct GrayFrame {
    double timeSec = 0.0;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;
    std::uint64_t dhash = 0;
    double edgeDensity = 0.0;
};

struct FrameComparison {
    double globalSad = 0.0;
    double p75BlockSad = 0.0;
    double changedBlockRatio = 0.0;
    int hammingDistance = 0;
};

struct DetectedSlideCandidate {
    DeckSlide slide;
    std::uint64_t dhash = 0;
    double edgeDensity = 0.0;
    GrayFrame representativeFrame;
};

ScreenshareSensitivity parseScreenshareSensitivity(const QString &id);
QRectF normalizeCropRect(const QRectF &rect);
bool hasActiveCropRect(const QRectF &rect);

ScreenshareDetectConfig makeScreenshareDetectConfig(ScreenshareSensitivity sensitivity,
                                                    bool deduplicateRevisits = true,
                                                    double totalDurationSec = 0.0,
                                                    double customChangeRatio = -1.0,
                                                    double customMinDurationSec = -1.0,
                                                    int mergeSmallScrollsMode = -1,
                                                    const QRectF &cropRect = QRectF(0.0, 0.0, 1.0, 1.0));

std::uint64_t computeDifferenceHash64(const std::uint8_t *pixels, int width, int height);
int hammingDistance64(std::uint64_t a, std::uint64_t b);
double computeEdgeDensity(const std::uint8_t *pixels, int width, int height);

GrayFrame buildGrayFrame(double timeSec, int width, int height, std::vector<std::uint8_t> pixels);

FrameComparison compareGrayFrames(const GrayFrame &a,
                                  const GrayFrame &b,
                                  const ScreenshareDetectConfig &cfg);

QVector<DetectedSlideCandidate> detectSlidesFromGrayFrames(const QVector<GrayFrame> &frames,
                                                           double totalDurationSec,
                                                           const ScreenshareDetectConfig &cfg);

QVector<DeckSlide> detectScreenshareSlidesViaFfmpeg(
    const QString &ffmpegExe,
    const QVector<MediaSegment> &videoSegments,
    double totalDurationSec,
    const ScreenshareDetectConfig &cfg,
    const std::shared_ptr<std::atomic<bool>> &cancelToken,
    const std::function<void(double, const QString &)> &progressCb,
    bool &cancelledOut,
    QString &errorOut);

} // namespace LibreConnect
