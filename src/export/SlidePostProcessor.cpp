#include "SlidePostProcessor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace LibreConnect {

namespace {

inline int pixelLuma(QRgb px) noexcept
{
    return (qRed(px) * 77 + qGreen(px) * 150 + qBlue(px) * 29) >> 8;
}

inline int pixelChroma(QRgb px) noexcept
{
    const int r = qRed(px);
    const int g = qGreen(px);
    const int b = qBlue(px);
    return std::max({r, g, b}) - std::min({r, g, b});
}

inline int clampByte(int v) noexcept
{
    return std::clamp(v, 0, 255);
}

inline int clampByteFloat(float v) noexcept
{
    return std::clamp(static_cast<int>(std::lround(v)), 0, 255);
}

// Separable 1D max/min filter used for fast morphological closing on the coarse background grid.
std::vector<float> morphFilter1D(const std::vector<float> &src, int w, int h, int radius, bool horizontal, bool isMax)
{
    std::vector<float> dst(src.size(), 0.0f);
    if (horizontal) {
        for (int y = 0; y < h; ++y) {
            const int row = y * w;
            for (int x = 0; x < w; ++x) {
                const int x0 = std::max(0, x - radius);
                const int x1 = std::min(w - 1, x + radius);
                float best = src[static_cast<std::size_t>(row + x0)];
                for (int k = x0 + 1; k <= x1; ++k) {
                    const float val = src[static_cast<std::size_t>(row + k)];
                    best = isMax ? std::max(best, val) : std::min(best, val);
                }
                dst[static_cast<std::size_t>(row + x)] = best;
            }
        }
    } else {
        for (int y = 0; y < h; ++y) {
            const int y0 = std::max(0, y - radius);
            const int y1 = std::min(h - 1, y + radius);
            for (int x = 0; x < w; ++x) {
                float best = src[static_cast<std::size_t>(y0 * w + x)];
                for (int k = y0 + 1; k <= y1; ++k) {
                    const float val = src[static_cast<std::size_t>(k * w + x)];
                    best = isMax ? std::max(best, val) : std::min(best, val);
                }
                dst[static_cast<std::size_t>(y * w + x)] = best;
            }
        }
    }
    return dst;
}

std::vector<float> boxBlur1D(const std::vector<float> &src, int w, int h, int radius, bool horizontal)
{
    std::vector<float> dst(src.size(), 0.0f);
    if (horizontal) {
        for (int y = 0; y < h; ++y) {
            const int row = y * w;
            for (int x = 0; x < w; ++x) {
                const int x0 = std::max(0, x - radius);
                const int x1 = std::min(w - 1, x + radius);
                float sum = 0.0f;
                for (int k = x0; k <= x1; ++k) {
                    sum += src[static_cast<std::size_t>(row + k)];
                }
                dst[static_cast<std::size_t>(row + x)] = sum / static_cast<float>(x1 - x0 + 1);
            }
        }
    } else {
        for (int y = 0; y < h; ++y) {
            const int y0 = std::max(0, y - radius);
            const int y1 = std::min(h - 1, y + radius);
            const float invCount = 1.0f / static_cast<float>(y1 - y0 + 1);
            for (int x = 0; x < w; ++x) {
                float sum = 0.0f;
                for (int k = y0; k <= y1; ++k) {
                    sum += src[static_cast<std::size_t>(k * w + x)];
                }
                dst[static_cast<std::size_t>(y * w + x)] = sum * invCount;
            }
        }
    }
    return dst;
}

struct CoarseBackground {
    int width = 0;
    int height = 0;
    std::vector<float> luma;

    float sampleBilinear(int fullX, int fullY, int fullW, int fullH) const noexcept
    {
        if (width <= 0 || height <= 0 || luma.empty()) {
            return 255.0f;
        }
        const float gx = (fullW > 1)
                             ? (static_cast<float>(fullX) * static_cast<float>(width - 1)) / static_cast<float>(fullW - 1)
                             : 0.0f;
        const float gy = (fullH > 1)
                             ? (static_cast<float>(fullY) * static_cast<float>(height - 1)) / static_cast<float>(fullH - 1)
                             : 0.0f;
        const int x0 = std::clamp(static_cast<int>(gx), 0, width - 1);
        const int y0 = std::clamp(static_cast<int>(gy), 0, height - 1);
        const int x1 = std::min(x0 + 1, width - 1);
        const int y1 = std::min(y0 + 1, height - 1);
        const float fx = gx - static_cast<float>(x0);
        const float fy = gy - static_cast<float>(y0);

        const float v00 = luma[static_cast<std::size_t>(y0 * width + x0)];
        const float v10 = luma[static_cast<std::size_t>(y0 * width + x1)];
        const float v01 = luma[static_cast<std::size_t>(y1 * width + x0)];
        const float v11 = luma[static_cast<std::size_t>(y1 * width + x1)];

        const float top = v00 + (v10 - v00) * fx;
        const float bot = v01 + (v11 - v01) * fx;
        return top + (bot - top) * fy;
    }
};

CoarseBackground estimatePaperBackground(const QImage &rgb)
{
    const int fullW = rgb.width();
    const int fullH = rgb.height();
    const int cw = std::clamp(fullW / 8, 48, 180);
    const int ch = std::clamp((fullH * cw) / std::max(1, fullW), 32, 180);

    const QImage small = rgb.scaled(cw, ch, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_Grayscale8);
    std::vector<float> grid(static_cast<std::size_t>(cw * ch), 255.0f);
    for (int y = 0; y < ch; ++y) {
        const uchar *line = small.constScanLine(y);
        const std::size_t rowOff = static_cast<std::size_t>(y * cw);
        for (int x = 0; x < cw; ++x) {
            grid[rowOff + static_cast<std::size_t>(x)] = static_cast<float>(line[x]);
        }
    }

    // Morphological closing (dilation then erosion) bridges ink strokes to follow the slowly varying paper surface.
    const int morphR = std::clamp(cw / 32, 2, 5);
    grid = morphFilter1D(grid, cw, ch, morphR, true, true);
    grid = morphFilter1D(grid, cw, ch, morphR, false, true);
    grid = morphFilter1D(grid, cw, ch, morphR, true, false);
    grid = morphFilter1D(grid, cw, ch, morphR, false, false);

    // Smooth the estimated illumination surface to eliminate blockiness around dense diagrams.
    grid = boxBlur1D(grid, cw, ch, 2, true);
    grid = boxBlur1D(grid, cw, ch, 2, false);

    return CoarseBackground{cw, ch, std::move(grid)};
}

// Applies a luminance-only 3x3 Gaussian thresholded unsharp mask so strokes sharpen without amplifying flat noise.
QImage applyThresholdedUnsharpMask(const QImage &srcRgb, float amount, int threshold)
{
    const int w = srcRgb.width();
    const int h = srcRgb.height();
    if (w < 3 || h < 3 || amount <= 0.001f) {
        return srcRgb;
    }

    std::vector<std::uint8_t> luma(static_cast<std::size_t>(w * h));
    for (int y = 0; y < h; ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(srcRgb.constScanLine(y));
        const std::size_t off = static_cast<std::size_t>(y * w);
        for (int x = 0; x < w; ++x) {
            luma[off + static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(pixelLuma(row[x]));
        }
    }

    QImage out = srcRgb.copy();
    for (int y = 1; y < h - 1; ++y) {
        const auto *inRow = reinterpret_cast<const QRgb *>(srcRgb.constScanLine(y));
        auto *outRow = reinterpret_cast<QRgb *>(out.scanLine(y));
        const std::size_t rPrev = static_cast<std::size_t>((y - 1) * w);
        const std::size_t rCurr = static_cast<std::size_t>(y * w);
        const std::size_t rNext = static_cast<std::size_t>((y + 1) * w);
        for (int x = 1; x < w - 1; ++x) {
            const std::size_t ux = static_cast<std::size_t>(x);
            const int blur = (static_cast<int>(luma[rPrev + ux - 1])
                              + 2 * static_cast<int>(luma[rPrev + ux])
                              + static_cast<int>(luma[rPrev + ux + 1])
                              + 2 * static_cast<int>(luma[rCurr + ux - 1])
                              + 4 * static_cast<int>(luma[rCurr + ux])
                              + 2 * static_cast<int>(luma[rCurr + ux + 1])
                              + static_cast<int>(luma[rNext + ux - 1])
                              + 2 * static_cast<int>(luma[rNext + ux])
                              + static_cast<int>(luma[rNext + ux + 1]) + 8) >> 4;
            const int diff = static_cast<int>(luma[rCurr + ux]) - blur;
            if (std::abs(diff) <= threshold) {
                continue;
            }
            const int excess = (diff > 0) ? (diff - threshold) : (diff + threshold);
            const int delta = static_cast<int>(std::lround(static_cast<float>(excess) * amount));
            const QRgb px = inRow[x];
            outRow[x] = qRgb(clampByte(qRed(px) + delta),
                             clampByte(qGreen(px) + delta),
                             clampByte(qBlue(px) + delta));
        }
    }
    return out;
}

struct CoarseEdgeFrame {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> gray;
    std::vector<float> edge;
};

CoarseEdgeFrame buildCoarseEdgeFrame(const QImage &img, int targetWidth)
{
    CoarseEdgeFrame out;
    if (img.isNull() || img.width() <= 0 || img.height() <= 0) {
        return out;
    }
    const int cw = std::clamp(targetWidth, 96, 320);
    const int ch = std::max(24, static_cast<int>(std::lround(static_cast<double>(img.height()) * cw / img.width())));
    const QImage small = img.scaled(cw, ch, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_Grayscale8);

    out.width = cw;
    out.height = ch;
    out.gray.resize(static_cast<std::size_t>(cw * ch));
    out.edge.assign(static_cast<std::size_t>(cw * ch), 0.0f);

    for (int y = 0; y < ch; ++y) {
        const uchar *line = small.constScanLine(y);
        std::copy(line, line + cw, out.gray.begin() + static_cast<std::ptrdiff_t>(y * cw));
    }

    for (int y = 1; y < ch - 1; ++y) {
        const std::size_t rPrev = static_cast<std::size_t>((y - 1) * cw);
        const std::size_t rCurr = static_cast<std::size_t>(y * cw);
        const std::size_t rNext = static_cast<std::size_t>((y + 1) * cw);
        for (int x = 1; x < cw - 1; ++x) {
            const std::size_t ux = static_cast<std::size_t>(x);
            const int gx = -static_cast<int>(out.gray[rPrev + ux - 1]) + static_cast<int>(out.gray[rPrev + ux + 1])
                           - 2 * static_cast<int>(out.gray[rCurr + ux - 1]) + 2 * static_cast<int>(out.gray[rCurr + ux + 1])
                           - static_cast<int>(out.gray[rNext + ux - 1]) + static_cast<int>(out.gray[rNext + ux + 1]);
            const int gy = -static_cast<int>(out.gray[rPrev + ux - 1]) - 2 * static_cast<int>(out.gray[rPrev + ux])
                           - static_cast<int>(out.gray[rPrev + ux + 1]) + static_cast<int>(out.gray[rNext + ux - 1])
                           + 2 * static_cast<int>(out.gray[rNext + ux]) + static_cast<int>(out.gray[rNext + ux + 1]);
            out.edge[rCurr + ux] = static_cast<float>(std::abs(gx) + std::abs(gy)) * 0.25f;
        }
    }
    return out;
}

struct VerticalCanvasMatch {
    int offsetY = 0;       // Position of frame's y=0 in canvas coordinates (negative = upward scroll prepend)
    int overlapPx = 0;     // Number of vertically overlapping rows
    double zncc = 0.0;
    double fineSad = 255.0;
};

[[nodiscard]] std::optional<VerticalCanvasMatch> findVerticalMatchInCanvas(
    const QImage &canvasRgb,
    const CoarseEdgeFrame &canvasEdge,
    const QImage &frameRgb,
    const CoarseEdgeFrame &frameEdge,
    double minOverlapFrac)
{
    if (canvasRgb.isNull() || frameRgb.isNull()
        || canvasRgb.width() != frameRgb.width()
        || canvasRgb.width() < 64 || canvasRgb.height() < 64 || frameRgb.height() < 64) {
        return std::nullopt;
    }
    if (canvasEdge.width <= 0 || canvasEdge.width != frameEdge.width
        || canvasEdge.height < 24 || frameEdge.height < 24) {
        return std::nullopt;
    }

    const int cw = canvasEdge.width;
    const int hc = canvasEdge.height;
    const int hf = frameEdge.height;
    const int minCoarseOv = std::max(10, static_cast<int>(std::lround(std::min(hc, hf) * minOverlapFrac)));
    if (minCoarseOv > std::min(hc, hf)) {
        return std::nullopt;
    }

    const int x0 = std::max(1, (cw * 8) / 100);
    const int x1 = std::min(cw - 1, (cw * 92) / 100);
    const int spanX = x1 - x0;
    if (spanX < 16) {
        return std::nullopt;
    }

    const int dyMin = -(hf - minCoarseOv);
    const int dyMax = hc - minCoarseOv;

    auto evalCoarseDy = [&](int dy, double &outSad) -> double {
        const int c0 = std::max(0, dy);
        const int c1 = std::min(hc, dy + hf);
        const int ov = c1 - c0;
        if (ov < minCoarseOv) {
            outSad = 255.0;
            return -1.0;
        }
        const int f0 = c0 - dy;
        const int n = ov * spanX;
        double sumC = 0.0;
        double sumF = 0.0;
        double sad = 0.0;

        for (int r = 0; r < ov; ++r) {
            const std::size_t rowC = static_cast<std::size_t>((c0 + r) * cw);
            const std::size_t rowF = static_cast<std::size_t>((f0 + r) * cw);
            for (int x = x0; x < x1; ++x) {
                const std::size_t ux = static_cast<std::size_t>(x);
                sumC += static_cast<double>(canvasEdge.edge[rowC + ux]);
                sumF += static_cast<double>(frameEdge.edge[rowF + ux]);
                sad += std::abs(static_cast<int>(canvasEdge.gray[rowC + ux])
                                - static_cast<int>(frameEdge.gray[rowF + ux]));
            }
        }
        sad /= static_cast<double>(n);
        outSad = sad;
        if (sad > 22.0) {
            return -1.0;
        }

        const double meanC = sumC / static_cast<double>(n);
        const double meanF = sumF / static_cast<double>(n);
        double num = 0.0;
        double denC = 0.0;
        double denF = 0.0;

        for (int r = 0; r < ov; ++r) {
            const std::size_t rowC = static_cast<std::size_t>((c0 + r) * cw);
            const std::size_t rowF = static_cast<std::size_t>((f0 + r) * cw);
            for (int x = x0; x < x1; ++x) {
                const std::size_t ux = static_cast<std::size_t>(x);
                const double dc = static_cast<double>(canvasEdge.edge[rowC + ux]) - meanC;
                const double df = static_cast<double>(frameEdge.edge[rowF + ux]) - meanF;
                num += dc * df;
                denC += dc * dc;
                denF += df * df;
            }
        }

        const double stdC = std::sqrt(denC / static_cast<double>(n));
        const double stdF = std::sqrt(denF / static_cast<double>(n));
        if (stdC < 4.5 || stdF < 4.5) {
            return -1.0;
        }
        return num / std::sqrt(denC * denF);
    };

    double bestZncc = -1.0;
    double bestScore = -1.0;
    int bestCoarseDy = 0;
    double bestCoarseSad = 255.0;
    bool foundCoarse = false;
    const double minCoarseDim = static_cast<double>(std::max(1, std::min(hc, hf)));

    for (int dy = dyMin; dy <= dyMax; ++dy) {
        double sad = 255.0;
        const double zncc = evalCoarseDy(dy, sad);
        if (zncc < 0.78 || sad > 20.0) {
            continue;
        }
        const int ov = std::min(hc, dy + hf) - std::max(0, dy);
        const double overlapFrac = std::clamp(static_cast<double>(ov) / minCoarseDim, 0.0, 1.0);
        // Prefer larger genuine overlaps over coincidental small-strip matches on ruled/periodic pages.
        const double score = zncc + 0.04 * overlapFrac;
        if (score > bestScore) {
            bestScore = score;
            bestZncc = zncc;
            bestCoarseDy = dy;
            bestCoarseSad = sad;
            foundCoarse = true;
        }
    }

    if (!foundCoarse || bestZncc < 0.78 || bestCoarseSad > 20.0) {
        return std::nullopt;
    }

    // Full-resolution fine pass (+/- 8 px around coarse estimate)
    const QImage canvasGray = (canvasRgb.format() == QImage::Format_Grayscale8)
                                  ? canvasRgb
                                  : canvasRgb.convertToFormat(QImage::Format_Grayscale8);
    const QImage frameGray = (frameRgb.format() == QImage::Format_Grayscale8)
                                 ? frameRgb
                                 : frameRgb.convertToFormat(QImage::Format_Grayscale8);

    const int fullW = canvasRgb.width();
    const int fullHc = canvasRgb.height();
    const int fullHf = frameRgb.height();
    const int minFullOv = std::max(12, static_cast<int>(std::lround(std::min(fullHc, fullHf) * minOverlapFrac)));

    const double scaleY = static_cast<double>(fullHf) / static_cast<double>(hf);
    const int estDy = static_cast<int>(std::lround(bestCoarseDy * scaleY));
    const int fineMin = std::max(-(fullHf - minFullOv), estDy - 8);
    const int fineMax = std::min(fullHc - minFullOv, estDy + 8);
    if (fineMax < fineMin) {
        return std::nullopt;
    }

    const int fx0 = (fullW * 8) / 100;
    const int fx1 = (fullW * 92) / 100;

    int bestFineDy = estDy;
    double bestFineSad = 1e9;
    int bestFineOv = 0;

    for (int dy = fineMin; dy <= fineMax; ++dy) {
        const int c0 = std::max(0, dy);
        const int c1 = std::min(fullHc, dy + fullHf);
        const int ov = c1 - c0;
        if (ov < minFullOv) {
            continue;
        }
        const int f0 = c0 - dy;
        double sad = 0.0;
        int samples = 0;
        const int rowStep = std::max(1, ov / 120);
        for (int r = 0; r < ov; r += rowStep) {
            const uchar *rC = canvasGray.constScanLine(c0 + r);
            const uchar *rF = frameGray.constScanLine(f0 + r);
            for (int x = fx0; x < fx1; x += 2) {
                sad += std::abs(static_cast<int>(rC[x]) - static_cast<int>(rF[x]));
                ++samples;
            }
        }
        if (samples > 0) {
            sad /= static_cast<double>(samples);
            if (sad < bestFineSad) {
                bestFineSad = sad;
                bestFineDy = dy;
                bestFineOv = ov;
            }
        }
    }

    if (bestFineOv < minFullOv || bestFineSad > 20.0) {
        return std::nullopt;
    }

    VerticalCanvasMatch match;
    match.offsetY = bestFineDy;
    match.overlapPx = bestFineOv;
    match.zncc = bestZncc;
    match.fineSad = bestFineSad;
    return match;
}

QImage mergeFrameIntoCanvasAtOffset(const QImage &canvasRgb, const QImage &frameRgb, int offsetY)
{
    const int w = canvasRgb.width();
    const int hc = canvasRgb.height();
    const int hf = frameRgb.height();

    const int newTop = std::min(0, offsetY);
    const int newBottom = std::max(hc, offsetY + hf);
    const int outH = newBottom - newTop;
    const int canvasShiftY = -newTop;
    const int frameShiftY = offsetY - newTop;

    const int ovStart = std::max(canvasShiftY, frameShiftY);
    const int ovEnd = std::min(canvasShiftY + hc, frameShiftY + hf);
    const int ov = std::max(0, ovEnd - ovStart);

    QImage stitched(w, outH, QImage::Format_RGB32);

    for (int y = 0; y < outH; ++y) {
        const bool inCanvas = (y >= canvasShiftY && y < canvasShiftY + hc);
        const bool inFrame = (y >= frameShiftY && y < frameShiftY + hf);
        auto *dst = reinterpret_cast<QRgb *>(stitched.scanLine(y));

        if (inCanvas && !inFrame) {
            const auto *src = reinterpret_cast<const QRgb *>(canvasRgb.constScanLine(y - canvasShiftY));
            std::copy(src, src + w, dst);
        } else if (!inCanvas && inFrame) {
            const auto *src = reinterpret_cast<const QRgb *>(frameRgb.constScanLine(y - frameShiftY));
            std::copy(src, src + w, dst);
        } else if (inCanvas && inFrame) {
            const auto *rowC = reinterpret_cast<const QRgb *>(canvasRgb.constScanLine(y - canvasShiftY));
            const auto *rowF = reinterpret_cast<const QRgb *>(frameRgb.constScanLine(y - frameShiftY));
            const int r = y - ovStart;
            float alpha = 0.5f;
            if (ov > 1) {
                if (offsetY > 0 && (offsetY + hf) > hc) {
                    // Downward extension: feather from canvas at top of overlap to frame at bottom.
                    alpha = static_cast<float>(r) / static_cast<float>(ov - 1);
                } else if (offsetY < 0 && (offsetY + hf) < hc) {
                    // Upward extension: feather from frame at top of overlap to canvas at bottom.
                    alpha = 1.0f - (static_cast<float>(r) / static_cast<float>(ov - 1));
                }
            }
            const float invAlpha = 1.0f - alpha;

            for (int x = 0; x < w; ++x) {
                const QRgb pxC = rowC[x];
                const QRgb pxF = rowF[x];
                const int lumaC = pixelLuma(pxC);
                const int lumaF = pixelLuma(pxF);
                const int chromaC = pixelChroma(pxC);
                const int chromaF = pixelChroma(pxF);

                // Preserve any newly drawn dark ink or colored highlight/annotation from either frame.
                if (lumaF + 16 < lumaC || chromaF > chromaC + 22) {
                    dst[x] = pxF;
                } else if (lumaC + 16 < lumaF || chromaC > chromaF + 22) {
                    dst[x] = pxC;
                } else {
                    const int rr = clampByteFloat(static_cast<float>(qRed(pxC)) * invAlpha + static_cast<float>(qRed(pxF)) * alpha);
                    const int gg = clampByteFloat(static_cast<float>(qGreen(pxC)) * invAlpha + static_cast<float>(qGreen(pxF)) * alpha);
                    const int bb = clampByteFloat(static_cast<float>(qBlue(pxC)) * invAlpha + static_cast<float>(qBlue(pxF)) * alpha);
                    dst[x] = qRgb(rr, gg, bb);
                }
            }
        }
    }

    return stitched;
}

QVector<QImage> repaginateStitchedCanvas(const QImage &canvas, int targetPageHeight)
{
    QVector<QImage> pages;
    if (canvas.isNull() || canvas.width() <= 0 || canvas.height() <= 0) {
        return pages;
    }
    const int w = canvas.width();
    const int h = canvas.height();
    const int pageH = (targetPageHeight > 40) ? targetPageHeight : h;

    if (h <= static_cast<int>(std::lround(pageH * 1.18))) {
        pages.push_back(canvas);
        return pages;
    }

    // Precompute per-row ink density and uniform gray PDF page-gap indicator on interior columns.
    const int x0 = (w * 6) / 100;
    const int x1 = std::max(x0 + 1, (w * 94) / 100);
    const int spanX = x1 - x0;
    std::vector<double> rowInk(static_cast<std::size_t>(h), 0.0);
    std::vector<bool> rowPageGap(static_cast<std::size_t>(h), false);

    for (int y = 0; y < h; ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(canvas.constScanLine(y));
        int inkCount = 0;
        double sumL = 0.0;
        double sumL2 = 0.0;
        int prevL = pixelLuma(row[x0]);
        int edgeCount = 0;

        for (int x = x0; x < x1; ++x) {
            const int l = pixelLuma(row[x]);
            sumL += static_cast<double>(l);
            sumL2 += static_cast<double>(l * l);
            const int dx = std::abs(l - prevL);
            prevL = l;
            if (dx >= 20) {
                ++edgeCount;
            }
            if (l < 205 || dx >= 24) {
                ++inkCount;
            }
        }
        const double meanL = sumL / static_cast<double>(spanX);
        const double varL = std::max(0.0, (sumL2 / static_cast<double>(spanX)) - meanL * meanL);
        const double edgeFrac = static_cast<double>(edgeCount) / static_cast<double>(spanX);
        rowInk[static_cast<std::size_t>(y)] = static_cast<double>(inkCount) / static_cast<double>(spanX);
        rowPageGap[static_cast<std::size_t>(y)] = (meanL >= 180.0 && meanL <= 244.0 && varL < 64.0 && edgeFrac < 0.015);
    }

    int curY = 0;
    while (curY < h) {
        const int remaining = h - curY;
        if (remaining <= static_cast<int>(std::lround(pageH * 1.18))) {
            pages.push_back(canvas.copy(0, curY, w, remaining));
            break;
        }

        const int idealY = curY + pageH;
        const int searchMin = std::max(curY + static_cast<int>(pageH * 0.65), idealY - static_cast<int>(pageH * 0.20));
        const int searchMax = std::min(h - static_cast<int>(pageH * 0.22), idealY + static_cast<int>(pageH * 0.14));

        int bestCut = std::clamp(idealY, searchMin, searchMax);
        double bestCost = 1e18;

        for (int y = searchMin; y <= searchMax; ++y) {
            // Evaluate a 5-row vertical neighborhood so we cut in the middle of a genuine whitespace gap.
            double localInk = 0.0;
            int cnt = 0;
            for (int dy = -2; dy <= 2; ++dy) {
                const int yy = std::clamp(y + dy, 0, h - 1);
                localInk += rowInk[static_cast<std::size_t>(yy)];
                ++cnt;
            }
            localInk /= static_cast<double>(cnt);

            const double distFrac = std::abs(y - idealY) / static_cast<double>(pageH);
            const double gapBonus = rowPageGap[static_cast<std::size_t>(y)] ? 1.8 : 0.0;
            const double pureWhiteBonus = (localInk < 0.002) ? 0.6 : 0.0;
            const double cost = localInk * 80.0 + distFrac * 0.9 - gapBonus - pureWhiteBonus;
            if (cost < bestCost) {
                bestCost = cost;
                bestCut = y;
            }
        }

        const int sliceH = std::max(1, bestCut - curY);
        pages.push_back(canvas.copy(0, curY, w, sliceH));
        curY = bestCut;
    }

    return pages;
}

} // namespace

SlideEnhancementMode parseSlideEnhancementMode(const QString &modeStr)
{
    const QString key = modeStr.trimmed().toLower();
    if (key == QStringLiteral("crisp") || key == QStringLiteral("crisp_document") || key == QStringLiteral("document")) {
        return SlideEnhancementMode::CrispDocument;
    }
    if (key == QStringLiteral("print_bw") || key == QStringLiteral("bw") || key == QStringLiteral("print")) {
        return SlideEnhancementMode::PrintBw;
    }
    return SlideEnhancementMode::Original;
}

QString slideEnhancementModeToString(SlideEnhancementMode mode)
{
    switch (mode) {
    case SlideEnhancementMode::CrispDocument:
        return QStringLiteral("crisp");
    case SlideEnhancementMode::PrintBw:
        return QStringLiteral("print_bw");
    case SlideEnhancementMode::Original:
    default:
        return QStringLiteral("original");
    }
}

bool isLikelyNonContentFrame(const QImage &image)
{
    if (image.isNull() || image.width() < 16 || image.height() < 16) {
        return true;
    }

    constexpr int W = 160;
    constexpr int H = 90;
    const QImage gray = image.scaled(W, H, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                            .convertToFormat(QImage::Format_Grayscale8);

    const int x0 = (W * 5) / 100;
    const int x1 = (W * 95) / 100;
    const int y0 = (H * 5) / 100;
    const int y1 = (H * 95) / 100;
    const int leftPaneX1 = (W * 78) / 100;

    int edgePixels = 0;
    int totalInterior = 0;
    int leftEdgePixels = 0;
    std::array<int, 32> leftHist{};
    int leftTotal = 0;

    for (int y = y0; y < y1 - 1; ++y) {
        const uchar *row = gray.constScanLine(y);
        const uchar *nextRow = gray.constScanLine(y + 1);
        for (int x = x0; x < x1 - 1; ++x) {
            const int v = static_cast<int>(row[x]);
            const int grad = std::abs(static_cast<int>(row[x + 1]) - v)
                             + std::abs(static_cast<int>(nextRow[x]) - v);
            const bool isEdge = (grad >= 26);
            if (isEdge) {
                ++edgePixels;
            }
            ++totalInterior;
            if (x < leftPaneX1) {
                if (isEdge) {
                    ++leftEdgePixels;
                }
                ++leftHist[static_cast<std::size_t>(v >> 3)];
                ++leftTotal;
            }
        }
    }

    if (totalInterior <= 0 || leftTotal <= 0) {
        return true;
    }

    const double edgeRatio = static_cast<double>(edgePixels) / static_cast<double>(totalInterior);
    const double leftEdgeRatio = static_cast<double>(leftEdgePixels) / static_cast<double>(leftTotal);
    // 1) Virtually blank solid-color screen (all white, all black, or blank canvas)
    if (edgeRatio < 0.008) {
        return true;
    }

    // 2) Uniform mid-gray system overlay on the main left canvas (e.g. Adobe Connect
    //    "Your screen is being shared / Stop Sharing", even with an active right Attendees/Chat sidebar).
    int modeBin = 0;
    for (int b = 1; b < 32; ++b) {
        if (leftHist[static_cast<std::size_t>(b)] > leftHist[static_cast<std::size_t>(modeBin)]) {
            modeBin = b;
        }
    }
    const int modeCenter = modeBin * 8 + 4;
    int modeNeighborhood = leftHist[static_cast<std::size_t>(modeBin)];
    if (modeBin > 0) {
        modeNeighborhood += leftHist[static_cast<std::size_t>(modeBin - 1)];
    }
    if (modeBin < 31) {
        modeNeighborhood += leftHist[static_cast<std::size_t>(modeBin + 1)];
    }
    const double flatGrayRatio = static_cast<double>(modeNeighborhood) / static_cast<double>(leftTotal);

    return (modeCenter >= 95 && modeCenter <= 195 && flatGrayRatio >= 0.65 && leftEdgeRatio < 0.045);
}

QImage enhanceSlideImage(const QImage &input, SlideEnhancementMode mode)
{
    if (input.isNull() || mode == SlideEnhancementMode::Original) {
        return input;
    }

    const QImage rgb = (input.format() == QImage::Format_RGB32)
                           ? input
                           : input.convertToFormat(QImage::Format_RGB32);
    const int w = rgb.width();
    const int h = rgb.height();
    if (w < 8 || h < 8) {
        return rgb;
    }

    // Estimate 75th-percentile luminance to protect dark-mode slides (code/terminal/blackboard).
    std::array<int, 256> lumaHist{};
    int sampleCount = 0;
    const int stepY = std::max(1, h / 64);
    const int stepX = std::max(1, w / 64);
    for (int y = 0; y < h; y += stepY) {
        const auto *row = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < w; x += stepX) {
            ++lumaHist[static_cast<std::size_t>(pixelLuma(row[x]))];
            ++sampleCount;
        }
    }
    int p75Luma = 255;
    const int target75 = (sampleCount * 75) / 100;
    int acc = 0;
    for (int i = 0; i < 256; ++i) {
        acc += lumaHist[static_cast<std::size_t>(i)];
        if (acc >= target75) {
            p75Luma = i;
            break;
        }
    }

    if (mode == SlideEnhancementMode::CrispDocument) {
        // Dark-mode slides or photos: skip paper whitening and apply only gentle sharpening.
        if (p75Luma < 165) {
            return applyThresholdedUnsharpMask(rgb, 0.25f, 10);
        }

        const CoarseBackground bg = estimatePaperBackground(rgb);
        QImage out(w, h, QImage::Format_RGB32);

        for (int y = 0; y < h; ++y) {
            const auto *inRow = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
            auto *outRow = reinterpret_cast<QRgb *>(out.scanLine(y));
            for (int x = 0; x < w; ++x) {
                const QRgb px = inRow[x];
                const int r = qRed(px);
                const int g = qGreen(px);
                const int b = qBlue(px);
                const int chroma = std::max({r, g, b}) - std::min({r, g, b});

                const float localBg = std::max(bg.sampleBilinear(x, y, w, h), 145.0f);
                const float rawGain = std::clamp(254.0f / localBg, 1.0f, 1.50f);

                // Keep saturated colored marks (blue/red pen, yellow highlighter) vivid while whitening neutral paper.
                const float colorProtect = std::clamp((static_cast<float>(chroma) - 22.0f) / 26.0f, 0.0f, 1.0f);
                const float gain = 1.0f + (rawGain - 1.0f) * (1.0f - 0.85f * colorProtect);

                float fr = std::clamp(static_cast<float>(r) * gain, 0.0f, 255.0f);
                float fg = std::clamp(static_cast<float>(g) * gain, 0.0f, 255.0f);
                float fb = std::clamp(static_cast<float>(b) * gain, 0.0f, 255.0f);

                const float neutralWeight = 1.0f - colorProtect;
                if (neutralWeight > 0.01f) {
                    const float luma = 0.299f * fr + 0.587f * fg + 0.114f * fb;
                    if (luma >= 232.0f) {
                        // Snap faint near-white compression mosquito noise cleanly to pure white.
                        const float t = std::clamp((luma - 232.0f) / 20.0f, 0.0f, 1.0f) * neutralWeight;
                        fr = fr + (255.0f - fr) * t;
                        fg = fg + (255.0f - fg) * t;
                        fb = fb + (255.0f - fb) * t;
                    } else if (luma < 155.0f) {
                        // Gently deepen dark ink strokes without crushing mid-tone diagrams.
                        const float inkScale = 0.84f + 0.16f * (luma / 155.0f);
                        const float scale = 1.0f - (1.0f - inkScale) * neutralWeight;
                        fr *= scale;
                        fg *= scale;
                        fb *= scale;
                    }
                }

                outRow[x] = qRgb(clampByteFloat(fr), clampByteFloat(fg), clampByteFloat(fb));
            }
        }
        return applyThresholdedUnsharpMask(out, 0.42f, 7);
    }

    // SlideEnhancementMode::PrintBw: illumination-normalized soft-knee monochrome for laser printing.
    const bool isDarkMode = (p75Luma < 140);
    const CoarseBackground bg = isDarkMode ? CoarseBackground{} : estimatePaperBackground(rgb);
    QImage out(w, h, QImage::Format_RGB32);

    for (int y = 0; y < h; ++y) {
        const auto *inRow = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        auto *outRow = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb px = inRow[x];
            const int r = qRed(px);
            const int g = qGreen(px);
            const int b = qBlue(px);
            // Blend min-channel for darker colored pens (blue/red/green) so they print crisp black,
            // while letting bright yellow/cyan highlighters stay near white so overlaid text stays legible.
            const float lumaVal = static_cast<float>(pixelLuma(px));
            const float minChWeight = 0.35f * std::clamp((205.0f - lumaVal) / 35.0f, 0.0f, 1.0f);
            float v = (1.0f - minChWeight) * lumaVal + minChWeight * static_cast<float>(std::min({r, g, b}));
            if (isDarkMode) {
                // Invert dark-mode slides for ink-saving print.
                v = 255.0f - v;
            } else {
                const float localBg = std::max(bg.sampleBilinear(x, y, w, h), 145.0f);
                const float gain = std::clamp(254.0f / localBg, 1.0f, 1.55f);
                v = std::clamp(v * gain, 0.0f, 255.0f);
            }

            // Smooth anti-aliased print tone curve: >= 224 -> pure white, <= 92 -> solid black.
            int bw = 255;
            if (v >= 224.0f) {
                bw = 255;
            } else if (v <= 92.0f) {
                bw = 0;
            } else {
                const float t = (v - 92.0f) / (224.0f - 92.0f);
                const float s = t * t * (3.0f - 2.0f * t);
                bw = clampByteFloat(s * 255.0f);
            }
            outRow[x] = qRgb(bw, bw, bw);
        }
    }
    return applyThresholdedUnsharpMask(out, 0.30f, 8);
}

std::optional<int> findVerticalOverlapPx(const QImage &topImg, const QImage &bottomImg, double *outZncc)
{
    if (outZncc) {
        *outZncc = 0.0;
    }
    if (topImg.isNull() || bottomImg.isNull()
        || topImg.width() != bottomImg.width()
        || topImg.width() < 64 || topImg.height() < 64 || bottomImg.height() < 64) {
        return std::nullopt;
    }

    const int fullW = topImg.width();
    const int fullHt = topImg.height();
    const int fullHb = bottomImg.height();

    const int coarseW = std::clamp(fullW / 4, 120, 280);
    const CoarseEdgeFrame et = buildCoarseEdgeFrame(topImg, coarseW);
    const CoarseEdgeFrame eb = buildCoarseEdgeFrame(bottomImg, coarseW);
    if (et.width != eb.width || et.height < 24 || eb.height < 24) {
        return std::nullopt;
    }

    const int cw = et.width;
    const int ht = et.height;
    const int hb = eb.height;
    const int minH = std::min(ht, hb);
    const int minOv = std::max(10, (minH * 10) / 100);
    const int maxOv = std::min(minH - 2, (minH * 82) / 100);
    if (maxOv < minOv) {
        return std::nullopt;
    }

    const int x0 = std::max(1, (cw * 8) / 100);
    const int x1 = std::min(cw - 1, (cw * 92) / 100);
    const int spanX = x1 - x0;
    if (spanX < 16) {
        return std::nullopt;
    }

    double bestZncc = -1.0;
    int bestCoarseOv = -1;
    double bestCoarseSad = 255.0;

    for (int ov = minOv; ov <= maxOv; ++ov) {
        const int topStart = ht - ov;
        const int n = ov * spanX;
        double sumT = 0.0;
        double sumB = 0.0;
        double sad = 0.0;

        for (int r = 0; r < ov; ++r) {
            const std::size_t rowT = static_cast<std::size_t>((topStart + r) * cw);
            const std::size_t rowB = static_cast<std::size_t>(r * cw);
            for (int x = x0; x < x1; ++x) {
                const std::size_t ux = static_cast<std::size_t>(x);
                sumT += static_cast<double>(et.edge[rowT + ux]);
                sumB += static_cast<double>(eb.edge[rowB + ux]);
                sad += std::abs(static_cast<int>(et.gray[rowT + ux]) - static_cast<int>(eb.gray[rowB + ux]));
            }
        }
        sad /= static_cast<double>(n);
        if (sad > 22.0) {
            continue;
        }

        const double meanT = sumT / static_cast<double>(n);
        const double meanB = sumB / static_cast<double>(n);
        double num = 0.0;
        double denT = 0.0;
        double denB = 0.0;

        for (int r = 0; r < ov; ++r) {
            const std::size_t rowT = static_cast<std::size_t>((topStart + r) * cw);
            const std::size_t rowB = static_cast<std::size_t>(r * cw);
            for (int x = x0; x < x1; ++x) {
                const std::size_t ux = static_cast<std::size_t>(x);
                const double dt = static_cast<double>(et.edge[rowT + ux]) - meanT;
                const double db = static_cast<double>(eb.edge[rowB + ux]) - meanB;
                num += dt * db;
                denT += dt * dt;
                denB += db * db;
            }
        }

        const double stdT = std::sqrt(denT / static_cast<double>(n));
        const double stdB = std::sqrt(denB / static_cast<double>(n));
        // Require real stroke/text edge energy in both strips so blank margins never false-match.
        if (stdT < 4.5 || stdB < 4.5) {
            continue;
        }
        const double zncc = num / std::sqrt(denT * denB);
        if (zncc > bestZncc) {
            bestZncc = zncc;
            bestCoarseOv = ov;
            bestCoarseSad = sad;
        }
    }

    if (outZncc) {
        *outZncc = std::max(0.0, bestZncc);
    }
    if (bestCoarseOv < 0 || bestZncc < 0.78 || bestCoarseSad > 20.0) {
        return std::nullopt;
    }

    // Fine-pass refinement at full resolution (+/- 6 px around coarse match).
    const QImage topGray = (topImg.format() == QImage::Format_Grayscale8)
                               ? topImg
                               : topImg.convertToFormat(QImage::Format_Grayscale8);
    const QImage botGray = (bottomImg.format() == QImage::Format_Grayscale8)
                               ? bottomImg
                               : bottomImg.convertToFormat(QImage::Format_Grayscale8);

    const double scaleY = static_cast<double>(fullHb) / static_cast<double>(hb);
    const int estOv = std::clamp(static_cast<int>(std::lround(bestCoarseOv * scaleY)),
                                 16,
                                 std::min(fullHt, fullHb) - 4);
    const int fineMin = std::max(12, estOv - 6);
    const int fineMax = std::min(std::min(fullHt, fullHb) - 2, estOv + 6);
    const int fx0 = (fullW * 8) / 100;
    const int fx1 = (fullW * 92) / 100;

    int bestFineOv = estOv;
    double bestFineSad = 1e9;
    for (int ov = fineMin; ov <= fineMax; ++ov) {
        const int topStart = fullHt - ov;
        double sad = 0.0;
        int samples = 0;
        const int rowStep = std::max(1, ov / 120);
        for (int r = 0; r < ov; r += rowStep) {
            const uchar *rT = topGray.constScanLine(topStart + r);
            const uchar *rB = botGray.constScanLine(r);
            for (int x = fx0; x < fx1; x += 2) {
                sad += std::abs(static_cast<int>(rT[x]) - static_cast<int>(rB[x]));
                ++samples;
            }
        }
        if (samples > 0) {
            sad /= static_cast<double>(samples);
            if (sad < bestFineSad) {
                bestFineSad = sad;
                bestFineOv = ov;
            }
        }
    }

    if (bestFineSad > 20.0) {
        return std::nullopt;
    }
    return bestFineOv;
}

QVector<StitchedSlidePage> postProcessSlideDeck(const QVector<SlidePostProcessInput> &inputs,
                                                const SlidePostProcessOptions &options)
{
    QVector<StitchedSlidePage> result;
    if (inputs.isEmpty()) {
        return result;
    }

    // 1) Optional non-content frame filtering (only for screenshare slides; keep at least 1 slide if all filtered).
    QVector<SlidePostProcessInput> active;
    active.reserve(inputs.size());
    for (const SlidePostProcessInput &item : inputs) {
        if (item.image.isNull()) {
            continue;
        }
        if (options.filterNonContentFrames && item.isScreenshare && isLikelyNonContentFrame(item.image)) {
            continue;
        }
        active.push_back(item);
    }
    if (active.isEmpty()) {
        for (const SlidePostProcessInput &item : inputs) {
            if (!item.image.isNull()) {
                active.push_back(item);
            }
        }
    }
    if (active.isEmpty()) {
        return result;
    }

    // 2) Optional vertical overlap stitching + whitespace-aware re-pagination
    if (!options.stitchScrollingPages || active.size() == 1) {
        result.reserve(active.size());
        for (const SlidePostProcessInput &item : active) {
            StitchedSlidePage page;
            page.image = enhanceSlideImage(item.image, options.enhancementMode);
            page.title = item.title;
            page.startSec = item.startSec;
            page.endSec = item.endSec;
            page.mergedSourceCount = 1;
            result.push_back(std::move(page));
        }
        return result;
    }

    struct StripGroup {
        QImage canvas;
        CoarseEdgeFrame coarseEdge;
        int baseFrameHeight = 0;
        QString title;
        double startSec = 0.0;
        double endSec = 0.0;
        int sourceCount = 1;
        bool isScreenshare = true;
    };

    QVector<StripGroup> strips;
    strips.reserve(active.size());

    constexpr double kAdjacentMinOverlapFrac = 0.10;
    constexpr double kNonAdjacentDuplicateOverlapFrac = 0.72;
    constexpr int kMaxStripHeightMultiplier = 24;

    for (const SlidePostProcessInput &item : active) {
        const QImage rgb = (item.image.format() == QImage::Format_RGB32)
                               ? item.image
                               : item.image.convertToFormat(QImage::Format_RGB32);
        const int coarseW = std::clamp(rgb.width() / 4, 120, 280);
        const CoarseEdgeFrame frameEdge = item.isScreenshare ? buildCoarseEdgeFrame(rgb, coarseW) : CoarseEdgeFrame{};

        bool merged = false;

        // 2a) Non-adjacent shifted duplicate suppression FIRST:
        // If >= 72% of this frame is already covered by an earlier strip (e.g. teacher jumped back
        // to an earlier slide with a slight scroll shift), composite any newly drawn ink into that
        // earlier strip and suppress the duplicate rather than re-stitching it onto strips.back().
        if (item.isScreenshare && strips.size() >= 2) {
            int bestIdx = -1;
            VerticalCanvasMatch bestMatch;
            for (int k = 0; k < strips.size() - 1; ++k) {
                const StripGroup &prev = strips.at(k);
                if (!prev.isScreenshare || prev.canvas.width() != rgb.width()) {
                    continue;
                }
                const std::optional<VerticalCanvasMatch> match = findVerticalMatchInCanvas(
                    prev.canvas, prev.coarseEdge, rgb, frameEdge, kNonAdjacentDuplicateOverlapFrac);
                if (match.has_value()
                    && static_cast<double>(match->overlapPx) >= static_cast<double>(rgb.height()) * kNonAdjacentDuplicateOverlapFrac
                    && (bestIdx < 0 || match->zncc > bestMatch.zncc)) {
                    bestIdx = k;
                    bestMatch = *match;
                }
            }
            if (bestIdx >= 0) {
                StripGroup &target = strips[bestIdx];
                const int newTop = std::min(0, bestMatch.offsetY);
                const int newBottom = std::max(target.canvas.height(), bestMatch.offsetY + rgb.height());
                const int projectedH = newBottom - newTop;
                const int maxAllowedH = std::max(target.baseFrameHeight, rgb.height()) * kMaxStripHeightMultiplier;
                if (projectedH <= maxAllowedH) {
                    target.canvas = mergeFrameIntoCanvasAtOffset(target.canvas, rgb, bestMatch.offsetY);
                    target.coarseEdge = buildCoarseEdgeFrame(target.canvas, coarseW);
                    target.sourceCount += 1;
                    merged = true;
                }
            }
        }

        // 2b) Bidirectional consecutive stitching (downward scroll, upward scroll, or contained backtrack)
        if (!merged && !strips.isEmpty() && strips.back().isScreenshare && item.isScreenshare
            && strips.back().canvas.width() == rgb.width()) {
            StripGroup &back = strips.back();
            const std::optional<VerticalCanvasMatch> match = findVerticalMatchInCanvas(
                back.canvas, back.coarseEdge, rgb, frameEdge, kAdjacentMinOverlapFrac);
            if (match.has_value()) {
                const int newTop = std::min(0, match->offsetY);
                const int newBottom = std::max(back.canvas.height(), match->offsetY + rgb.height());
                const int projectedH = newBottom - newTop;
                const int maxAllowedH = std::max(back.baseFrameHeight, rgb.height()) * kMaxStripHeightMultiplier;
                if (projectedH <= maxAllowedH) {
                    back.canvas = mergeFrameIntoCanvasAtOffset(back.canvas, rgb, match->offsetY);
                    back.coarseEdge = buildCoarseEdgeFrame(back.canvas, coarseW);
                    back.endSec = std::max(back.endSec, item.endSec);
                    back.sourceCount += 1;
                    merged = true;
                }
            }
        }

        if (!merged) {
            StripGroup group;
            group.canvas = rgb;
            group.coarseEdge = frameEdge;
            group.baseFrameHeight = rgb.height();
            group.title = item.title;
            group.startSec = item.startSec;
            group.endSec = item.endSec;
            group.sourceCount = 1;
            group.isScreenshare = item.isScreenshare;
            strips.push_back(std::move(group));
        }
    }
    for (const StripGroup &group : strips) {
        const QVector<QImage> slices = (group.sourceCount > 1)
                                           ? repaginateStitchedCanvas(group.canvas, group.baseFrameHeight)
                                           : QVector<QImage>{group.canvas};
        const int sliceCount = static_cast<int>(slices.size());
        for (int s = 0; s < sliceCount; ++s) {
            StitchedSlidePage page;
            page.image = enhanceSlideImage(slices.at(s), options.enhancementMode);
            page.title = group.title;
            const double frac0 = static_cast<double>(s) / static_cast<double>(std::max(1, sliceCount));
            const double frac1 = static_cast<double>(s + 1) / static_cast<double>(std::max(1, sliceCount));
            page.startSec = group.startSec + (group.endSec - group.startSec) * frac0;
            page.endSec = group.startSec + (group.endSec - group.startSec) * frac1;
            page.mergedSourceCount = group.sourceCount;
            result.push_back(std::move(page));
        }
    }

    return result;
}

} // namespace LibreConnect
