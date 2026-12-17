#pragma once

#include "RecordingQueueModel.h"

#include <QHash>
#include <QList>
#include <QPair>
#include <QNetworkAccessManager>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>

class QWebEngineDownloadRequest;
class QQuickWebEngineProfile;

class WebSessionManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString serverBaseUrl READ serverBaseUrl WRITE setServerBaseUrl NOTIFY serverBaseUrlChanged)
    Q_PROPERTY(QString activeHost READ activeHost NOTIFY serverBaseUrlChanged)
    Q_PROPERTY(QVariantList serverProfiles READ serverProfiles NOTIFY serverProfilesChanged)
    Q_PROPERTY(QString downloadsDir READ downloadsDir WRITE setDownloadsDir NOTIFY downloadsDirChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY downloadStateChanged)
    Q_PROPERTY(QString downloadFileName READ downloadFileName NOTIFY downloadStateChanged)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY downloadStateChanged)
    Q_PROPERTY(QString downloadStatusText READ downloadStatusText NOTIFY downloadStateChanged)
    Q_PROPERTY(QString lastDownloadedZipPath READ lastDownloadedZipPath NOTIFY downloadStateChanged)
    Q_PROPERTY(QString lastDownloadedZipName READ lastDownloadedZipName NOTIFY downloadStateChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int cookieCount READ cookieCount NOTIFY cookieCountChanged)
    Q_PROPERTY(int activeHostCookieCount READ activeHostCookieCount NOTIFY cookieCountChanged)
    Q_PROPERTY(RecordingQueueModel *recordingQueue READ recordingQueue CONSTANT)

public:
    explicit WebSessionManager(QObject *parent = nullptr);
    ~WebSessionManager() override;

    QString serverBaseUrl() const { return m_serverBaseUrl; }
    void setServerBaseUrl(const QString &url);

    QString activeHost() const;
    QVariantList serverProfiles() const { return m_serverProfiles; }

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
    int activeHostCookieCount() const;
    RecordingQueueModel *recordingQueue() { return &m_recordingQueue; }

    Q_INVOKABLE bool saveServerBaseUrl(const QString &url);
    Q_INVOKABLE bool addServerProfile(const QString &name, const QString &url);
    Q_INVOKABLE bool removeServerProfile(int index);
    Q_INVOKABLE bool selectServerProfile(int index);
    Q_INVOKABLE QVariantMap resolveAndPrepareUrl(const QString &rawUrl);
    Q_INVOKABLE int cookieCountForHost(const QString &hostOrUrl) const;
    Q_INVOKABLE bool hasBreezeSessionForHost(const QString &hostOrUrl) const;
    QString breezeSessionForHost(const QString &hostOrUrl) const;
    QList<QNetworkCookie> cookiesForHost(const QString &hostOrUrl) const;
    QList<QNetworkCookie> allCookies() const;
    QByteArray cookieHeaderForHost(const QString &hostOrUrl) const;
    Q_INVOKABLE void clearCookiesForHost(const QString &hostOrUrl);

    static QUrl resolvePdfDownloadUrl(const QString &serverBaseUrl,
                                      const QString &relativeOrAbsoluteUrl,
                                      QString *errorOut = nullptr);
    static bool extractPdfFromZipBytes(const QByteArray &zipBytes, QByteArray &pdfBytesOut);
    static bool isGenericPortalHost(const QString &hostOrUrl);
    bool isAdobeConnectServerUrl(const QUrl &url) const;
    Q_INVOKABLE bool isConfirmedAdobeHost(const QString &hostOrUrl) const;
    Q_INVOKABLE void confirmAdobeHost(const QString &hostOrUrl);
    QNetworkRequest buildPdfRequest(const QUrl &url, const QString &host) const;
    void injectCookieForTest(const QNetworkCookie &cookie) { trackCookieAdded(cookie); }

    Q_INVOKABLE void attachProfile(QObject *profileObj);
    Q_INVOKABLE void refreshCookiesFromProfile();
    void syncCookiesForHost(const QString &hostOrUrl, QObject *receiver, const std::function<void()> &callback);
    Q_INVOKABLE QString liveObserverScriptSource() const;
    Q_INVOKABLE void setWebEnginePdfBridgeReady(bool ready);
    Q_INVOKABLE bool tryHandleWebDownload(QObject *downloadObj);
    Q_INVOKABLE void notifyWebEnginePdfPageLoaded(int requestSerial,
                                                  const QUrl &pageUrl,
                                                  const QString &pageTitle,
                                                  const QString &bodyText);
    Q_INVOKABLE void notifyWebEnginePdfLoadFailed(int requestSerial,
                                                  const QUrl &pageUrl,
                                                  const QString &errorString);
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
    void serverProfilesChanged();
    void downloadsDirChanged();
    void downloadStateChanged();
    void lastErrorChanged();
    void cookieCountChanged();
    void zipDownloadCompleted(const QString &filePath);
    void pdfDownloadCompleted(const QString &filePath, int targetCtId);
    void pdfDownloadNeedsLogin(const QString &message);
    void webEnginePdfRequested(const QUrl &url, int requestSerial);
    void webEnginePdfCancelRequested();

private:
    static QString defaultDownloadsDir();
    static QString normalizeServerBaseUrl(const QString &raw);
    static QString normalizeHostKey(const QString &hostOrUrl);
    void loadServerProfiles();
    void saveServerProfiles();
    void trackCookieAdded(const QNetworkCookie &cookie);
    void trackCookieRemoved(const QNetworkCookie &cookie);
    void recomputeCookieCount();
    void cancelDownloadInternal(bool emitSignals);
    void cleanupActiveZipFile(bool cancelSave);
    void startZipDownloadAttempt(int zipSerial,
                                 const QList<QUrl> &candidates,
                                 int attemptIdx,
                                 const QString &host,
                                 const QString &finalPath,
                                 const QString &cleanName,
                                 const QString &recordingUrl);
    void failZipDownload(int httpStatus,
                         QNetworkReply::NetworkError netErr,
                         const QString &errStr,
                         const QString &finalUrl,
                         const QString &contentType,
                         const QByteArray &rawSnippet,
                         const QString &slug);
    void startPdfRequestAttempt(const QUrl &initialUrl,
                                const QString &host,
                                const QString &fileName,
                                int targetCtId,
                                int attemptStage,
                                int formHopsRemaining = 2,
                                const QByteArray &postBody = QByteArray(),
                                bool isPost = false);
    void startWebEnginePdfDownload(const QUrl &targetUrl,
                                   const QString &host,
                                   const QString &fileName,
                                   int targetCtId);
    static bool isLoginLikeHtml(int httpStatus, const QString &finalUrl, const QString &bodyLower);
    void failPdfDownload(int httpStatus,
                         QNetworkReply::NetworkError netErr,
                         const QString &errStr,
                         const QString &finalUrl,
                         const QString &contentType,
                         const QByteArray &rawData);
    void saveVerifiedPdfBytes(const QByteArray &pdfData, const QString &fileName, int targetCtId);

    QNetworkAccessManager m_nam;
    QNetworkCookieJar *m_cookieJar = nullptr;
    RecordingQueueModel m_recordingQueue;
    QPointer<QQuickWebEngineProfile> m_profile;
    QPointer<QNetworkReply> m_activeReply;
    QPointer<QWebEngineDownloadRequest> m_activeWebDownload;

    std::unique_ptr<QSaveFile> m_activeZipFile;
    bool m_zipMagicChecked = false;
    bool m_zipMagicValid = false;
    bool m_zipWriteError = false;
    QByteArray m_zipMagicBuf;

    QString m_serverBaseUrl;
    QVariantList m_serverProfiles;
    QSet<QString> m_confirmedAdobeHosts;
    QHash<QString, QList<QNetworkCookie>> m_cookiesByHost;
    QList<QPair<QNetworkCookie, QUrl>> m_pendingInjectedCookies;
    QString m_downloadsDir;
    bool m_downloading = false;
    QString m_downloadFileName;
    double m_downloadProgress = 0.0;
    QString m_downloadStatusText;
    QString m_lastDownloadedZipPath;
    QString m_lastDownloadedZipName;
    QString m_lastError;
    int m_cookieCount = 0;
    int m_pdfRequestSerial = 0;
    int m_zipRequestSerial = 0;
    bool m_webEnginePdfBridgeReady = false;
    bool m_webEnginePdfTried = false;
    bool m_webPdfPending = false;
    bool m_webPdfDownloadAccepted = false;
    int m_webPdfTargetCtId = -1;
    QString m_webPdfHost;
    QString m_webPdfFileName;
    QString m_pendingPdfOrigin;
    QString m_pendingPdfHost;
    std::unique_ptr<QTemporaryDir> m_webPdfTempDir;
};
