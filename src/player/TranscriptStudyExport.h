#pragma once

#include <QString>
#include <QVector>

#include "ChatModel.h"
#include "DeckSlide.h"
#include "SrtSubtitleWriter.h"

namespace LibreConnect {

struct StudyExportInput {
    QString classTitle;
    double totalDurationSec = 0.0;
    QVector<TranscriptSegment> segments;
    QVector<ChatEntry> chatMessages;
    QVector<DeckSlide> slides;
    bool includeTimestamps = true;
    bool includeChat = true;
    bool groupBySlides = true;
    QString language = QStringLiteral("fa"); // "fa" or "en"
    QString companionPdfFileName;
};

struct AlignedStudySlide {
    int pageNumber = 1; // 1-based page/slide number matching PDF page order
    DeckSlide slide;
    double effectiveStartSec = 0.0;
    double effectiveEndSec = 0.0;
    QVector<TranscriptSegment> segments;
    QVector<ChatEntry> chatMessages;
};

struct AlignedStudySections {
    QVector<TranscriptSegment> introSegments;
    QVector<ChatEntry> introChat;
    QVector<AlignedStudySlide> slides;
};

/// Aligns transcript segments and class chat messages onto the ordered slide/bookmark
/// intervals in input.slides without dropping any non-empty segment or chat message.
[[nodiscard]] AlignedStudySections alignStudyContentToSlides(const StudyExportInput &input);

/// Formats a class transcript (and optional chat / slide alignment) into a clean Markdown
/// study pack ready for NotebookLM, Obsidian, or Quarto/LaTeX workflows.
[[nodiscard]] QString formatStudyMarkdown(const StudyExportInput &input);

/// Builds a ready-to-paste AI study prompt wrapping the transcript (and optional chat /
/// slide alignment) for one of the presets: "notes", "summary", "exam", "formulas", "anki".
/// Unknown preset IDs fall back to "notes".
[[nodiscard]] QString buildAiStudyPrompt(const QString &presetId, const StudyExportInput &input);

/// Formats a non-negative timestamp in seconds as MM:SS or H:MM:SS.
[[nodiscard]] QString formatStudyTimestamp(double sec);

} // namespace LibreConnect
