#include "TranscriptModel.h"
#include "AiPromptStore.h"
#include "AppSettings.h"
#include "ExportPathUtils.h"
#include "LibraryTranscriptSearchModel.h"
#include "DeckPdfExporter.h"
#include "DeckSlideExtractor.h"
#include "TimelineEngine.h"
#include "TranscriptStudyExport.h"
#include "WhiteboardEngine.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QGuiApplication>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>
#include <QUrl>

#include <algorithm>
#include <cmath>

TranscriptModel::TranscriptModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int TranscriptModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_filteredIndices.size());
}

QVariant TranscriptModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_filteredIndices.size())) {
        return {};
    }

    const int rawIdx = m_filteredIndices.at(index.row());
    const LibreConnect::TranscriptSegment &seg = m_segments.at(rawIdx);

    switch (role) {
    case StartSecRole:
        return seg.startSec;
    case EndSecRole:
        return seg.endSec;
    case TimestampTextRole:
        return formatTimestamp(seg.startSec);
    case TextRole:
        return seg.text;
    case ParagraphStartRole:
        return seg.paragraphStart;
    case IsActiveRole:
        return index.row() == m_activeIndex;
    default:
        return {};
    }
}

QHash<int, QByteArray> TranscriptModel::roleNames() const
{
    return {
        {StartSecRole, "startSec"},
        {EndSecRole, "endSec"},
        {TimestampTextRole, "timestampText"},
        {TextRole, "text"},
        {ParagraphStartRole, "paragraphStart"},
        {IsActiveRole, "isActive"}
    };
}

void TranscriptModel::setSearchQuery(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (m_searchQuery == trimmed) {
        return;
    }
    m_searchQuery = trimmed;
    emit searchQueryChanged();
    rebuildFilter();
    recomputeActiveState();
}

void TranscriptModel::clear()
{
    if (m_words.isEmpty() && m_segments.isEmpty() && m_filteredIndices.isEmpty()) {
        return;
    }
    beginResetModel();
    m_words.clear();
    m_segments.clear();
    m_subtitleCues.clear();
    m_filteredIndices.clear();
    m_activeSegmentRawIndex = -1;
    m_activeIndex = -1;
    endResetModel();

    if (!m_activeSubtitleText.isEmpty()) {
        m_activeSubtitleText.clear();
        emit activeSubtitleTextChanged();
    }
    emit activeIndexChanged();
    emit countChanged();
}

void TranscriptModel::setWords(const QVector<LibreConnect::TranscriptWord> &words)
{
    m_words = words;
    std::stable_sort(m_words.begin(), m_words.end(),
                     [](const LibreConnect::TranscriptWord &a, const LibreConnect::TranscriptWord &b) {
                         const double sa = (std::isfinite(a.startSec) && a.startSec >= 0.0) ? a.startSec : 0.0;
                         const double sb = (std::isfinite(b.startSec) && b.startSec >= 0.0) ? b.startSec : 0.0;
                         if (sa != sb) {
                             return sa < sb;
                         }
                         const double ea = (std::isfinite(a.endSec) && a.endSec >= sa) ? a.endSec : sa;
                         const double eb = (std::isfinite(b.endSec) && b.endSec >= sb) ? b.endSec : sb;
                         return ea < eb;
                     });
    rebuildSegmentsAndCues();
}

void TranscriptModel::appendWords(const QVector<LibreConnect::TranscriptWord> &words)
{
    if (words.isEmpty()) {
        return;
    }

    bool monotonic = true;
    double prevStart = m_words.isEmpty() ? -1.0 : m_words.constLast().startSec;
    for (const LibreConnect::TranscriptWord &w : words) {
        const double s = (std::isfinite(w.startSec) && w.startSec >= 0.0) ? w.startSec : 0.0;
        if (s < prevStart) {
            monotonic = false;
            break;
        }
        prevStart = s;
    }

    m_words.append(words);
    if (!monotonic) {
        std::stable_sort(m_words.begin(), m_words.end(),
                         [](const LibreConnect::TranscriptWord &a, const LibreConnect::TranscriptWord &b) {
                             const double sa = (std::isfinite(a.startSec) && a.startSec >= 0.0) ? a.startSec : 0.0;
                             const double sb = (std::isfinite(b.startSec) && b.startSec >= 0.0) ? b.startSec : 0.0;
                             if (sa != sb) {
                                 return sa < sb;
                             }
                             const double ea = (std::isfinite(a.endSec) && a.endSec >= sa) ? a.endSec : sa;
                             const double eb = (std::isfinite(b.endSec) && b.endSec >= sb) ? b.endSec : sb;
                             return ea < eb;
                         });
        rebuildSegmentsAndCues();
        return;
    }

    // Fast path when no search filter is active: update/insert rows incrementally to preserve ListView scroll.
    const QVector<LibreConnect::TranscriptSegment> nextSegments = LibreConnect::groupWordsIntoSegments(m_words);
    const int oldSegCount = static_cast<int>(m_segments.size());
    const int newSegCount = static_cast<int>(nextSegments.size());
    if (m_searchQuery.isEmpty() && oldSegCount > 0 && newSegCount >= oldSegCount) {
        bool prefixUnchanged = true;
        for (int i = 0; i < oldSegCount - 1; ++i) {
            if (m_segments.at(i).text != nextSegments.at(i).text
                || m_segments.at(i).startSec != nextSegments.at(i).startSec) {
                prefixUnchanged = false;
                break;
            }
        }
        if (prefixUnchanged) {
            const bool tailModified = (m_segments.at(oldSegCount - 1).text != nextSegments.at(oldSegCount - 1).text
                                       || m_segments.at(oldSegCount - 1).endSec != nextSegments.at(oldSegCount - 1).endSec);
            if (newSegCount > oldSegCount) {
                beginInsertRows(QModelIndex(), oldSegCount, newSegCount - 1);
                m_segments = nextSegments;
                m_filteredIndices.reserve(newSegCount);
                for (int i = oldSegCount; i < newSegCount; ++i) {
                    m_filteredIndices.append(i);
                }
                endInsertRows();
            } else {
                m_segments = nextSegments;
            }
            if (tailModified) {
                const QModelIndex tailIdx = index(oldSegCount - 1);
                emit dataChanged(tailIdx, tailIdx, {EndSecRole, TextRole});
            }

            m_subtitleCues.clear();
            SubtitleCue cue;
            bool hasCue = false;
            double lastEnd = 0.0;
            auto flushCue = [&]() {
                if (!hasCue) return;
                cue.text = cue.text.trimmed();
                if (!cue.text.isEmpty()) {
                    if (cue.endSec <= cue.startSec) cue.endSec = cue.startSec + 0.4;
                    m_subtitleCues.append(std::move(cue));
                }
                cue = SubtitleCue{};
                hasCue = false;
            };
            for (const LibreConnect::TranscriptWord &w : m_words) {
                const QString tok = w.text.trimmed();
                if (tok.isEmpty()) continue;
                const double s = (std::isfinite(w.startSec) && w.startSec >= 0.0) ? w.startSec : 0.0;
                const double e = (std::isfinite(w.endSec) && w.endSec >= s) ? w.endSec : (s + 0.25);
                if (hasCue && (w.paragraphBreak || (s - lastEnd) >= 1.0 || (e - cue.startSec) >= 5.5
                               || (cue.text.size() + tok.size() + 1) > 84)) {
                    flushCue();
                }
                if (!hasCue) {
                    cue.startSec = s; cue.endSec = e; cue.text = tok; hasCue = true;
                } else {
                    cue.text.append(QLatin1Char(' ')); cue.text.append(tok); cue.endSec = (std::max)(cue.endSec, e);
                }
                lastEnd = e;
                const QChar lastCh = tok.at(tok.size() - 1);
                if ((lastCh == QLatin1Char('.') || lastCh == QLatin1Char('?') || lastCh == QLatin1Char('!')
                     || lastCh == QChar(0x061F) || lastCh == QChar(0x061B)) && cue.text.size() >= 24) {
                    flushCue();
                }
            }
            flushCue();

            recomputeActiveState();
            emit countChanged();
            return;
        }
    }

    rebuildSegmentsAndCues();
}

void TranscriptModel::rebuildSegmentsAndCues()
{
    m_segments = LibreConnect::groupWordsIntoSegments(m_words);

    // Build compact 1-2 line subtitle cues from words for the floating player overlay.
    m_subtitleCues.clear();
    SubtitleCue cue;
    bool hasCue = false;
    double lastEnd = 0.0;
    auto flushCue = [&]() {
        if (!hasCue) {
            return;
        }
        cue.text = cue.text.trimmed();
        if (!cue.text.isEmpty()) {
            if (cue.endSec <= cue.startSec) {
                cue.endSec = cue.startSec + 0.4;
            }
            m_subtitleCues.append(std::move(cue));
        }
        cue = SubtitleCue{};
        hasCue = false;
    };

    for (const LibreConnect::TranscriptWord &w : m_words) {
        const QString tok = w.text.trimmed();
        if (tok.isEmpty()) {
            continue;
        }
        const double s = (std::isfinite(w.startSec) && w.startSec >= 0.0) ? w.startSec : 0.0;
        const double e = (std::isfinite(w.endSec) && w.endSec >= s) ? w.endSec : (s + 0.25);

        if (hasCue) {
            const bool breakNow = w.paragraphBreak
                || (s - lastEnd) >= 1.0
                || (e - cue.startSec) >= 5.5
                || (cue.text.size() + tok.size() + 1) > 84;
            if (breakNow) {
                flushCue();
            }
        }
        if (!hasCue) {
            cue.startSec = s;
            cue.endSec = e;
            cue.text = tok;
            hasCue = true;
        } else {
            cue.text.append(QLatin1Char(' '));
            cue.text.append(tok);
            cue.endSec = (std::max)(cue.endSec, e);
        }
        lastEnd = e;

        const QChar lastCh = tok.at(tok.size() - 1);
        if ((lastCh == QLatin1Char('.') || lastCh == QLatin1Char('?') || lastCh == QLatin1Char('!')
             || lastCh == QChar(0x061F) || lastCh == QChar(0x061B))
            && cue.text.size() >= 24) {
            flushCue();
        }
    }
    flushCue();

    rebuildFilter();
    recomputeActiveState();
    emit countChanged();
}

void TranscriptModel::rebuildFilter()
{
    beginResetModel();
    m_filteredIndices.clear();
    m_filteredIndices.reserve(m_segments.size());

    const QString normQuery = LibraryTranscriptSearchModel::normalizeForSearch(m_searchQuery);
    if (normQuery.isEmpty()) {
        for (int i = 0; i < static_cast<int>(m_segments.size()); ++i) {
            m_filteredIndices.append(i);
        }
    } else {
        for (int i = 0; i < static_cast<int>(m_segments.size()); ++i) {
            if (LibraryTranscriptSearchModel::normalizeForSearch(m_segments.at(i).text).contains(normQuery)) {
                m_filteredIndices.append(i);
            }
        }
    }
    endResetModel();
}

void TranscriptModel::updatePosition(double positionSec)
{
    if (!std::isfinite(positionSec) || positionSec < 0.0) {
        positionSec = -1.0;
    }
    m_currentPositionSec = positionSec;
    recomputeActiveState();
}

void TranscriptModel::recomputeActiveState()
{
    // 1) Find active segment using binary search on startSec.
    int newRawIdx = -1;
    if (m_currentPositionSec >= 0.0 && !m_segments.isEmpty()) {
        auto it = std::upper_bound(
            m_segments.cbegin(),
            m_segments.cend(),
            m_currentPositionSec,
            [](double pos, const LibreConnect::TranscriptSegment &seg) {
                return pos < seg.startSec;
            });
        if (it != m_segments.cbegin()) {
            const int candidate = static_cast<int>(std::distance(m_segments.cbegin(), it) - 1);
            if (m_currentPositionSec <= m_segments.at(candidate).endSec + 1.5) {
                newRawIdx = candidate;
            }
        }
    }

    int newFilteredIdx = -1;
    if (newRawIdx >= 0) {
        auto fit = std::lower_bound(m_filteredIndices.cbegin(), m_filteredIndices.cend(), newRawIdx);
        if (fit != m_filteredIndices.cend() && *fit == newRawIdx) {
            newFilteredIdx = static_cast<int>(std::distance(m_filteredIndices.cbegin(), fit));
        }
    }

    m_activeSegmentRawIndex = newRawIdx;
    if (newFilteredIdx != m_activeIndex) {
        const int oldIdx = m_activeIndex;
        m_activeIndex = newFilteredIdx;
        if (oldIdx >= 0 && oldIdx < static_cast<int>(m_filteredIndices.size())) {
            const QModelIndex mi = index(oldIdx);
            emit dataChanged(mi, mi, {IsActiveRole});
        }
        if (m_activeIndex >= 0 && m_activeIndex < static_cast<int>(m_filteredIndices.size())) {
            const QModelIndex mi = index(m_activeIndex);
            emit dataChanged(mi, mi, {IsActiveRole});
        }
        emit activeIndexChanged();
    }

    // 2) Find active subtitle cue using binary search.
    QString newSubText;
    if (m_currentPositionSec >= 0.0 && !m_subtitleCues.isEmpty()) {
        auto it = std::upper_bound(
            m_subtitleCues.cbegin(),
            m_subtitleCues.cend(),
            m_currentPositionSec,
            [](double pos, const SubtitleCue &c) {
                return pos < c.startSec;
            });
        if (it != m_subtitleCues.cbegin()) {
            const SubtitleCue &c = *(it - 1);
            if (m_currentPositionSec <= c.endSec + 0.35) {
                newSubText = c.text;
            }
        }
    }

    if (newSubText != m_activeSubtitleText) {
        m_activeSubtitleText = newSubText;
        emit activeSubtitleTextChanged();
    }
}

QString TranscriptModel::fullPlainText() const
{
    if (m_segments.isEmpty()) {
        return {};
    }
    QString out;
    for (qsizetype i = 0; i < m_segments.size(); ++i) {
        const LibreConnect::TranscriptSegment &seg = m_segments.at(i);
        if (i > 0) {
            out.append(seg.paragraphStart ? QStringLiteral("\n\n") : QStringLiteral(" "));
        }
        out.append(seg.text);
    }
    return out;
}

QUrl TranscriptModel::suggestExportFolderUrl(TimelineEngine *timeline) const
{
    const QString archivePath = (timeline && timeline->loaded()) ? timeline->archivePath() : QString();
    const QString dirPath = LibreConnect::resolveExportDirectory(
        archivePath, QString(), LibreConnect::ExportCategory::Study, false);
    return QUrl::fromLocalFile(dirPath);
}

QUrl TranscriptModel::suggestExportFileUrl(TimelineEngine *timeline,
                                           const QString &extensionWithDot,
                                           const QString &nameTag) const
{
    const QString dirPath = suggestExportFolderUrl(timeline).toLocalFile();
    QString baseName = QStringLiteral("libreconnect_transcript");
    if (timeline && timeline->loaded()) {
        const QFileInfo zipInfo(timeline->archivePath());
        const QString stem = zipInfo.completeBaseName().trimmed();
        if (!stem.isEmpty()) {
            baseName = stem;
        }
    }
    const QString fileName = ensureFileExtension(baseName + nameTag, extensionWithDot);
    return QUrl::fromLocalFile(QDir::cleanPath(QDir(dirPath).filePath(fileName)));
}

bool TranscriptModel::exportSrt(const QString &pathOrUrl, double totalDuration) const
{
    const QString localPath = ensureFileExtension(toLocalFilePath(pathOrUrl), QStringLiteral(".srt"));
    if (localPath.isEmpty() || m_words.isEmpty()) {
        return false;
    }
    QDir().mkpath(QFileInfo(localPath).absolutePath());
    return LibreConnect::writeSpeechSrtFile(m_words, totalDuration, localPath);
}

bool TranscriptModel::exportPlainText(const QString &pathOrUrl) const
{
    const QString localPath = ensureFileExtension(toLocalFilePath(pathOrUrl), QStringLiteral(".txt"));
    const QString text = fullPlainText();
    if (localPath.isEmpty() || text.isEmpty()) {
        return false;
    }

    QDir().mkpath(QFileInfo(localPath).absolutePath());
    QSaveFile file(localPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << text << '\n';
    out.flush();
    if (out.status() != QTextStream::Ok) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QString TranscriptModel::formatTimestamp(double sec)
{
    const qint64 totalSec = (std::isfinite(sec) && sec > 0.0) ? static_cast<qint64>(std::floor(sec)) : 0;
    const qint64 h = totalSec / 3600;
    const qint64 m = (totalSec / 60) % 60;
    const qint64 s = totalSec % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

QString TranscriptModel::toLocalFilePath(const QString &pathOrUrl)
{
    const QString trimmed = pathOrUrl.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (trimmed.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
        return QUrl(trimmed).toLocalFile();
    }
    return trimmed;
}

QString TranscriptModel::ensureFileExtension(const QString &localPath, const QString &extensionWithDot)
{
    const QString trimmed = localPath.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    QString ext = extensionWithDot.trimmed();
    if (ext.isEmpty()) {
        return trimmed;
    }
    if (!ext.startsWith(QLatin1Char('.'))) {
        ext.prepend(QLatin1Char('.'));
    }
    if (trimmed.endsWith(ext, Qt::CaseInsensitive)) {
        return trimmed;
    }
    return trimmed + ext;
}

bool TranscriptModel::copyToClipboard(const QString &text) const
{
    if (text.isEmpty()) {
        return false;
    }
    QClipboard *cb = QGuiApplication::clipboard();
    if (!cb) {
        return false;
    }
    cb->setText(text, QClipboard::Clipboard);
    return true;
}

namespace {

QVector<LibreConnect::DeckSlide> resolveStudyAlignmentSlides(TimelineEngine *timeline,
                                                             AppSettings *appSettings,
                                                             DeckPdfExporter *deckExporter)
{
    if (!timeline) {
        return {};
    }
    const QString archivePath = timeline->archivePath();
    if (deckExporter && !archivePath.isEmpty()) {
        QVector<LibreConnect::DeckSlide> exportedOrScanned = deckExporter->slidesForStudyAlignment(archivePath);
        if (!exportedOrScanned.isEmpty()) {
            return exportedOrScanned;
        }
    }

    const bool hasNativeWhiteboard = timeline->whiteboardEngine() && timeline->whiteboardEngine()->hasContent();
    const QVariantList bookmarks = (appSettings && !archivePath.isEmpty())
                                       ? appSettings->loadBookmarks(archivePath)
                                       : QVariantList{};
    if (!hasNativeWhiteboard && bookmarks.isEmpty()) {
        return {};
    }

    LibreConnect::WhiteboardExportSnapshot snap;
    if (hasNativeWhiteboard) {
        snap = timeline->whiteboardEngine()->createExportSnapshot();
    }
    const auto mode = hasNativeWhiteboard
                          ? (bookmarks.isEmpty() ? LibreConnect::DeckExportSourceMode::NativeSlides
                                                 : LibreConnect::DeckExportSourceMode::Combined)
                          : LibreConnect::DeckExportSourceMode::Bookmarks;
    return LibreConnect::collectDeckSlides(
        snap,
        bookmarks,
        timeline->totalDuration(),
        timeline->hasScreenshare(),
        mode);
}

LibreConnect::StudyExportInput buildStudyExportInput(const QVector<LibreConnect::TranscriptSegment> &segments,
                                                     TimelineEngine *timeline,
                                                     bool includeTimestamps,
                                                     bool includeChat,
                                                     const QString &language,
                                                     AppSettings *appSettings,
                                                     DeckPdfExporter *deckExporter,
                                                     bool groupBySlides)
{
    LibreConnect::StudyExportInput input;
    input.segments = segments;
    input.includeTimestamps = includeTimestamps;
    input.includeChat = includeChat;
    input.groupBySlides = groupBySlides;
    input.language = language;
    if (timeline) {
        input.classTitle = timeline->archiveName();
        input.totalDurationSec = timeline->totalDuration();
        if (includeChat && timeline->chatModel()) {
            input.chatMessages = timeline->chatModel()->messages();
        }
        if (groupBySlides) {
            input.slides = resolveStudyAlignmentSlides(timeline, appSettings, deckExporter);
            if (!input.slides.isEmpty()
                && deckExporter
                && deckExporter->completed()
                && deckExporter->lastExportedArchivePath() == timeline->archivePath()
                && !deckExporter->outputFilePath().isEmpty()
                && QFileInfo::exists(deckExporter->outputFilePath())) {
                input.companionPdfFileName = QFileInfo(deckExporter->outputFilePath()).fileName();
            }
        }
    }
    return input;
}

} // namespace

int TranscriptModel::countAlignmentSlides(TimelineEngine *timeline,
                                          AppSettings *appSettings,
                                          DeckPdfExporter *deckExporter) const
{
    return static_cast<int>(resolveStudyAlignmentSlides(timeline, appSettings, deckExporter).size());
}

QString TranscriptModel::formatStudyMarkdown(TimelineEngine *timeline,
                                             bool includeTimestamps,
                                             bool includeChat,
                                             const QString &language,
                                             AppSettings *appSettings,
                                             DeckPdfExporter *deckExporter,
                                             bool groupBySlides) const
{
    const LibreConnect::StudyExportInput input = buildStudyExportInput(
        m_segments, timeline, includeTimestamps, includeChat, language, appSettings, deckExporter, groupBySlides);
    return LibreConnect::formatStudyMarkdown(input);
}

bool TranscriptModel::exportMarkdown(const QString &pathOrUrl,
                                     TimelineEngine *timeline,
                                     bool includeTimestamps,
                                     bool includeChat,
                                     const QString &language,
                                     AppSettings *appSettings,
                                     DeckPdfExporter *deckExporter,
                                     bool groupBySlides) const
{
    const QString localPath = ensureFileExtension(toLocalFilePath(pathOrUrl), QStringLiteral(".md"));
    if (localPath.isEmpty()) {
        return false;
    }
    const QString content = formatStudyMarkdown(
        timeline, includeTimestamps, includeChat, language, appSettings, deckExporter, groupBySlides);
    if (content.isEmpty()) {
        return false;
    }
    QDir().mkpath(QFileInfo(localPath).absolutePath());
    QSaveFile file(localPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << content;
    out.flush();
    if (out.status() != QTextStream::Ok) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QString TranscriptModel::buildAiPrompt(const QString &presetId,
                                       TimelineEngine *timeline,
                                       bool includeTimestamps,
                                       bool includeChat,
                                       const QString &language,
                                       AppSettings *appSettings,
                                       DeckPdfExporter *deckExporter,
                                       bool groupBySlides) const
{
    const LibreConnect::StudyExportInput input = buildStudyExportInput(
        m_segments, timeline, includeTimestamps, includeChat, language, appSettings, deckExporter, groupBySlides);
    return LibreConnect::buildAiStudyPrompt(presetId, input);
}

bool TranscriptModel::copyAiPrompt(const QString &presetId,
                                   TimelineEngine *timeline,
                                   bool includeTimestamps,
                                   bool includeChat,
                                   const QString &language,
                                   AppSettings *appSettings,
                                   DeckPdfExporter *deckExporter,
                                   bool groupBySlides) const
{
    const QString prompt = buildAiPrompt(
        presetId, timeline, includeTimestamps, includeChat, language, appSettings, deckExporter, groupBySlides);
    return copyToClipboard(prompt);
}

QVariantMap TranscriptModel::dispatchAiPrompt(const QString &promptId,
                                              TimelineEngine *timeline,
                                              AiPromptStore *promptStore,
                                              bool includeTimestamps,
                                              bool includeChat,
                                              const QString &uiLanguage,
                                              AppSettings *appSettings,
                                              DeckPdfExporter *deckExporter,
                                              bool groupBySlides,
                                              bool forceClipboard) const
{
    QVariantMap result;
    result.insert(QStringLiteral("ok"), false);

    const QString effectiveLang = promptStore
        ? promptStore->resolveEffectiveLanguage(uiLanguage)
        : uiLanguage;
    const QString templateBody = promptStore
        ? promptStore->resolveTemplateBody(promptId, effectiveLang)
        : LibreConnect::defaultAiPromptTemplate(promptId, effectiveLang);

    const LibreConnect::StudyExportInput input = buildStudyExportInput(
        m_segments, timeline, includeTimestamps, includeChat, effectiveLang, appSettings, deckExporter, groupBySlides);
    const LibreConnect::RenderedPromptResult rendered = LibreConnect::renderAiPromptTemplate(templateBody, input);
    if (rendered.text.isEmpty()) {
        return result;
    }

    result.insert(QStringLiteral("charCount"), rendered.charCount);
    result.insert(QStringLiteral("wordCount"), rendered.wordCount);
    result.insert(QStringLiteral("estimatedTokens"), rendered.estimatedTokens);
    result.insert(QStringLiteral("effectiveLanguage"), effectiveLang);

    const int threshold = promptStore
        ? promptStore->autoFileThresholdChars()
        : AiPromptStore::kDefaultAutoFileThresholdChars;

    if (!forceClipboard && threshold > 0 && rendered.charCount > threshold) {
        const QString archivePath = (timeline && timeline->loaded()) ? timeline->archivePath() : QString();
        const QString studyDir = LibreConnect::resolveExportDirectory(
            archivePath, QString(), LibreConnect::ExportCategory::Study, true);
        QString baseName = QStringLiteral("libreconnect_session");
        if (!archivePath.isEmpty()) {
            const QString stem = QFileInfo(archivePath).completeBaseName().trimmed();
            if (!stem.isEmpty()) {
                baseName = stem;
            }
        }
        const QString targetPath = QDir::cleanPath(
            QDir(studyDir).filePath(baseName + QStringLiteral("_study_pack.md")));

        const QString studyMd = LibreConnect::formatStudyMarkdown(input);
        QSaveFile file(targetPath);
        if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream out(&file);
            out.setEncoding(QStringConverter::Utf8);
            out << studyMd;
            out.flush();
            if (out.status() == QTextStream::Ok && file.commit()) {
                const QString savedName = QFileInfo(targetPath).fileName();
                const QString companionPrompt = LibreConnect::buildFileAttachmentPrompt(
                    templateBody, input, savedName);
                const bool copied = copyToClipboard(companionPrompt);
                result.insert(QStringLiteral("ok"), copied);
                result.insert(QStringLiteral("mode"), QStringLiteral("file"));
                result.insert(QStringLiteral("savedFilePath"), targetPath);
                result.insert(QStringLiteral("savedFileName"), savedName);
                return result;
            }
            file.cancelWriting();
        }
    }

    const bool copied = copyToClipboard(rendered.text);
    result.insert(QStringLiteral("ok"), copied);
    result.insert(QStringLiteral("mode"), QStringLiteral("clipboard"));
    return result;
}

QVariantMap TranscriptModel::previewAiPrompt(const QString &templateBody,
                                             TimelineEngine *timeline,
                                             bool includeTimestamps,
                                             bool includeChat,
                                             const QString &effectiveLanguage,
                                             AppSettings *appSettings,
                                             DeckPdfExporter *deckExporter,
                                             bool groupBySlides) const
{
    QVariantMap out;
    LibreConnect::StudyExportInput input;
    bool usingSample = false;

    if (!m_segments.isEmpty()) {
        input = buildStudyExportInput(
            m_segments, timeline, includeTimestamps, includeChat, effectiveLanguage, appSettings, deckExporter, groupBySlides);
    } else {
        usingSample = true;
        const bool en = effectiveLanguage.trimmed().toLower().startsWith(QLatin1String("en"));
        input.language = en ? QStringLiteral("en") : QStringLiteral("fa");
        input.classTitle = en ? QStringLiteral("Signals & Systems — Lecture 07")
                              : QStringLiteral("سیگنال‌ها و سیستم‌ها — جلسه ۷");
        input.totalDurationSec = 4820.0;
        input.includeTimestamps = includeTimestamps;
        input.includeChat = includeChat;
        input.groupBySlides = groupBySlides;
        input.segments = {
            {12.0, 28.0, en ? QStringLiteral("Today we analyze the frequency response and Bode plot of a first-order low-pass filter.")
                            : QStringLiteral("امروز پاسخ فرکانسی و نمودار بد فیلتر پایین‌گذر مرتبه اول را تحلیل می‌کنیم."), true},
            {45.0, 62.0, en ? QStringLiteral("Notice that at the cutoff frequency omega_c, the magnitude drops by 3 dB and phase is minus 45 degrees.")
                            : QStringLiteral("دقت کنید در فرکانس قطع امگا سی، اندازه ۳ دسی‌بل افت می‌کند و فاز منفی ۴۵ درجه است."), false}
        };
        LibreConnect::ChatEntry sampleChat;
        sampleChat.recordingTimeSec = 50.0;
        sampleChat.sender = QStringLiteral("Sara");
        sampleChat.text = en ? QStringLiteral("Is this Bode slope approximation on the midterm?")
                             : QStringLiteral("استاد این تقریب شیب نمودار بد تو میان‌ترم میاد؟");
        input.chatMessages = {sampleChat};
        LibreConnect::DeckSlide s1;
        s1.startSec = 10.0;
        s1.endSec = 65.0;
        s1.title = en ? QStringLiteral("First-Order Low-Pass Filter") : QStringLiteral("فیلتر پایین‌گذر مرتبه اول");
        s1.hasCustomTitle = true;
        input.slides = {s1};
    }

    const LibreConnect::RenderedPromptResult rendered = LibreConnect::renderAiPromptTemplate(templateBody, input);
    out.insert(QStringLiteral("text"), rendered.text);
    out.insert(QStringLiteral("charCount"), rendered.charCount);
    out.insert(QStringLiteral("wordCount"), rendered.wordCount);
    out.insert(QStringLiteral("estimatedTokens"), rendered.estimatedTokens);
    out.insert(QStringLiteral("appendedFallback"), rendered.appendedFallbackMaterial);
    out.insert(QStringLiteral("usingSampleData"), usingSample);
    return out;
}

bool TranscriptModel::revealFileInManager(const QString &filePath) const
{
    return LibreConnect::revealInFileManager(filePath);
}
