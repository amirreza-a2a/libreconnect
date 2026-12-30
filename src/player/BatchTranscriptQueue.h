#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>

class LibraryModel;
class TimelineEngine;
class TinyAsrManager;
class TranscriptEngine;
Q_MOC_INCLUDE("LibraryModel.h")
Q_MOC_INCLUDE("TinyAsrManager.h")

class BatchTranscriptQueue : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY stateChanged)
    Q_PROPERTY(int completedCount READ completedCount NOTIFY stateChanged)
    Q_PROPERTY(int skippedCount READ skippedCount NOTIFY stateChanged)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY stateChanged)
    Q_PROPERTY(int remainingCount READ remainingCount NOTIFY stateChanged)
    Q_PROPERTY(double overallProgress READ overallProgress NOTIFY progressChanged)
    Q_PROPERTY(double currentItemProgress READ currentItemProgress NOTIFY progressChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY progressChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)

public:
    enum ItemStatus {
        Pending = 0,
        Running = 1,
        Completed = 2,
        Skipped = 3,
        Failed = 4,
        Cancelled = 5
    };
    Q_ENUM(ItemStatus)

    enum Roles {
        FilePathRole = Qt::UserRole + 1,
        TitleRole,
        StatusRole,
        ProgressRole,
        ErrorRole
    };

    struct QueueItem {
        QString filePath;
        QString title;
        ItemStatus status = Pending;
        double progress = 0.0;
        QString error;
    };

    using ProgressCallback = std::function<void(double)>;
    using FinishCallback = std::function<void(bool ok, const QString &error)>;
    using TestRunner = std::function<void(const QString &filePath,
                                          const QString &modelId,
                                          ProgressCallback onProgress,
                                          FinishCallback onFinished)>;

    explicit BatchTranscriptQueue(QObject *parent = nullptr);
    ~BatchTranscriptQueue() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool running() const { return m_running; }
    int totalCount() const { return static_cast<int>(m_items.size()); }
    int completedCount() const { return m_completedCount; }
    int skippedCount() const { return m_skippedCount; }
    int failedCount() const { return m_failedCount; }
    int remainingCount() const;
    double overallProgress() const;
    double currentItemProgress() const;
    QString currentTitle() const;
    QString statusText() const { return m_statusText; }
    QString errorMessage() const { return m_errorMessage; }

    Q_INVOKABLE int enqueueSessions(const QStringList &filePaths,
                                    TinyAsrManager *asrManager,
                                    const QString &modelId = QString());
    Q_INVOKABLE int enqueueCourse(LibraryModel *libraryModel,
                                  const QString &courseName,
                                  TinyAsrManager *asrManager,
                                  const QString &modelId = QString());
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearFinished();

    void setOverrideCacheDirForTest(const QString &cacheDir);
    void setRunnerForTest(TestRunner runner, std::function<void()> onCancel = {});

signals:
    void stateChanged();
    void progressChanged();
    void sessionTranscribed(const QString &filePath, const QString &modelId);
    void queueFinished(int completed, int skipped, int failed);
    void queueCancelled();

private:
    void ensureHeadlessEngines();
    void startNext();
    void finishActiveItem(quint64 stepGen, bool ok, const QString &error);
    void updateStatusText();

    QVector<QueueItem> m_items;
    QPointer<TinyAsrManager> m_asrManager;
    std::unique_ptr<TimelineEngine> m_headlessTimeline;
    std::unique_ptr<TranscriptEngine> m_headlessTranscript;

    TestRunner m_testRunner;
    std::function<void()> m_testCancel;
    QString m_overrideCacheDir;
    QString m_activeModelId = QStringLiteral("en-fa");

    quint64 m_stepGeneration = 0;
    int m_currentIndex = -1;
    bool m_running = false;
    int m_completedCount = 0;
    int m_skippedCount = 0;
    int m_failedCount = 0;
    QString m_statusText;
    QString m_errorMessage;
};
