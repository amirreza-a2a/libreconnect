#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QUrl>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include "SrtSubtitleWriter.h"

class AiPromptStore;
class AppSettings;
class DeckPdfExporter;
class TimelineEngine;
Q_MOC_INCLUDE("AiPromptStore.h")
Q_MOC_INCLUDE("AppSettings.h")
Q_MOC_INCLUDE("DeckPdfExporter.h")
Q_MOC_INCLUDE("TimelineEngine.h")

class TranscriptModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(int wordCount READ wordCount NOTIFY countChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeIndexChanged)
    Q_PROPERTY(QString activeSubtitleText READ activeSubtitleText NOTIFY activeSubtitleTextChanged)

public:
    enum Roles {
        StartSecRole = Qt::UserRole + 1,
        EndSecRole,
        TimestampTextRole,
        TextRole,
        ParagraphStartRole,
        IsActiveRole
    };

    explicit TranscriptModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_filteredIndices.size()); }
    int totalCount() const { return static_cast<int>(m_segments.size()); }
    int wordCount() const { return static_cast<int>(m_words.size()); }

    QString searchQuery() const { return m_searchQuery; }
    void setSearchQuery(const QString &query);

    int activeIndex() const { return m_activeIndex; }
    QString activeSubtitleText() const { return m_activeSubtitleText; }

    void clear();
    void setWords(const QVector<LibreConnect::TranscriptWord> &words);
    void appendWords(const QVector<LibreConnect::TranscriptWord> &words);
    const QVector<LibreConnect::TranscriptWord> &words() const { return m_words; }
    const QVector<LibreConnect::TranscriptSegment> &segments() const { return m_segments; }

    Q_INVOKABLE void updatePosition(double positionSec);
    Q_INVOKABLE QString fullPlainText() const;
    Q_INVOKABLE QUrl suggestExportFolderUrl(TimelineEngine *timeline) const;
    Q_INVOKABLE QUrl suggestExportFileUrl(TimelineEngine *timeline,
                                          const QString &extensionWithDot,
                                          const QString &nameTag = QString()) const;
    Q_INVOKABLE bool exportSrt(const QString &pathOrUrl, double totalDuration = 0.0) const;
    Q_INVOKABLE bool exportPlainText(const QString &pathOrUrl) const;
    Q_INVOKABLE int countAlignmentSlides(TimelineEngine *timeline,
                                         AppSettings *appSettings = nullptr,
                                         DeckPdfExporter *deckExporter = nullptr) const;
    Q_INVOKABLE QString formatStudyMarkdown(TimelineEngine *timeline,
                                            bool includeTimestamps = true,
                                            bool includeChat = true,
                                            const QString &language = QStringLiteral("fa"),
                                            AppSettings *appSettings = nullptr,
                                            DeckPdfExporter *deckExporter = nullptr,
                                            bool groupBySlides = true) const;
    Q_INVOKABLE bool exportMarkdown(const QString &pathOrUrl,
                                    TimelineEngine *timeline,
                                    bool includeTimestamps = true,
                                    bool includeChat = true,
                                    const QString &language = QStringLiteral("fa"),
                                    AppSettings *appSettings = nullptr,
                                    DeckPdfExporter *deckExporter = nullptr,
                                    bool groupBySlides = true) const;
    Q_INVOKABLE QString buildAiPrompt(const QString &presetId,
                                      TimelineEngine *timeline,
                                      bool includeTimestamps = true,
                                      bool includeChat = true,
                                      const QString &language = QStringLiteral("fa"),
                                      AppSettings *appSettings = nullptr,
                                      DeckPdfExporter *deckExporter = nullptr,
                                      bool groupBySlides = true) const;
    Q_INVOKABLE bool copyAiPrompt(const QString &presetId,
                                  TimelineEngine *timeline,
                                  bool includeTimestamps = true,
                                  bool includeChat = true,
                                  const QString &language = QStringLiteral("fa"),
                                  AppSettings *appSettings = nullptr,
                                  DeckPdfExporter *deckExporter = nullptr,
                                  bool groupBySlides = true) const;
    Q_INVOKABLE QVariantMap dispatchAiPrompt(const QString &promptId,
                                             TimelineEngine *timeline,
                                             AiPromptStore *promptStore,
                                             bool includeTimestamps = true,
                                             bool includeChat = true,
                                             const QString &uiLanguage = QStringLiteral("fa"),
                                             AppSettings *appSettings = nullptr,
                                             DeckPdfExporter *deckExporter = nullptr,
                                             bool groupBySlides = true,
                                             bool forceClipboard = false) const;
    Q_INVOKABLE QVariantMap previewAiPrompt(const QString &templateBody,
                                            TimelineEngine *timeline,
                                            bool includeTimestamps = true,
                                            bool includeChat = true,
                                            const QString &effectiveLanguage = QStringLiteral("fa"),
                                            AppSettings *appSettings = nullptr,
                                            DeckPdfExporter *deckExporter = nullptr,
                                            bool groupBySlides = true) const;
    Q_INVOKABLE bool revealFileInManager(const QString &filePath) const;
    Q_INVOKABLE bool copyToClipboard(const QString &text) const;

signals:
    void countChanged();
    void searchQueryChanged();
    void activeIndexChanged();
    void activeSubtitleTextChanged();

private:
    struct SubtitleCue {
        double startSec = 0.0;
        double endSec = 0.0;
        QString text;
    };

    void rebuildSegmentsAndCues();
    void rebuildFilter();
    void recomputeActiveState();
    static QString formatTimestamp(double sec);
    static QString toLocalFilePath(const QString &pathOrUrl);
    static QString ensureFileExtension(const QString &localPath, const QString &extensionWithDot);

    QVector<LibreConnect::TranscriptWord> m_words;
    QVector<LibreConnect::TranscriptSegment> m_segments;
    QVector<SubtitleCue> m_subtitleCues;
    QVector<int> m_filteredIndices;

    QString m_searchQuery;
    double m_currentPositionSec = -1.0;
    int m_activeSegmentRawIndex = -1;
    int m_activeIndex = -1;
    QString m_activeSubtitleText;
};
