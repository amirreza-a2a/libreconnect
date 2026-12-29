#include "ScreenshareSlideDetector.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>

#include <algorithm>
#include <optional>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace LibreConnect {

namespace {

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

class ScopedScanProcess
{
public:
    ScopedScanProcess() = default;
    ~ScopedScanProcess() { terminateNow(); }

    ScopedScanProcess(const ScopedScanProcess &) = delete;
    ScopedScanProcess &operator=(const ScopedScanProcess &) = delete;

    QProcess &process() { return m_process; }
    void terminateNow() { terminateProcessSafely(m_process); }

private:
    QProcess m_process;
};

} // namespace

ScreenshareSensitivity parseScreenshareSensitivity(const QString &id)
{
    const QString key = id.trimmed().toLower();
    if (key == QLatin1String("conservative") || key == QLatin1String("low")) {
        return ScreenshareSensitivity::Conservative;
    }
    if (key == QLatin1String("sensitive") || key == QLatin1String("high")) {
        return ScreenshareSensitivity::Sensitive;
    }
    return ScreenshareSensitivity::Balanced;
}

QRectF normalizeCropRect(const QRectF &rect)
{
    if (!rect.isValid() || rect.width() <= 0.0 || rect.height() <= 0.0) {
        return QRectF(0.0, 0.0, 1.0, 1.0);
    }
    if (!std::isfinite(rect.x()) || !std::isfinite(rect.y())
        || !std::isfinite(rect.width()) || !std::isfinite(rect.height())) {
        return QRectF(0.0, 0.0, 1.0, 1.0);
    }

    constexpr double kMinSize = 0.10;
    double x = std::clamp(rect.x(), 0.0, 1.0 - kMinSize);
    double y = std::clamp(rect.y(), 0.0, 1.0 - kMinSize);
    double w = std::clamp(rect.width(), kMinSize, 1.0 - x);
    double h = std::clamp(rect.height(), kMinSize, 1.0 - y);

    if (x <= 0.001 && y <= 0.001 && w >= 0.999 && h >= 0.999) {
        return QRectF(0.0, 0.0, 1.0, 1.0);
    }
    return QRectF(x, y, w, h);
}

bool hasActiveCropRect(const QRectF &rect)
{
    const QRectF norm = normalizeCropRect(rect);
    return norm.x() > 0.001 || norm.y() > 0.001 || norm.width() < 0.999 || norm.height() < 0.999;
}

ScreenshareDetectConfig makeScreenshareDetectConfig(ScreenshareSensitivity sensitivity,
                                                    bool deduplicateRevisits,
                                                    double totalDurationSec,
                                                    double customChangeRatio,
                                                    double customMinDurationSec,
                                                    int mergeSmallScrollsMode,
                                                    const QRectF &cropRect)
{
    ScreenshareDetectConfig cfg;
    cfg.deduplicateRevisits = deduplicateRevisits;
    // Keep scanning fast (< 8s) even on 2-hour recordings by dropping to 0.5 fps above 60 min.
    cfg.sampleFps = (totalDurationSec > 3600.0) ? 0.5 : 1.0;

    switch (sensitivity) {
    case ScreenshareSensitivity::Conservative:
        cfg.blockSadThreshold = 19.0;
        cfg.changedBlockRatioThreshold = 0.27;
        cfg.motionStableP75Threshold = 5.0;
        cfg.minSlideDurationSec = 2.5;
        cfg.dedupHammingThreshold = 7;
        cfg.mergeSmallScrolls = true;
        cfg.maxSmallScrollShiftPx = 42;
        break;
    case ScreenshareSensitivity::Balanced:
        cfg.blockSadThreshold = 18.0;
        cfg.changedBlockRatioThreshold = 0.22;
        cfg.motionStableP75Threshold = 4.5;
        cfg.minSlideDurationSec = 2.0;
        cfg.dedupHammingThreshold = 5;
        cfg.mergeSmallScrolls = true;
        cfg.maxSmallScrollShiftPx = 32;
        break;
    case ScreenshareSensitivity::Sensitive:
        cfg.blockSadThreshold = 14.0;
        cfg.changedBlockRatioThreshold = 0.14;
        cfg.motionStableP75Threshold = 4.0;
        cfg.minSlideDurationSec = 1.5;
        cfg.dedupHammingThreshold = 3;
        cfg.mergeSmallScrolls = false;
        break;
    }

    if (std::isfinite(customChangeRatio) && customChangeRatio > 0.0) {
        cfg.changedBlockRatioThreshold = std::clamp(customChangeRatio, 0.08, 0.50);
    }
    if (std::isfinite(customMinDurationSec) && customMinDurationSec > 0.0) {
        cfg.minSlideDurationSec = std::clamp(customMinDurationSec, 0.5, 10.0);
    }
    if (mergeSmallScrollsMode == 0) {
        cfg.mergeSmallScrolls = false;
    } else if (mergeSmallScrollsMode > 0) {
        cfg.mergeSmallScrolls = true;
    }
    cfg.cropRect = normalizeCropRect(cropRect);

    return cfg;
}

std::uint64_t computeDifferenceHash64(const std::uint8_t *pixels, int width, int height)
{
    if (!pixels || width < 9 || height < 8) {
        return 0;
    }

    constexpr int kCols = 9;
    constexpr int kRows = 8;
    double grid[kRows][kCols]{};

    for (int r = 0; r < kRows; ++r) {
        const int y0 = (r * height) / kRows;
        const int y1 = std::max(y0 + 1, ((r + 1) * height) / kRows);
        for (int c = 0; c < kCols; ++c) {
            const int x0 = (c * width) / kCols;
            const int x1 = std::max(x0 + 1, ((c + 1) * width) / kCols);
            std::uint64_t sum = 0;
            std::uint64_t count = 0;
            for (int y = y0; y < y1; ++y) {
                const std::uint8_t *row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
                for (int x = x0; x < x1; ++x) {
                    sum += row[x];
                    ++count;
                }
            }
            grid[r][c] = count > 0 ? (static_cast<double>(sum) / static_cast<double>(count)) : 0.0;
        }
    }

    std::uint64_t hash = 0;
    int bit = 0;
    for (int r = 0; r < kRows; ++r) {
        for (int c = 0; c < kCols - 1; ++c) {
            if (grid[r][c] < grid[r][c + 1]) {
                hash |= (std::uint64_t{1} << bit);
            }
            ++bit;
        }
    }
    return hash;
}

int hammingDistance64(std::uint64_t a, std::uint64_t b)
{
    return std::popcount(a ^ b);
}

double computeEdgeDensity(const std::uint8_t *pixels, int width, int height)
{
    if (!pixels || width < 3 || height < 3) {
        return 0.0;
    }
    std::uint64_t strongEdges = 0;
    const std::uint64_t total = static_cast<std::uint64_t>(width - 1) * static_cast<std::uint64_t>(height - 1);
    for (int y = 0; y < height - 1; ++y) {
        const std::uint8_t *row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
        const std::uint8_t *nextRow = row + width;
        for (int x = 0; x < width - 1; ++x) {
            const int gx = std::abs(static_cast<int>(row[x + 1]) - static_cast<int>(row[x]));
            const int gy = std::abs(static_cast<int>(nextRow[x]) - static_cast<int>(row[x]));
            if (gx + gy >= 28) {
                ++strongEdges;
            }
        }
    }
    return total > 0 ? (static_cast<double>(strongEdges) / static_cast<double>(total)) : 0.0;
}

GrayFrame buildGrayFrame(double timeSec, int width, int height, std::vector<std::uint8_t> pixels)
{
    GrayFrame f;
    f.timeSec = std::max(0.0, timeSec);
    f.width = width;
    f.height = height;
    f.pixels = std::move(pixels);
    const std::size_t expected = static_cast<std::size_t>(std::max(0, width)) * static_cast<std::size_t>(std::max(0, height));
    if (f.pixels.size() == expected && width >= 9 && height >= 8) {
        f.dhash = computeDifferenceHash64(f.pixels.data(), width, height);
        f.edgeDensity = computeEdgeDensity(f.pixels.data(), width, height);
    }
    return f;
}

FrameComparison compareGrayFrames(const GrayFrame &a,
                                  const GrayFrame &b,
                                  const ScreenshareDetectConfig &cfg)
{
    FrameComparison res;
    res.hammingDistance = hammingDistance64(a.dhash, b.dhash);

    if (a.width <= 0 || a.height <= 0 || a.width != b.width || a.height != b.height
        || a.pixels.size() != b.pixels.size() || a.pixels.empty()) {
        return res;
    }

    const int cols = std::max(1, cfg.gridCols);
    const int rows = std::max(1, cfg.gridRows);
    const int totalBlocks = cols * rows;

    std::vector<double> blockSads;
    blockSads.reserve(static_cast<std::size_t>(totalBlocks));

    std::uint64_t globalSum = 0;
    int changedBlocks = 0;

    for (int r = 0; r < rows; ++r) {
        const int y0 = (r * a.height) / rows;
        const int y1 = std::max(y0 + 1, ((r + 1) * a.height) / rows);
        for (int c = 0; c < cols; ++c) {
            const int x0 = (c * a.width) / cols;
            const int x1 = std::max(x0 + 1, ((c + 1) * a.width) / cols);
            std::uint64_t blockSum = 0;
            std::uint64_t count = 0;
            for (int y = y0; y < y1; ++y) {
                const std::size_t off = static_cast<std::size_t>(y) * static_cast<std::size_t>(a.width);
                for (int x = x0; x < x1; ++x) {
                    const int d = std::abs(static_cast<int>(a.pixels[off + static_cast<std::size_t>(x)])
                                           - static_cast<int>(b.pixels[off + static_cast<std::size_t>(x)]));
                    blockSum += static_cast<std::uint64_t>(d);
                    ++count;
                }
            }
            globalSum += blockSum;
            const double sad = count > 0 ? (static_cast<double>(blockSum) / static_cast<double>(count)) : 0.0;
            blockSads.push_back(sad);
            if (sad >= cfg.blockSadThreshold) {
                ++changedBlocks;
            }
        }
    }

    res.globalSad = static_cast<double>(globalSum) / static_cast<double>(a.pixels.size());
    res.changedBlockRatio = static_cast<double>(changedBlocks) / static_cast<double>(totalBlocks);

    if (!blockSads.empty()) {
        std::sort(blockSads.begin(), blockSads.end());
        // 75th-percentile block SAD ignores localized webcam PiP / mouse cursor / clock motion (<= 25% of screen).
        const std::size_t p75Idx = std::min(blockSads.size() - 1, (blockSads.size() * 3) / 4);
        res.p75BlockSad = blockSads[p75Idx];
    }

    return res;
}

QVector<DetectedSlideCandidate> detectSlidesFromGrayFrames(const QVector<GrayFrame> &frames,
                                                           double totalDurationSec,
                                                           const ScreenshareDetectConfig &cfg)
{
    if (frames.isEmpty()) {
        return {};
    }

    const double effectiveDuration = std::max(totalDurationSec, frames.constLast().timeSec);

    auto isSignificantChange = [&](const FrameComparison &cmp) -> bool {
        if (cmp.changedBlockRatio >= cfg.changedBlockRatioThreshold) {
            return true;
        }
        // Structural layout shift caught by dHash + moderate block spread (e.g., low-contrast theme change)
        if (cmp.hammingDistance >= 14 && cmp.changedBlockRatio >= cfg.changedBlockRatioThreshold * 0.7) {
            return true;
        }
        return false;
    };

    QVector<DetectedSlideCandidate> rawSlides;

    int anchorIdx = 0;
    int lastStableIdx = 0;
    double segStartSec = frames.at(0).timeSec;

    bool inTransition = false;
    double transitionStartSec = 0.0;
    int pendingStartIdx = -1;

    auto emitSegment = [&](int repIdx, double startSec, double endSec) {
        if (repIdx < 0 || repIdx >= frames.size()) {
            return;
        }
        const GrayFrame &rep = frames.at(repIdx);
        DetectedSlideCandidate cand;
        cand.slide.startSec = std::clamp(startSec, 0.0, effectiveDuration);
        cand.slide.endSec = std::clamp(std::max(endSec, startSec), 0.0, effectiveDuration);
        cand.slide.captureSec = std::clamp(rep.timeSec, cand.slide.startSec, effectiveDuration);
        cand.slide.sourceKind = DeckSourceKind::ScreenshareAuto;
        cand.slide.isScreenshare = true;
        cand.slide.isWhiteboard = false;
        cand.dhash = rep.dhash;
        cand.edgeDensity = rep.edgeDensity;
        cand.representativeFrame = rep;
        rawSlides.push_back(std::move(cand));
    };

    for (int i = 1; i < frames.size(); ++i) {
        const FrameComparison stepCmp = compareGrayFrames(frames.at(i - 1), frames.at(i), cfg);
        const bool isStableNow = (stepCmp.p75BlockSad <= cfg.motionStableP75Threshold);

        const FrameComparison anchorCmp = compareGrayFrames(frames.at(anchorIdx), frames.at(i), cfg);
        const bool differsFromAnchor = isSignificantChange(anchorCmp);

        if (!inTransition) {
            if (differsFromAnchor) {
                inTransition = true;
                transitionStartSec = frames.at(i).timeSec;
                pendingStartIdx = i;
            } else if (isStableNow) {
                // Still on the same slide (including incremental handwriting/cursor/PiP):
                // advance lastStableIdx so we capture the slide with completed annotations!
                lastStableIdx = i;
            }
        } else {
            if (!differsFromAnchor) {
                // Returned to original slide (e.g., brief Alt-Tab or notification popup): cancel transition!
                inTransition = false;
                pendingStartIdx = -1;
                if (isStableNow) {
                    lastStableIdx = i;
                }
            } else if (isStableNow) {
                // Check if the new slide has settled for long enough (or at least 1 stable step after change).
                const double settledDur = frames.at(i).timeSec - frames.at(pendingStartIdx).timeSec;
                const double prevSegDur = transitionStartSec - segStartSec;
                if (settledDur >= std::min(1.0, cfg.minSlideDurationSec * 0.5)) {
                    // Emit previous slide if it lasted at least minSlideDurationSec (or if it's the very first slide).
                    if (rawSlides.isEmpty() || prevSegDur >= cfg.minSlideDurationSec) {
                        emitSegment(lastStableIdx, segStartSec, transitionStartSec);
                    }
                    anchorIdx = i;
                    lastStableIdx = i;
                    segStartSec = transitionStartSec;
                    inTransition = false;
                    pendingStartIdx = -1;
                }
            } else {
                // Still mid-scroll or mid-animation; reset pendingStartIdx to track when motion stops.
                pendingStartIdx = i;
            }
        }
    }

    // Handle final segment (including a transition that settled right at the end of the recording).
    if (inTransition && pendingStartIdx >= 0 && pendingStartIdx < frames.size()) {
        const double prevSegDur = transitionStartSec - segStartSec;
        if (rawSlides.isEmpty() || prevSegDur >= cfg.minSlideDurationSec) {
            emitSegment(lastStableIdx, segStartSec, transitionStartSec);
        }
        const int tailIdx = static_cast<int>(frames.size()) - 1;
        const double tailDur = effectiveDuration - transitionStartSec;
        if (tailDur >= cfg.minSlideDurationSec * 0.5 || rawSlides.isEmpty()) {
            emitSegment(tailIdx, transitionStartSec, effectiveDuration);
        }
    } else {
        const double finalDur = effectiveDuration - segStartSec;
        if (rawSlides.isEmpty() || finalDur >= cfg.minSlideDurationSec * 0.5) {
            emitSegment(lastStableIdx, segStartSec, effectiveDuration);
        }
    }

    auto findSmallVerticalScrollShift = [&](const GrayFrame &prev, const GrayFrame &curr) -> std::optional<int> {
        if (!cfg.mergeSmallScrolls || prev.width <= 0 || prev.height <= 0
            || prev.width != curr.width || prev.height != curr.height
            || prev.pixels.size() != curr.pixels.size()) {
            return std::nullopt;
        }
        const int w = prev.width;
        const int h = prev.height;
        // Allow up to 50% vertical shift while requiring at least 45% overlapping rows to match cleanly.
        const int maxShift = std::clamp(cfg.maxSmallScrollShiftPx, 1, std::max(1, (h * 50) / 100));
        const int x0 = (w * 10) / 100;
        const int x1 = (w * 90) / 100;
        const int zY0 = (h * 10) / 100;
        const int zY1 = (h * 90) / 100;
        if (x1 <= x0 || zY1 <= zY0) {
            return std::nullopt;
        }

        const double zeroDenom = static_cast<double>((x1 - x0) * (zY1 - zY0));
        double zeroShiftSad = 0.0;
        for (int y = zY0; y < zY1; ++y) {
            const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
            for (int x = x0; x < x1; ++x) {
                zeroShiftSad += std::abs(static_cast<int>(prev.pixels[rowOff + static_cast<std::size_t>(x)])
                                         - static_cast<int>(curr.pixels[rowOff + static_cast<std::size_t>(x)]));
            }
        }
        zeroShiftSad /= zeroDenom;
        if (zeroShiftSad <= cfg.smallScrollMatchSadThreshold * 0.75) {
            return 0;
        }

        double bestShiftSad = 255.0;
        int bestDy = 0;
        for (int dy = -maxShift; dy <= maxShift; ++dy) {
            if (dy == 0) {
                continue;
            }
            const int overlapRows = h - std::abs(dy);
            if (overlapRows < std::max(8, (h * 45) / 100)) {
                continue;
            }
            const int prevStart = (dy > 0) ? 0 : -dy;
            const int currStart = (dy > 0) ? dy : 0;
            double sad = 0.0;
            for (int r = 0; r < overlapRows; ++r) {
                const std::size_t rowPrev = static_cast<std::size_t>(prevStart + r) * static_cast<std::size_t>(w);
                const std::size_t rowCurr = static_cast<std::size_t>(currStart + r) * static_cast<std::size_t>(w);
                for (int x = x0; x < x1; ++x) {
                    sad += std::abs(static_cast<int>(prev.pixels[rowPrev + static_cast<std::size_t>(x)])
                                    - static_cast<int>(curr.pixels[rowCurr + static_cast<std::size_t>(x)]));
                }
            }
            sad /= static_cast<double>(overlapRows * (x1 - x0));
            if (sad < bestShiftSad) {
                bestShiftSad = sad;
                bestDy = dy;
            }
        }

        // Only merge when the shifted alignment is genuinely much tighter than zero-shift AND very clean.
        if (bestShiftSad <= cfg.smallScrollMatchSadThreshold && bestShiftSad < zeroShiftSad * 0.62) {
            return bestDy;
        }
        return std::nullopt;
    };

    // Stage 3: Global perceptual deduplication + anchor-preserving vertical PDF scroll merging.
    // Keeping the anchor capture pinned during pure scrolls prevents adjacent exported pages from
    // sitting only one wheel-notch apart while still upgrading captureSec when new ink is drawn.
    QVector<DetectedSlideCandidate> finalSlides;
    QVector<GrayFrame> anchorFrames;
    finalSlides.reserve(rawSlides.size());
    anchorFrames.reserve(rawSlides.size());

    for (const DetectedSlideCandidate &cand : rawSlides) {
        if (!finalSlides.isEmpty()) {
            const std::optional<int> shiftDy = findSmallVerticalScrollShift(anchorFrames.back(), cand.representativeFrame);
            if (shiftDy.has_value()) {
                DetectedSlideCandidate &prev = finalSlides.back();
                prev.slide.endSec = std::max(prev.slide.endSec, cand.slide.endSec);
                if (std::abs(*shiftDy) <= 3 || cand.edgeDensity > prev.edgeDensity * 1.06) {
                    prev.slide.captureSec = cand.slide.captureSec;
                    prev.dhash = cand.dhash;
                    prev.edgeDensity = cand.edgeDensity;
                    prev.representativeFrame = cand.representativeFrame;
                }
                continue;
            }
        }

        if (!cfg.deduplicateRevisits) {
            finalSlides.push_back(cand);
            anchorFrames.push_back(cand.representativeFrame);
            continue;
        }

        int dupIndex = -1;
        for (int k = 0; k < finalSlides.size(); ++k) {
            const FrameComparison cmp = compareGrayFrames(finalSlides.at(k).representativeFrame,
                                                          cand.representativeFrame,
                                                          cfg);
            const bool layoutMatch = (cmp.hammingDistance <= cfg.dedupHammingThreshold
                                      && cmp.changedBlockRatio < cfg.changedBlockRatioThreshold);
            const bool strongBlockMatch = (cmp.changedBlockRatio < cfg.changedBlockRatioThreshold * 0.90
                                           && cmp.hammingDistance <= std::max(12, cfg.dedupHammingThreshold * 3));
            const bool scrollRevisit = findSmallVerticalScrollShift(anchorFrames.at(k), cand.representativeFrame).has_value();
            if (layoutMatch || strongBlockMatch || scrollRevisit) {
                dupIndex = k;
                break;
            }
        }

        if (dupIndex < 0) {
            finalSlides.push_back(cand);
            anchorFrames.push_back(cand.representativeFrame);
        } else if (cand.edgeDensity > finalSlides.at(dupIndex).edgeDensity * 1.08) {
            // Professor revisited this slide and wrote noticeably more annotations: upgrade the kept capture
            // together with its [startSec, endSec] span so startSec <= captureSec <= endSec stays consistent
            // and chronological PDF/Markdown ordering stays strictly monotonic.
            finalSlides[dupIndex].slide.startSec = cand.slide.startSec;
            finalSlides[dupIndex].slide.endSec = cand.slide.endSec;
            finalSlides[dupIndex].slide.captureSec = cand.slide.captureSec;
            finalSlides[dupIndex].dhash = cand.dhash;
            finalSlides[dupIndex].edgeDensity = cand.edgeDensity;
            finalSlides[dupIndex].representativeFrame = cand.representativeFrame;
        }
    }

    // Keep final slides strictly chronological by capture timestamp before assigning sequential titles.
    std::stable_sort(finalSlides.begin(), finalSlides.end(), [](const DetectedSlideCandidate &a, const DetectedSlideCandidate &b) {
        return a.slide.captureSec < b.slide.captureSec;
    });

    // Assign clean sequential titles
    for (int i = 0; i < finalSlides.size(); ++i) {
        finalSlides[i].slide.title = QCoreApplication::translate("ScreenshareSlideDetector", "Detected Slide %1")
                                         .arg(i + 1);
    }

    return finalSlides;
}

QVector<DeckSlide> detectScreenshareSlidesViaFfmpeg(
    const QString &ffmpegExe,
    const QVector<MediaSegment> &videoSegments,
    double totalDurationSec,
    const ScreenshareDetectConfig &cfg,
    const std::shared_ptr<std::atomic<bool>> &cancelToken,
    const std::function<void(double, const QString &)> &progressCb,
    bool &cancelledOut,
    QString &errorOut)
{
    cancelledOut = false;
    errorOut.clear();

    if (ffmpegExe.isEmpty()) {
        errorOut = QCoreApplication::translate("ScreenshareSlideDetector",
                                               "FFmpeg is required for automatic screen-share slide detection.");
        return {};
    }
    if (videoSegments.isEmpty()) {
        errorOut = QCoreApplication::translate("ScreenshareSlideDetector",
                                               "No screen-share video segments found in this session.");
        return {};
    }

    const auto isCancelled = [&cancelToken]() -> bool {
        return cancelToken && cancelToken->load(std::memory_order_relaxed);
    };

    const int thumbW = std::max(32, cfg.thumbWidth);
    const int thumbH = std::max(18, cfg.thumbHeight);
    const double fps = std::clamp(cfg.sampleFps, 0.2, 4.0);
    const std::size_t frameBytes = static_cast<std::size_t>(thumbW) * static_cast<std::size_t>(thumbH);

    // Sort segments chronologically by recordingOffsetSec
    QVector<MediaSegment> sortedSegs = videoSegments;
    std::stable_sort(sortedSegs.begin(), sortedSegs.end(), [](const MediaSegment &a, const MediaSegment &b) {
        return a.recordingOffsetSec < b.recordingOffsetSec;
    });

    QVector<GrayFrame> allFrames;
    const int segCount = static_cast<int>(sortedSegs.size());

    for (int sIdx = 0; sIdx < segCount; ++sIdx) {
        if (isCancelled()) {
            cancelledOut = true;
            return {};
        }

        const MediaSegment &seg = sortedSegs.at(sIdx);
        if (seg.filePath.isEmpty() || !QFileInfo::exists(seg.filePath)) {
            continue;
        }

        if (progressCb) {
            const double baseProg = static_cast<double>(sIdx) / std::max(1, segCount);
            progressCb(baseProg * 0.85,
                       QCoreApplication::translate("ScreenshareSlideDetector",
                                                   "Analyzing screen share (segment %1 of %2)...")
                           .arg(sIdx + 1)
                           .arg(segCount));
        }

        ScopedScanProcess scoped;
        QProcess &proc = scoped.process();
        const QRectF crop = normalizeCropRect(cfg.cropRect);
        QString vf = QStringLiteral("fps=%1").arg(QString::number(fps, 'f', 2));
        if (hasActiveCropRect(crop)) {
            vf += QStringLiteral(",crop=iw*%1:ih*%2:iw*%3:ih*%4")
                      .arg(QString::number(crop.width(), 'f', 5))
                      .arg(QString::number(crop.height(), 'f', 5))
                      .arg(QString::number(crop.x(), 'f', 5))
                      .arg(QString::number(crop.y(), 'f', 5));
        }
        vf += QStringLiteral(",scale=%1:%2:flags=fast_bilinear,format=gray")
                  .arg(thumbW)
                  .arg(thumbH);
        const QStringList args = {
            QStringLiteral("-hide_banner"),
            QStringLiteral("-loglevel"), QStringLiteral("error"),
            QStringLiteral("-i"), seg.filePath,
            QStringLiteral("-an"),
            QStringLiteral("-vf"), vf,
            QStringLiteral("-f"), QStringLiteral("rawvideo"),
            QStringLiteral("-pix_fmt"), QStringLiteral("gray"),
            QStringLiteral("pipe:1")
        };

        proc.start(ffmpegExe, args);
        if (!proc.waitForStarted(8000)) {
            errorOut = QCoreApplication::translate("ScreenshareSlideDetector",
                                                   "Failed to start FFmpeg for slide scanning: %1")
                           .arg(proc.errorString());
            return {};
        }

        QByteArray buffer;
        QByteArray errBytes;
        int localFrameIdx = 0;
        const double segStart = std::max(0.0, seg.recordingOffsetSec);
        const double estSegFrames = std::max(1.0, seg.durationSec * fps);

        auto consumeFrames = [&]() {
            while (static_cast<std::size_t>(buffer.size()) >= frameBytes) {
                std::vector<std::uint8_t> pix(frameBytes);
                std::memcpy(pix.data(), buffer.constData(), frameBytes);
                buffer.remove(0, static_cast<qsizetype>(frameBytes));

                const double frameTime = segStart + (static_cast<double>(localFrameIdx) / fps);
                allFrames.push_back(buildGrayFrame(frameTime, thumbW, thumbH, std::move(pix)));
                ++localFrameIdx;
            }
        };

        while (proc.state() != QProcess::NotRunning) {
            if (isCancelled()) {
                cancelledOut = true;
                scoped.terminateNow();
                return {};
            }
            proc.waitForReadyRead(100);
            buffer.append(proc.readAllStandardOutput());
            errBytes.append(proc.readAllStandardError());
            consumeFrames();

            if (progressCb && seg.durationSec > 0.0) {
                const double segFrac = std::clamp(static_cast<double>(localFrameIdx) / estSegFrames, 0.0, 1.0);
                const double overall = (static_cast<double>(sIdx) + segFrac) / std::max(1, segCount);
                progressCb(overall * 0.85,
                           QCoreApplication::translate("ScreenshareSlideDetector",
                                                       "Scanning frames (%1 analyzed)...")
                               .arg(allFrames.size()));
            }
        }

        proc.waitForFinished(3000);
        buffer.append(proc.readAllStandardOutput());
        errBytes.append(proc.readAllStandardError());
        consumeFrames();

        if (cancelledOut) {
            return {};
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            const QString errStr = QString::fromUtf8(errBytes).trimmed();
            if (allFrames.isEmpty()) {
                errorOut = errStr.isEmpty()
                               ? QCoreApplication::translate("ScreenshareSlideDetector",
                                                             "FFmpeg slide scan exited with code %1.")
                                     .arg(proc.exitCode())
                               : QCoreApplication::translate("ScreenshareSlideDetector",
                                                             "FFmpeg slide scan error: %1")
                                     .arg(errStr.right(240));
                return {};
            }
        }
    }

    if (isCancelled()) {
        cancelledOut = true;
        return {};
    }

    if (allFrames.isEmpty()) {
        errorOut = QCoreApplication::translate("ScreenshareSlideDetector",
                                               "Could not decode any video frames from the screen-share recording.");
        return {};
    }

    if (progressCb) {
        progressCb(0.90,
                   QCoreApplication::translate("ScreenshareSlideDetector",
                                               "Detecting slide transitions and removing duplicates..."));
    }

    const QVector<DetectedSlideCandidate> candidates = detectSlidesFromGrayFrames(allFrames, totalDurationSec, cfg);
    QVector<DeckSlide> slides;
    slides.reserve(candidates.size());
    for (const DetectedSlideCandidate &c : candidates) {
        slides.push_back(c.slide);
    }

    if (progressCb) {
        progressCb(1.0,
                   QCoreApplication::translate("ScreenshareSlideDetector",
                                               "Detected %1 slides.").arg(slides.size()));
    }

    return slides;
}

} // namespace LibreConnect
