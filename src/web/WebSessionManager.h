#pragma once

#include "RecordingQueueModel.h"

#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <memory>

class QWebEngineDownloadRequest;
class QQuickWebEngineProfile;

class WebSessionManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString serverBaseUrl READ serverBaseUrl WRITE setServerBaseUrl NOTIFY serverBaseUrlChanged)
    Q_PROPERTY(QString downloadsDir READ downloadsDir WRITE setDownloadsDir NOTIFY downloadsDirChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY downloadStateChanged)
    Q_PROPERTY(QString downloadFileName READ downloadFileName NOTIFY downloadStateChanged)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY downloadStateChanged)
    Q_PROPERTY(QString downloadStatusText READ downloadStatusText NOTIFY downloadStateChanged)
    Q_PROPERTY(QString lastDownloadedZipPath READ lastDownloadedZipPath NOTIFY downloadStateChanged)
    Q_PROPERTY(QString lastDownloadedZipName READ lastDownloadedZipName NOTIFY downloadStateChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int cookieCount READ cookieCount NOTIFY cookieCountChanged)
    Q_PROPERTY(RecordingQueueModel *recordingQueue READ recordingQueue CONSTANT)

public:
    explicit WebSessionManager(QObject *parent = nullptr);
    ~WebSessionManager() override;

    QString serverBaseUrl() const { return m_serverBaseUrl; }
    void setServerBaseUrl(const QString &url);

    QString downloadsDir() const { return m_downloadsDir; }
    void setDownloadsDir(const QString &dirPathOrUrl);

    bool downloading() const { return m_downloading; }
    QString downloadFileName() const { return m_downloadFileName; }
    double downloadProgress() const { return m_downloadProgress; }
    QString downloadStatusText() const { return m_downloadStatusText; }
    QString lastDownloadedZipPath() const { return m_lastDownloadedZipPath; }
    QString lastDownloadedZipName() const { return m_lastDownloadedZipName; }
    QString lastError() const { return m_lastError; }
    int cookieCount() const { return m_cookieCount; }
    RecordingQueueModel *recordingQueue() { return &m_recordingQueue; }

    Q_INVOKABLE bool saveServerBaseUrl(const QString &url);
    Q_INVOKABLE void attachProfile(QObject *profileObj);
    Q_INVOKABLE void handleWebDownload(QObject *downloadObj);
    Q_INVOKABLE void noteVisitedUrl(const QUrl &url);
    Q_INVOKABLE void downloadPdfFromServer(const QString &serverBaseUrl,
                                           const QString &relativeDownloadUrl,
                                           const QString &fileName,
                                           int targetCtId);
    Q_INVOKABLE void downloadRecordingZip(const QString &recordingUrl, const QString &titleHint = QString());
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void clearLastError();
    Q_INVOKABLE void resetDownloadsDir();
    Q_INVOKABLE void clearSessionCookies();

signals:
    void serverBaseUrlChanged();
    void downloadsDirChanged();
    void downloadStateChanged();
    void lastErrorChanged();
    void cookieCountChanged();
    void zipDownloadCompleted(const QString &filePath);
    void pdfDownloadCompleted(const QString &filePath, int targetCtId);
    void pdfDownloadNeedsLogin(const QString &message);

private:
    static QString defaultDownloadsDir();
    static QString formatBytes(qint64 bytes);
    static QString normalizeServerBaseUrl(const QString &raw);
    void cleanupActiveZipFile(bool deletePartFile);

    QNetworkAccessManager m_nam;
    QNetworkCookieJar *m_cookieJar = nullptr;
    RecordingQueueModel m_recordingQueue;
    QPointer<QQuickWebEngineProfile> m_profile;
    QPointer<QNetworkReply> m_activeReply;
    QPointer<QWebEngineDownloadRequest> m_activeWebDownload;

    std::unique_ptr<QFile> m_activeZipFile;
    QString m_activeZipPartPath;
    bool m_zipMagicChecked = false;
    bool m_zipMagicValid = false;
    QByteArray m_zipMagicBuf;

    QString m_serverBaseUrl;
    QString m_downloadsDir;
    bool m_downloading = false;
    QString m_downloadFileName;
    double m_downloadProgress = 0.0;
    QString m_downloadStatusText;
    QString m_lastDownloadedZipPath;
    QString m_lastDownloadedZipName;
    QString m_lastError;
    int m_cookieCount = 0;
};
