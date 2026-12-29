#pragma once

#include <QString>

namespace LibreConnect {

enum class DeckSourceKind {
    NativeSlide,
    Bookmark,
    ScreenshareAuto
};

enum class DeckExportSourceMode {
    NativeSlides,
    Bookmarks,
    Combined,
    AutoScreenshare
};

struct DeckSlide {
    double startSec = 0.0;
    double endSec = 0.0;
    double captureSec = 0.0;
    QString title;
    DeckSourceKind sourceKind = DeckSourceKind::NativeSlide;
    int ctId = -1;
    int pageIndex = 0;
    bool isWhiteboard = false;
    bool isScreenshare = false;
    bool hasCustomTitle = false;
};

inline DeckExportSourceMode parseDeckExportSourceMode(const QString &modeId)
{
    const QString key = modeId.trimmed().toLower();
    if (key == QLatin1String("auto") || key == QLatin1String("screenshare") || key == QLatin1String("auto_screenshare")) {
        return DeckExportSourceMode::AutoScreenshare;
    }
    if (key == QLatin1String("bookmarks") || key == QLatin1String("bookmark")) {
        return DeckExportSourceMode::Bookmarks;
    }
    if (key == QLatin1String("combined") || key == QLatin1String("both")) {
        return DeckExportSourceMode::Combined;
    }
    return DeckExportSourceMode::NativeSlides;
}

inline QString deckSourceKindId(DeckSourceKind kind)
{
    switch (kind) {
    case DeckSourceKind::NativeSlide:
        return QStringLiteral("native");
    case DeckSourceKind::Bookmark:
        return QStringLiteral("bookmark");
    case DeckSourceKind::ScreenshareAuto:
        return QStringLiteral("screenshare");
    }
    return QStringLiteral("native");
}

} // namespace LibreConnect
