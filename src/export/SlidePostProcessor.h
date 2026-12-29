#pragma once

#include <QImage>
#include <QString>
#include <QVector>

#include <optional>

namespace LibreConnect {

enum class SlideEnhancementMode {
    Original = 0,
    CrispDocument = 1,
    PrintBw = 2
};

struct SlidePostProcessOptions {
    SlideEnhancementMode enhancementMode = SlideEnhancementMode::Original;
    bool stitchScrollingPages = false;
    bool filterNonContentFrames = true;
};

struct StitchedSlidePage {
    QImage image;
    QString title;
    double startSec = 0.0;
    double endSec = 0.0;
    int mergedSourceCount = 1;
};

struct SlidePostProcessInput {
    QImage image;
    QString title;
    double startSec = 0.0;
    double endSec = 0.0;
    bool isScreenshare = true;
};

[[nodiscard]] SlideEnhancementMode parseSlideEnhancementMode(const QString &modeStr);
[[nodiscard]] QString slideEnhancementModeToString(SlideEnhancementMode mode);

// Detects blank solid screens and uniform gray system overlays (e.g. "Your screen is being shared / Stop Sharing").
[[nodiscard]] bool isLikelyNonContentFrame(const QImage &image);

// Enhances document legibility using illumination-normalized morphological background estimation,
// color-preserving ink deepening, and thresholded unsharp masking. Safe on dark-mode slides.
[[nodiscard]] QImage enhanceSlideImage(const QImage &input, SlideEnhancementMode mode);

// Finds the exact vertical overlap (in pixels) between the bottom of topImg and top of bottomImg
// using coarse-to-fine interior edge Zero-Mean Normalized Cross-Correlation (ZNCC).
[[nodiscard]] std::optional<int> findVerticalOverlapPx(const QImage &topImg,
                                                       const QImage &bottomImg,
                                                       double *outZncc = nullptr);

// Stitches consecutive overlapping screenshare scroll frames bidirectionally (downward, upward,
// and contained revisits) with ink-preserving seam blending, suppresses non-adjacent vertically
// shifted duplicates, and re-paginates tall strips on whitespace / PDF page-gap boundaries.
[[nodiscard]] QVector<StitchedSlidePage> postProcessSlideDeck(const QVector<SlidePostProcessInput> &inputs,
                                                              const SlidePostProcessOptions &options);

} // namespace LibreConnect
