#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QtQml/qqmlregistration.h>

class QWebEngineDownloadRequest;

namespace LibreConnect {

struct RecordingItem {
    QString rowNumber;
    QString date;
    QString time;
    QString title;
    QString recordingUrl;
    QString slug;
    QString fileName;
    QString filePath;
    bool selected = false;
    bool existsOnDisk = false;
    QString status = QStringLiteral("pending"); // pending, queued, downloading, done, exists, error, cancelled
    double progress = 0.0;                      // [0..1] or -1 indeterminate
    QString statusText;
    bool retriedWithSso = false;
    QList<QUrl> downloadCandidates;
    int candidateIndex = 0;
};

} // namespace LibreConnect

class RecordingQueueModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("RecordingQueueModel is owned by WebSessionManager")

    Q_PROPERTY(QString courseName READ courseName NOTIFY metadataChanged)
    Q_PROPERTY(QString teacherName READ teacherName NOTIFY metadataChanged)
    Q_PROPERTY(QString semester READ semester NOTIFY metadataChanged)
    Q_PROPERTY(QString targetFolder READ targetFolder NOTIFY metadataChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY summaryChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY summaryChanged)
    Q_PROPERTY(int completedCount READ completedCount NOTIFY summaryChanged)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY summaryChanged)
    Q_PROPERTY(bool running READ running NOTIFY summaryChanged)
    Q_PROPERTY(double overallProgress READ overallProgress NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY summaryChanged)

public:
    enum Roles {
        RowNumberRole = Qt::UserRole + 1,
        DateRole,
        TimeRole,
        TitleRole,
        UrlRole,
        SlugRole,
        FileNameRole,
        FilePathRole,
        SelectedRole,
        ExistsOnDiskRole,
        StatusRole,
        ProgressRole,
        StatusTextRole
    };

    explicit RecordingQueueModel(QObject *parent = nullptr);
    ~RecordingQueueModel() override;

    void setBaseDownloadsDir(const QString &dir);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString courseName() const { return m_courseName; }
    QString teacherName() const { return m_teacherName; }
    QString semester() const { return m_semester; }
    QString targetFolder() const { return m_targetFolder; }
    int totalCount() const { return static_cast<int>(m_items.size()); }
    int selectedCount() const;
    int completedCount() const { return m_completedInBatch; }
    int failedCount() const;
    bool running() const { return m_running; }
    double overallProgress() const;
    QString summaryText() const { return m_summaryText; }

    Q_INVOKABLE void loadDetectedSessions(const QVariantMap &payload);
    Q_INVOKABLE void clearSessions();
    Q_INVOKABLE void toggleSelected(int index);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void selectNone();
    Q_INVOKABLE void selectNotDownloaded();
    Q_INVOKABLE void startSelectedDownloads();
    Q_INVOKABLE void retryFailed();
    Q_INVOKABLE void cancelAllDownloads();
    Q_INVOKABLE void openTargetFolder();
    Q_INVOKABLE bool tryHandleWebDownload(QObject *downloadObj);
    Q_INVOKABLE void notifyBrowserDownloadFailed(const QString &reason, bool htmlReturned);
    Q_INVOKABLE void notifyBrowserDownloadFailedDetailed(const QString &reason,
                                                         bool htmlReturned,
                                                         const QString &finalUrl,
                                                         const QString &bodySnippet);
    Q_INVOKABLE bool isRecordingUrl(const QString &urlStr) const;
    Q_INVOKABLE QString buildZipDownloadUrlString(const QString &recordingUrl) const;

    static QString sanitizeFileComponent(const QString &raw, const QString &fallback);
    static QString extractRecordingSlug(const QString &urlStr);
    static QUrl buildZipDownloadUrl(const QString &recordingUrl, const QString &fileName);

signals:
    void metadataChanged();
    void summaryChanged();
    void itemDownloadCompleted(const QString &filePath);
    void detectedRecordingUrl(const QString &recordingUrl);
    void browserDownloadRequested(const QString &downloadUrl,
                                  const QString &recordingUrl,
                                  const QString &portalOrigin,
                                  bool runSsoFirst);
    void browserTransferCancelled();

private:
    void cancelAllDownloadsInternal(bool emitSignals);
    void recomputePathsAndDiskStatus();
    void startNextInQueue();
    void beginItemDownload(int idx, bool runSsoFirst);
    void handleItemDownloadFailure(int idx,
                                   const QString &reason,
                                   bool htmlReturned,
                                   const QString &finalUrl,
                                   const QString &bodySnippet);
    void notifyRowChanged(int idx);

    QString m_baseDownloadsDir;
    QString m_courseName;
    QString m_teacherName;
    QString m_semester;
    QString m_portalOrigin;
    QString m_targetFolder;

    QVector<LibreConnect::RecordingItem> m_items;
    QVector<int> m_queue;
    int m_activeIndex = -1;
    bool m_running = false;
    bool m_waitingForWebDownload = false;
    int m_totalInBatch = 0;
    int m_completedInBatch = 0;
    QString m_summaryText;
    QString m_activePartPath;

    QPointer<QWebEngineDownloadRequest> m_activeWebDownload;
};
