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

struct BuiltInAiPromptInfo {
    QString id;
    QString titleEn;
    QString titleFa;
    QString subtitleEn;
    QString subtitleFa;
};

struct RenderedPromptResult {
    QString text;
    QString instructionOnly;
    int charCount = 0;
    int wordCount = 0;
    int estimatedTokens = 0;
    bool appendedFallbackMaterial = false;
};

/// Returns metadata for all 7 built-in AI study presets in display order.
[[nodiscard]] QVector<BuiltInAiPromptInfo> builtInAiPromptList();

/// Returns the default editable template body (with {{STUDY_PACK}} / context variables)
/// for a built-in preset ID ("notes", "summary", "exam", "formulas", "anki", "quarto", "bilingual").
/// Unknown IDs fall back to "notes".
[[nodiscard]] QString defaultAiPromptTemplate(const QString &presetId, const QString &language);

/// Aligns transcript segments and class chat messages onto the ordered slide/bookmark
/// intervals in input.slides without dropping any non-empty segment or chat message.
[[nodiscard]] AlignedStudySections alignStudyContentToSlides(const StudyExportInput &input);

/// Formats a class transcript (and optional chat / slide alignment) into a clean Markdown
/// study pack ready for NotebookLM, Obsidian, or Quarto/LaTeX workflows.
[[nodiscard]] QString formatStudyMarkdown(const StudyExportInput &input);

/// Renders an arbitrary prompt template containing placeholders ({{STUDY_PACK}}, {{TRANSCRIPT}},
/// {{CHAT}}, {{SLIDES_INDEX}}, {{TITLE}}, {{DURATION}}, {{COMPANION_PDF}}, {{WORD_COUNT}},
/// {{LANGUAGE}}) against input. If neither {{STUDY_PACK}} nor {{TRANSCRIPT}} is present,
/// appends a delimited <lecture_material> block automatically.
[[nodiscard]] RenderedPromptResult renderAiPromptTemplate(const QString &templateBody,
                                                          const StudyExportInput &input);

/// Builds a compact clipboard instruction when the full study pack was auto-saved to a file
/// because it exceeded the clipboard threshold.
[[nodiscard]] QString buildFileAttachmentPrompt(const QString &templateBody,
                                                const StudyExportInput &input,
                                                const QString &savedFileName);

/// Builds a ready-to-paste AI study prompt wrapping the transcript (and optional chat /
/// slide alignment) for one of the built-in presets: "notes", "summary", "exam", "formulas",
/// "anki", "quarto", "bilingual". Unknown preset IDs fall back to "notes".
[[nodiscard]] QString buildAiStudyPrompt(const QString &presetId, const StudyExportInput &input);

/// Script-aware token count estimate (ASCII ~4 chars/token, Persian/Arabic/non-ASCII ~2.3 chars/token).
[[nodiscard]] int estimatePromptTokens(const QString &text);

/// Counts whitespace-separated words in text.
[[nodiscard]] int countPromptWords(const QString &text);

/// Formats a non-negative timestamp in seconds as MM:SS or H:MM:SS.
[[nodiscard]] QString formatStudyTimestamp(double sec);

} // namespace LibreConnect
