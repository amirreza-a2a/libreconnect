#pragma once

#include "DeckSlide.h"
#include "TimelineModels.h"
#include "WhiteboardEngine.h"

#include <QVariantList>
#include <QVector>

#include <optional>
#include <utility>

namespace LibreConnect {

QVector<DeckSlide> extractNativeSlides(const WhiteboardExportSnapshot &snap, double totalDuration);

QVector<DeckSlide> extractBookmarkSlides(const QVariantList &bookmarks,
                                         double totalDuration,
                                         bool hasScreenshare);

QVector<DeckSlide> mergeDeckSlides(const QVector<DeckSlide> &nativeSlides,
                                   const QVector<DeckSlide> &bookmarkSlides);

QVector<DeckSlide> collectDeckSlides(const WhiteboardExportSnapshot &snap,
                                     const QVariantList &bookmarks,
                                     double totalDuration,
                                     bool hasScreenshare,
                                     DeckExportSourceMode sourceMode);

std::optional<std::pair<QString, double>> resolveVideoSegmentAt(
    const QVector<MediaSegment> &videoSegments,
    double timeSec);

} // namespace LibreConnect
