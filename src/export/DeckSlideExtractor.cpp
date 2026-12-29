#include "DeckSlideExtractor.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

namespace LibreConnect {

namespace {

constexpr double kMinTransientSlideDurationSec = 0.4;
constexpr double kCaptureLeadBeforeSwitchSec = 0.05;
constexpr double kBookmarkDedupEpsilonSec = 0.25;
constexpr double kMergeProximitySec = 1.0;

bool isSlideDocumentType(const ContentInfo &info)
{
    const QString t = info.type.trimmed().toLower();
    return t == QLatin1String("pdf2swf")
           || t == QLatin1String("producer-hybrid")
           || t == QLatin1String("ppt")
           || t == QLatin1String("pptx");
}

bool isPowerPointType(const ContentInfo &info)
{
    const QString t = info.type.trimmed().toLower();
    return t == QLatin1String("producer-hybrid")
           || t == QLatin1String("ppt")
           || t == QLatin1String("pptx");
}

QString cleanDocumentLabel(const ContentInfo &info)
{
    const QString raw = info.name.trimmed();
    if (raw.isEmpty()) {
        return {};
    }
    const QFileInfo fi(raw);
    const QString base = fi.completeBaseName().trimmed();
    return base.isEmpty() ? raw : base;
}

QString buildNativeSlideTitle(const ContentInfo &info,
                              bool isSlideDoc,
                              int pageIndex,
                              const QString &slideTitle)
{
    const int displayPage = std::max(0, pageIndex) + 1;
    const QString trimmedSlide = slideTitle.trimmed();
    if (!trimmedSlide.isEmpty()) {
        return QCoreApplication::translate("DeckSlideExtractor", "Slide %1 — %2")
            .arg(displayPage)
            .arg(trimmedSlide);
    }

    const QString docLabel = cleanDocumentLabel(info);
    if (isSlideDoc) {
        if (isPowerPointType(info)) {
            if (!docLabel.isEmpty()) {
                return QCoreApplication::translate("DeckSlideExtractor", "%1 — Slide %2")
                    .arg(docLabel)
                    .arg(displayPage);
            }
            return QCoreApplication::translate("DeckSlideExtractor", "Slide %1").arg(displayPage);
        }
        if (!docLabel.isEmpty()) {
            return QCoreApplication::translate("DeckSlideExtractor", "%1 — Page %2")
                .arg(docLabel)
                .arg(displayPage);
        }
        return QCoreApplication::translate("DeckSlideExtractor", "Page %1").arg(displayPage);
    }

    if (!docLabel.isEmpty()) {
        return QCoreApplication::translate("DeckSlideExtractor", "%1 (Whiteboard %2)")
            .arg(docLabel)
            .arg(displayPage);
    }
    return QCoreApplication::translate("DeckSlideExtractor", "Whiteboard — Page %1").arg(displayPage);
}

struct ActiveSlideInterval {
    int ctId = -1;
    int pageIndex = 0;
    double startSec = 0.0;
    double endSec = 0.0;
    QString slideTitle;
    bool isWhiteboard = false;
    bool isSlideDoc = false;
    bool hadShapeActivity = false;
};

} // namespace

QVector<DeckSlide> extractNativeSlides(const WhiteboardExportSnapshot &snap, double totalDuration)
{
    if (snap.events.isEmpty()) {
        return {};
    }

    const double maxEventTime = snap.events.constLast().timeSec;
    const double effectiveDuration = std::max({totalDuration, maxEventTime, 0.0});

    QVector<ActiveSlideInterval> intervals;
    QHash<int, int> lastPagePerCt;
    QHash<int, QString> lastTitlePerCt;

    bool hasActive = false;
    ActiveSlideInterval current;

    auto resolveContentInfo = [&](int ctId) -> ContentInfo {
        const auto it = snap.catalog.constFind(ctId);
        return (it != snap.catalog.cend()) ? *it : ContentInfo{};
    };

    auto commitCurrent = [&](double endSec) {
        if (!hasActive || current.ctId <= 0) {
            return;
        }
        current.endSec = std::clamp(endSec, current.startSec, effectiveDuration);
        if (!intervals.isEmpty()
            && intervals.last().ctId == current.ctId
            && intervals.last().pageIndex == current.pageIndex) {
            intervals.last().endSec = std::max(intervals.last().endSec, current.endSec);
            intervals.last().hadShapeActivity = intervals.last().hadShapeActivity || current.hadShapeActivity;
            if (intervals.last().slideTitle.isEmpty() && !current.slideTitle.isEmpty()) {
                intervals.last().slideTitle = current.slideTitle;
            }
        } else {
            intervals.push_back(current);
        }
    };

    auto openInterval = [&](int ctId, int pageIdx, double startSec, const QString &title) {
        if (ctId <= 0) {
            hasActive = false;
            return;
        }
        const ContentInfo info = resolveContentInfo(ctId);
        const bool isSlideDoc = isSlideDocumentType(info) || snap.pdfCtIds.contains(ctId);
        current = ActiveSlideInterval{};
        current.ctId = ctId;
        current.pageIndex = std::max(0, pageIdx);
        current.startSec = std::clamp(startSec, 0.0, effectiveDuration);
        current.endSec = current.startSec;
        current.slideTitle = title;
        current.isSlideDoc = isSlideDoc;
        current.isWhiteboard = !isSlideDoc;
        current.hadShapeActivity = false;
        hasActive = true;
    };

    for (const ContentEvent &ev : snap.events) {
        const double t = std::clamp(ev.timeSec, 0.0, effectiveDuration);
        switch (ev.kind) {
        case ContentEvent::Kind::SwitchContent: {
            if (ev.ctId <= 0) {
                break;
            }
            const int targetPage = lastPagePerCt.value(ev.ctId, 0);
            const QString targetTitle = lastTitlePerCt.value(ev.ctId);
            if (!hasActive || current.ctId != ev.ctId || current.pageIndex != targetPage) {
                commitCurrent(t);
                openInterval(ev.ctId, targetPage, t, targetTitle);
            }
            break;
        }
        case ContentEvent::Kind::PdfState: {
            const int ctId = (ev.ctId > 0) ? ev.ctId : (hasActive ? current.ctId : -1);
            if (ctId <= 0) {
                break;
            }
            const int targetPage = std::max(0, ev.pdfState.pageNum);
            lastPagePerCt.insert(ctId, targetPage);
            if (!ev.slideTitle.trimmed().isEmpty()) {
                lastTitlePerCt.insert(ctId, ev.slideTitle.trimmed());
            }
            const QString title = !ev.slideTitle.trimmed().isEmpty()
                                      ? ev.slideTitle.trimmed()
                                      : lastTitlePerCt.value(ctId);
            if (!hasActive || current.ctId != ctId || current.pageIndex != targetPage) {
                commitCurrent(t);
                openInterval(ctId, targetPage, t, title);
            } else if (current.slideTitle.isEmpty() && !title.isEmpty()) {
                current.slideTitle = title;
            }
            break;
        }
        case ContentEvent::Kind::WbPageChange: {
            const int ctId = (ev.ctId > 0) ? ev.ctId : (hasActive ? current.ctId : -1);
            if (ctId <= 0 || ev.pageIdx < 0) {
                break;
            }
            const int targetPage = std::max(0, ev.pageIdx);
            lastPagePerCt.insert(ctId, targetPage);
            if (!hasActive || current.ctId != ctId || current.pageIndex != targetPage) {
                commitCurrent(t);
                openInterval(ctId, targetPage, t, lastTitlePerCt.value(ctId));
            }
            break;
        }
        case ContentEvent::Kind::WbShapeUpsert:
        case ContentEvent::Kind::WbShapeDelete: {
            const int ctId = (ev.ctId > 0) ? ev.ctId : (hasActive ? current.ctId : -1);
            if (ctId > 0) {
                if (!hasActive) {
                    const int pg = (ev.pageIdx >= 0) ? ev.pageIdx : lastPagePerCt.value(ctId, 0);
                    lastPagePerCt.insert(ctId, pg);
                    openInterval(ctId, pg, t, lastTitlePerCt.value(ctId));
                }
                if (hasActive && current.ctId == ctId
                    && (ev.pageIdx < 0 || ev.pageIdx == current.pageIndex)) {
                    current.hadShapeActivity = true;
                }
            }
            break;
        }
        case ContentEvent::Kind::PointerUpdate:
            break;
        }
    }

    commitCurrent(effectiveDuration);

    // Filter out ultra-brief transient slide flips (e.g. rapid Next clicks < 0.4s with no drawing)
    // unless doing so would remove the only slide.
    QVector<ActiveSlideInterval> filtered;
    filtered.reserve(intervals.size());
    for (qsizetype i = 0; i < intervals.size(); ++i) {
        const ActiveSlideInterval &iv = intervals.at(i);
        const double dur = iv.endSec - iv.startSec;
        const bool isLast = (i == intervals.size() - 1);
        if (intervals.size() > 1 && !isLast && !iv.hadShapeActivity && dur < kMinTransientSlideDurationSec) {
            continue;
        }
        if (!filtered.isEmpty()
            && filtered.last().ctId == iv.ctId
            && filtered.last().pageIndex == iv.pageIndex) {
            filtered.last().endSec = std::max(filtered.last().endSec, iv.endSec);
            filtered.last().hadShapeActivity = filtered.last().hadShapeActivity || iv.hadShapeActivity;
            if (filtered.last().slideTitle.isEmpty() && !iv.slideTitle.isEmpty()) {
                filtered.last().slideTitle = iv.slideTitle;
            }
        } else {
            filtered.push_back(iv);
        }
    }
    if (filtered.isEmpty() && !intervals.isEmpty()) {
        filtered.push_back(intervals.last());
    }

    QVector<DeckSlide> out;
    out.reserve(filtered.size());
    for (const ActiveSlideInterval &iv : filtered) {
        DeckSlide slide;
        slide.startSec = iv.startSec;
        slide.endSec = iv.endSec;
        // Capture right before leaving the slide so all professor handwriting/annotations are complete.
        const double span = iv.endSec - iv.startSec;
        slide.captureSec = (span > kCaptureLeadBeforeSwitchSec * 2.0)
                               ? (iv.endSec - kCaptureLeadBeforeSwitchSec)
                               : iv.endSec;
        slide.captureSec = std::clamp(slide.captureSec, iv.startSec, effectiveDuration);
        slide.ctId = iv.ctId;
        slide.pageIndex = iv.pageIndex;
        slide.isWhiteboard = iv.isWhiteboard;
        slide.isScreenshare = false;
        slide.sourceKind = DeckSourceKind::NativeSlide;
        const ContentInfo info = resolveContentInfo(iv.ctId);
        slide.title = buildNativeSlideTitle(info, iv.isSlideDoc, iv.pageIndex, iv.slideTitle);
        out.push_back(std::move(slide));
    }

    return out;
}

QVector<DeckSlide> extractBookmarkSlides(const QVariantList &bookmarks,
                                         double totalDuration,
                                         bool hasScreenshare)
{
    if (bookmarks.isEmpty()) {
        return {};
    }

    const double effectiveDuration = std::max(0.0, totalDuration);

    struct RawBookmark {
        double timeSec = 0.0;
        QString label;
    };

    QVector<RawBookmark> parsed;
    parsed.reserve(bookmarks.size());
    for (const QVariant &v : bookmarks) {
        const QVariantMap map = v.toMap();
        if (!map.contains(QStringLiteral("timeSec"))) {
            continue;
        }
        bool ok = false;
        const double rawSec = map.value(QStringLiteral("timeSec")).toDouble(&ok);
        if (!ok || !std::isfinite(rawSec)) {
            continue;
        }
        RawBookmark bm;
        bm.timeSec = effectiveDuration > 0.0
                         ? std::clamp(rawSec, 0.0, effectiveDuration)
                         : std::max(0.0, rawSec);
        bm.label = map.value(QStringLiteral("label")).toString().trimmed();
        parsed.push_back(std::move(bm));
    }

    std::stable_sort(parsed.begin(), parsed.end(), [](const RawBookmark &a, const RawBookmark &b) {
        return a.timeSec < b.timeSec;
    });

    QVector<RawBookmark> deduped;
    deduped.reserve(parsed.size());
    for (const RawBookmark &bm : parsed) {
        if (!deduped.isEmpty() && std::abs(bm.timeSec - deduped.last().timeSec) < kBookmarkDedupEpsilonSec) {
            if (deduped.last().label.isEmpty() && !bm.label.isEmpty()) {
                deduped.last().label = bm.label;
            }
            continue;
        }
        deduped.push_back(bm);
    }

    QVector<DeckSlide> out;
    out.reserve(deduped.size());
    for (qsizetype i = 0; i < deduped.size(); ++i) {
        const RawBookmark &bm = deduped.at(i);
        DeckSlide slide;
        slide.startSec = bm.timeSec;
        slide.captureSec = bm.timeSec;
        slide.endSec = (i + 1 < deduped.size())
                           ? deduped.at(i + 1).timeSec
                           : std::max(effectiveDuration, bm.timeSec);
        slide.hasCustomTitle = !bm.label.isEmpty();
        slide.title = slide.hasCustomTitle
                          ? bm.label
                          : QCoreApplication::translate("DeckSlideExtractor", "Bookmark %1").arg(i + 1);
        slide.sourceKind = DeckSourceKind::Bookmark;
        slide.isScreenshare = hasScreenshare;
        slide.isWhiteboard = !hasScreenshare;
        out.push_back(std::move(slide));
    }

    return out;
}

QVector<DeckSlide> mergeDeckSlides(const QVector<DeckSlide> &nativeSlides,
                                   const QVector<DeckSlide> &bookmarkSlides)
{
    if (nativeSlides.isEmpty()) {
        return bookmarkSlides;
    }
    if (bookmarkSlides.isEmpty()) {
        return nativeSlides;
    }

    QVector<DeckSlide> merged = nativeSlides;
    for (const DeckSlide &bm : bookmarkSlides) {
        bool matchedNear = false;
        for (DeckSlide &existing : merged) {
            if (std::abs(existing.captureSec - bm.captureSec) <= kMergeProximitySec) {
                matchedNear = true;
                if (bm.hasCustomTitle && !bm.title.trimmed().isEmpty()) {
                    existing.title = bm.title;
                    existing.hasCustomTitle = true;
                }
                break;
            }
        }
        if (!matchedNear) {
            merged.push_back(bm);
        }
    }

    std::stable_sort(merged.begin(), merged.end(), [](const DeckSlide &a, const DeckSlide &b) {
        return a.captureSec < b.captureSec;
    });

    return merged;
}

QVector<DeckSlide> collectDeckSlides(const WhiteboardExportSnapshot &snap,
                                     const QVariantList &bookmarks,
                                     double totalDuration,
                                     bool hasScreenshare,
                                     DeckExportSourceMode sourceMode)
{
    switch (sourceMode) {
    case DeckExportSourceMode::NativeSlides:
        return extractNativeSlides(snap, totalDuration);
    case DeckExportSourceMode::Bookmarks:
        return extractBookmarkSlides(bookmarks, totalDuration, hasScreenshare);
    case DeckExportSourceMode::Combined:
        return mergeDeckSlides(extractNativeSlides(snap, totalDuration),
                               extractBookmarkSlides(bookmarks, totalDuration, hasScreenshare));
    case DeckExportSourceMode::AutoScreenshare:
        return {};
    }
    return {};
}

std::optional<std::pair<QString, double>> resolveVideoSegmentAt(
    const QVector<MediaSegment> &videoSegments,
    double timeSec)
{
    if (videoSegments.isEmpty() || !std::isfinite(timeSec)) {
        return std::nullopt;
    }

    const double clampedTime = std::max(0.0, timeSec);
    const MediaSegment *best = nullptr;
    double bestOffset = 0.0;

    for (const MediaSegment &seg : videoSegments) {
        if (seg.filePath.isEmpty()) {
            continue;
        }
        const double start = std::max(0.0, seg.recordingOffsetSec);
        const double end = (seg.durationSec > 0.0) ? (start + seg.durationSec) : -1.0;

        if (clampedTime >= start && (end < 0.0 || clampedTime <= end + 0.5)) {
            const double local = std::max(0.0, clampedTime - start);
            const double safeLocal = (seg.durationSec > 0.1)
                                         ? std::min(local, std::max(0.0, seg.durationSec - 0.05))
                                         : local;
            return std::make_pair(seg.filePath, safeLocal);
        }

        if (clampedTime >= start) {
            if (!best || start >= best->recordingOffsetSec) {
                best = &seg;
                bestOffset = (seg.durationSec > 0.1)
                                 ? std::max(0.0, seg.durationSec - 0.05)
                                 : std::max(0.0, clampedTime - start);
            }
        }
    }

    if (best) {
        return std::make_pair(best->filePath, bestOffset);
    }

    // Fallback: if timeSec precedes the first segment's recordingOffsetSec, use the first frame of the earliest segment.
    const MediaSegment *earliest = nullptr;
    for (const MediaSegment &seg : videoSegments) {
        if (seg.filePath.isEmpty()) {
            continue;
        }
        if (!earliest || seg.recordingOffsetSec < earliest->recordingOffsetSec) {
            earliest = &seg;
        }
    }
    if (earliest) {
        return std::make_pair(earliest->filePath, 0.0);
    }

    return std::nullopt;
}

} // namespace LibreConnect
