#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QMutex>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QThread>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

class LibraryModel;
Q_MOC_INCLUDE("LibraryModel.h")

class LibraryTranscriptSearchModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(LibraryModel *libraryModel READ libraryModel WRITE setLibraryModel NOTIFY libraryModelChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    Q_PROPERTY(QString activeModelId READ activeModelId WRITE setActiveModelId NOTIFY activeModelIdChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY stateChanged)
    Q_PROPERTY(int count READ count NOTIFY resultsChanged)
    Q_PROPERTY(int matchedSessionCount READ matchedSessionCount NOTIFY resultsChanged)
    Q_PROPERTY(int indexedSessionCount READ indexedSessionCount NOTIFY stateChanged)

public:
    enum Roles {
        SessionTitleRole = Qt::UserRole + 1,
        CourseNameRole,
        FilePathRole,
        StartSecRole,
        EndSecRole,
        TimestampTextRole,
        SnippetRole,
        ModelIdRole,
        MatchCountInSessionRole
    };

    struct SearchHit {
        QString sessionTitle;
        QString courseName;
        QString filePath;
        double startSec = 0.0;
        double endSec = 0.0;
        QString timestampText;
        QString snippet;
        QString modelId;
        int matchCountInSession = 1;
    };

    struct IndexedSegment {
        double startSec = 0.0;
        double endSec = 0.0;
        QString text;
        QString normalizedText;
    };

    struct CachedTranscript {
        qint64 fileSize = 0;
        qint64 modifiedMs = 0;
        QString modelId;
        QVector<IndexedSegment> segments;
    };

    struct CacheStore {
        QMutex mutex;
        QHash<QString, CachedTranscript> entries;
    };

    explicit LibraryTranscriptSearchModel(QObject *parent = nullptr);
    ~LibraryTranscriptSearchModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    LibraryModel *libraryModel() const;
    void setLibraryModel(LibraryModel *model);

    QString searchQuery() const { return m_searchQuery; }
    void setSearchQuery(const QString &query);

    QString activeModelId() const { return m_activeModelId; }
    void setActiveModelId(const QString &modelId);

    bool searching() const { return m_searching; }
    int count() const { return static_cast<int>(m_hits.size()); }
    int matchedSessionCount() const { return m_matchedSessionCount; }
    int indexedSessionCount() const { return m_indexedSessionCount; }

    Q_INVOKABLE void searchNow();
    Q_INVOKABLE void invalidateCache();
    Q_INVOKABLE void clear();

    void setOverrideCacheDirForTest(const QString &cacheDir);

    static QString normalizeForSearch(const QString &text);
    static QString formatTimestamp(double sec);
    static QString buildSnippet(const QString &text, const QString &query, int maxChars = 110);

signals:
    void libraryModelChanged();
    void searchQueryChanged();
    void activeModelIdChanged();
    void stateChanged();
    void resultsChanged();

private:
    void scheduleSearch(bool immediate);
    void cancelWorker();

    QPointer<LibraryModel> m_libraryModel;
    QString m_searchQuery;
    QString m_activeModelId = QStringLiteral("en-fa");
    QString m_overrideCacheDir;

    QTimer m_debounceTimer;
    QThread *m_worker = nullptr;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_cancelToken;
    std::shared_ptr<CacheStore> m_cacheStore = std::make_shared<CacheStore>();
    quint64 m_searchGeneration = 0;

    bool m_searching = false;
    int m_matchedSessionCount = 0;
    int m_indexedSessionCount = 0;
    QVector<SearchHit> m_hits;
};
