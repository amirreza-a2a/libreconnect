#include "WebSessionManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkRequest>
#include <QSettings>
#include <QStandardPaths>
#include <QtWebEngineCore/QWebEngineCookieStore>
#include <QtWebEngineCore/QWebEngineDownloadRequest>
#include <QtWebEngineQuick/QQuickWebEngineProfile>

#include <algorithm>

QString WebSessionManager::defaultDownloadsDir()
{
    const QString dlBase = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return QDir(dlBase.isEmpty() ? QDir::homePath() : dlBase).filePath(QStringLiteral("LibreConnect"));
}

WebSessionManager::WebSessionManager(QObject *parent)
    : QObject(parent)
    , m_recordingQueue(&m_nam, this)
{
    m_cookieJar = new QNetworkCookieJar(&m_nam);
    m_nam.setCookieJar(m_cookieJar);

    QSettings settings;
    m_serverBaseUrl = settings.value(QStringLiteral("web/serverBaseUrl"),
                                     QStringLiteral("https://vc2.shirazu.ac.ir")).toString();

    const QString savedDlDir = settings.value(QStringLiteral("web/downloadsDir")).toString().trimmed();
    m_downloadsDir = savedDlDir.isEmpty() ? defaultDownloadsDir() : savedDlDir;
    QDir().mkpath(m_downloadsDir);
    m_recordingQueue.setBaseDownloadsDir(m_downloadsDir);
}

WebSessionManager::~WebSessionManager()
{
    cancelDownload();
    m_recordingQueue.cancelAllDownloads();
}

QString WebSessionManager::normalizeServerBaseUrl(const QString &raw)
{
    QString s = raw.trimmed();
    if (s.isEmpty()) {
        return {};
    }
    if (!s.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) &&
        !s.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        s.prepend(QStringLiteral("https://"));
    }
    const QUrl u(s);
    if (!u.isValid() || u.host().isEmpty()) {
        return {};
    }
    QString origin = u.scheme() + QStringLiteral("://") + u.host();
    if (u.port() > 0) {
        origin += QStringLiteral(":%1").arg(u.port());
    }
    return origin;
}

bool WebSessionManager::saveServerBaseUrl(const QString &url)
{
    const QString norm = normalizeServerBaseUrl(url);
    if (norm.isEmpty()) {
        return false;
    }
    if (norm != m_serverBaseUrl) {
        m_serverBaseUrl = norm;
        QSettings settings;
        settings.setValue(QStringLiteral("web/serverBaseUrl"), m_serverBaseUrl);
        settings.sync();
        emit serverBaseUrlChanged();
    }
    return true;
}

void WebSessionManager::setServerBaseUrl(const QString &url)
{
    saveServerBaseUrl(url);
}

void WebSessionManager::setDownloadsDir(const QString &dirPathOrUrl)
{
    QString localPath = dirPathOrUrl.trimmed();
    if (localPath.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
        localPath = QUrl(localPath).toLocalFile();
    }
    if (localPath.isEmpty()) {
        return;
    }
    const QString clean = QDir::cleanPath(localPath);
    if (clean == m_downloadsDir) {
        return;
    }
    if (!QDir().mkpath(clean)) {
        return;
    }
    m_downloadsDir = clean;
    QSettings settings;
    settings.setValue(QStringLiteral("web/downloadsDir"), m_downloadsDir);
    settings.sync();
    m_recordingQueue.setBaseDownloadsDir(m_downloadsDir);
    emit downloadsDirChanged();
}

void WebSessionManager::resetDownloadsDir()
{
    const QString defDir = defaultDownloadsDir();
    QDir().mkpath(defDir);
    QSettings settings;
    settings.remove(QStringLiteral("web/downloadsDir"));
    settings.sync();
    if (m_downloadsDir != defDir) {
        m_downloadsDir = defDir;
        m_recordingQueue.setBaseDownloadsDir(m_downloadsDir);
        emit downloadsDirChanged();
    }
}

void WebSessionManager::clearSessionCookies()
{
    if (m_profile) {
        if (auto *store = m_profile->cookieStore()) {
            store->deleteAllCookies();
        }
    }
    m_cookieJar = new QNetworkCookieJar(&m_nam);
    m_nam.setCookieJar(m_cookieJar);
    if (m_cookieCount != 0) {
        m_cookieCount = 0;
        emit cookieCountChanged();
    }
}

void WebSessionManager::attachProfile(QObject *profileObj)
{
    auto *profile = qobject_cast<QQuickWebEngineProfile *>(profileObj);
    if (!profile || m_profile == profile) {
        return;
    }
    m_profile = profile;

    if (auto *store = profile->cookieStore()) {
        connect(store, &QWebEngineCookieStore::cookieAdded, this, [this](const QNetworkCookie &cookie) {
            QNetworkCookie c = cookie;
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
            if (m_cookieJar && m_cookieJar->insertCookie(c)) {
                ++m_cookieCount;
                emit cookieCountChanged();
            }
        });
        connect(store, &QWebEngineCookieStore::cookieRemoved, this, [this](const QNetworkCookie &cookie) {
            if (m_cookieJar && m_cookieJar->deleteCookie(cookie)) {
                m_cookieCount = std::max(0, m_cookieCount - 1);
                emit cookieCountChanged();
            }
        });
        store->loadAllCookies();
    }
}

void WebSessionManager::noteVisitedUrl(const QUrl &url)
{
    if (!url.isValid() || url.host().isEmpty()) {
        return;
    }
    const QString host = url.host().toLower();
    // Only auto-remember Adobe Connect hosts (not SESS portal) as the PDF/recording server base URL
    if (host.startsWith(QStringLiteral("vc")) ||
        host.contains(QStringLiteral("connect")) ||
        host.contains(QStringLiteral("adobe"))) {
        setServerBaseUrl(url.toString());
    }
}

QString WebSessionManager::formatBytes(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(QString::number(static_cast<double>(bytes) / 1024.0, 'f', 1));
    }
    return QStringLiteral("%1 MB").arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 2));
}

void WebSessionManager::cleanupActiveZipFile(bool deletePartFile)
{
    if (m_activeZipFile) {
        if (m_activeZipFile->isOpen()) {
            m_activeZipFile->close();
        }
        m_activeZipFile.reset();
    }
    if (deletePartFile && !m_activeZipPartPath.isEmpty()) {
        QFile::remove(m_activeZipPartPath);
    }
    m_activeZipPartPath.clear();
    m_zipMagicChecked = false;
    m_zipMagicValid = false;
    m_zipMagicBuf.clear();
}

void WebSessionManager::handleWebDownload(QObject *downloadObj)
{
    auto *dl = qobject_cast<QWebEngineDownloadRequest *>(downloadObj);
    if (!dl) {
        return;
    }

    QDir().mkpath(m_downloadsDir);
    dl->setDownloadDirectory(m_downloadsDir);

    m_activeWebDownload = dl;
    m_downloading = true;
    m_downloadFileName = dl->downloadFileName();
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("در حال دانلود %1...").arg(m_downloadFileName);
    m_lastError.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    auto updateProgress = [this, dl]() {
        if (m_activeWebDownload != dl) {
            return;
        }
        const qint64 rec = dl->receivedBytes();
        const qint64 tot = dl->totalBytes();
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دانلود %1 (%2 از %3)")
                                       .arg(m_downloadFileName, formatBytes(rec), formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دانلود %1 (%2)").arg(m_downloadFileName, formatBytes(rec));
        }
        emit downloadStateChanged();
    };

    connect(dl, &QWebEngineDownloadRequest::receivedBytesChanged, this, updateProgress);
    connect(dl, &QWebEngineDownloadRequest::totalBytesChanged, this, updateProgress);

    connect(dl, &QWebEngineDownloadRequest::stateChanged, this, [this, dl](QWebEngineDownloadRequest::DownloadState state) {
        if (state == QWebEngineDownloadRequest::DownloadCompleted) {
            const QString fileName = dl->downloadFileName();
            const QString fullPath = QDir(dl->downloadDirectory()).filePath(fileName);
            const bool isActive = (m_activeWebDownload == dl);
            if (isActive) {
                m_downloading = false;
                m_downloadProgress = 1.0;
                m_downloadStatusText = tr("دانلود %1 کامل شد").arg(fileName);
                m_activeWebDownload = nullptr;
            }
            if (fullPath.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive)) {
                m_lastDownloadedZipPath = fullPath;
                m_lastDownloadedZipName = fileName;
                emit downloadStateChanged();
                emit zipDownloadCompleted(fullPath);
            } else if (isActive) {
                emit downloadStateChanged();
            }
        } else if (state == QWebEngineDownloadRequest::DownloadCancelled ||
                   state == QWebEngineDownloadRequest::DownloadInterrupted) {
            if (m_activeWebDownload != dl) {
                return;
            }
            m_downloading = false;
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            if (state == QWebEngineDownloadRequest::DownloadInterrupted) {
                m_lastError = tr("دانلود %1 متوقف شد.").arg(dl->downloadFileName());
                emit lastErrorChanged();
            }
            m_activeWebDownload = nullptr;
            emit downloadStateChanged();
        }
    });

    dl->accept();
}

void WebSessionManager::downloadRecordingZip(const QString &recordingUrl, const QString &titleHint)
{
    const QString slug = RecordingQueueModel::extractRecordingSlug(recordingUrl);
    if (slug.isEmpty()) {
        m_lastError = tr("آدرس فعلی یک کلاس ضبط‌شدهٔ معتبر ادوبی کانکت نیست.");
        emit lastErrorChanged();
        return;
    }

    const QString cleanName = RecordingQueueModel::sanitizeFileComponent(titleHint, slug) + QStringLiteral(".zip");
    const QUrl dlUrl = RecordingQueueModel::buildZipDownloadUrl(recordingUrl, cleanName);
    if (!dlUrl.isValid()) {
        m_lastError = tr("ساخت لینک دانلود ZIP برای این جلسه ناموفق بود.");
        emit lastErrorChanged();
        return;
    }

    cancelDownload();
    QDir().mkpath(m_downloadsDir);

    const QString finalPath = QDir(m_downloadsDir).filePath(cleanName);
    m_activeZipPartPath = finalPath + QStringLiteral(".part");
    QFile::remove(m_activeZipPartPath);

    m_activeZipFile = std::make_unique<QFile>(m_activeZipPartPath);
    if (!m_activeZipFile->open(QIODevice::WriteOnly)) {
        m_activeZipFile.reset();
        m_lastError = tr("ساخت فایل در پوشهٔ %1 ناموفق بود.").arg(m_downloadsDir);
        emit lastErrorChanged();
        return;
    }

    m_downloading = true;
    m_downloadFileName = cleanName;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("در حال دانلود %1...").arg(cleanName);
    m_lastError.clear();
    m_zipMagicChecked = false;
    m_zipMagicValid = false;
    m_zipMagicBuf.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    QNetworkRequest req(dlUrl);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"));

    QNetworkReply *reply = m_nam.get(req);
    m_activeReply = reply;

    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (m_activeReply != reply || !m_activeZipFile) {
            return;
        }
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        if (!m_zipMagicChecked) {
            m_zipMagicBuf.append(chunk);
            if (m_zipMagicBuf.size() < 4) {
                return;
            }
            m_zipMagicChecked = true;
            m_zipMagicValid = m_zipMagicBuf.startsWith(QByteArray("\x50\x4B\x03\x04", 4));
            if (!m_zipMagicValid) {
                reply->abort();
                return;
            }
            m_activeZipFile->write(m_zipMagicBuf);
            m_zipMagicBuf.clear();
        } else {
            m_activeZipFile->write(chunk);
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [this, reply](qint64 rec, qint64 tot) {
        if (m_activeReply != reply) {
            return;
        }
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دانلود %1 (%2 از %3)")
                                       .arg(m_downloadFileName, formatBytes(rec), formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دانلود %1 (%2)").arg(m_downloadFileName, formatBytes(rec));
        }
        emit downloadStateChanged();
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, finalPath, cleanName]() {
        if (m_activeReply != reply) {
            reply->deleteLater();
            return;
        }

        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        if (m_activeZipFile && m_activeZipFile->isOpen() && m_zipMagicValid) {
            const QByteArray tail = reply->readAll();
            if (!tail.isEmpty()) {
                m_activeZipFile->write(tail);
            }
            m_activeZipFile->flush();
        }

        const bool invalidZip = (m_zipMagicChecked && !m_zipMagicValid) || (!m_zipMagicChecked && m_zipMagicBuf.size() < 4);
        const QString partPath = m_activeZipPartPath;

        m_activeReply = nullptr;
        m_downloading = false;
        reply->deleteLater();
        cleanupActiveZipFile(false);

        if (netErr == QNetworkReply::OperationCanceledError && !invalidZip) {
            QFile::remove(partPath);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            emit downloadStateChanged();
            return;
        }

        if (invalidZip || httpStatus == 401 || httpStatus == 403) {
            QFile::remove(partPath);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("سرور فایل ZIP معتبری برنگرداند. مطمئن شوید نشست کلاس فعال است.");
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        if (netErr != QNetworkReply::NoError || (httpStatus >= 400 && httpStatus > 0)) {
            QFile::remove(partPath);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("خطا در دانلود جلسه (کد %1).").arg(httpStatus > 0 ? QString::number(httpStatus) : errStr);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        QFile::remove(finalPath);
        if (!QFile::rename(partPath, finalPath)) {
            QFile::remove(partPath);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("ذخیرهٔ فایل ZIP در مسیر %1 ناموفق بود.").arg(finalPath);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        m_downloadProgress = 1.0;
        m_downloadStatusText = tr("دانلود %1 کامل شد").arg(cleanName);
        m_lastDownloadedZipPath = finalPath;
        m_lastDownloadedZipName = cleanName;
        emit downloadStateChanged();
        emit zipDownloadCompleted(finalPath);
    });
}

void WebSessionManager::downloadPdfFromServer(const QString &serverBaseUrl,
                                              const QString &relativeDownloadUrl,
                                              const QString &fileName,
                                              int targetCtId)
{
    const QString origin = normalizeServerBaseUrl(serverBaseUrl.isEmpty() ? m_serverBaseUrl : serverBaseUrl);
    if (origin.isEmpty()) {
        m_lastError = tr("آدرس سرور دانشگاه معتبر نیست (مثلاً https://vc2.shirazu.ac.ir).");
        emit lastErrorChanged();
        return;
    }
    setServerBaseUrl(origin);

    if (relativeDownloadUrl.trimmed().isEmpty()) {
        m_lastError = tr("مسیر دانلود PDF در متادیتای این کلاس ثبت نشده است.");
        emit lastErrorChanged();
        return;
    }

    cancelDownload();

    const QUrl fullUrl = relativeDownloadUrl.startsWith(QStringLiteral("http"), Qt::CaseInsensitive)
                             ? QUrl(relativeDownloadUrl)
                             : QUrl(origin + (relativeDownloadUrl.startsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + relativeDownloadUrl);

    QNetworkRequest req(fullUrl);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"));

    m_downloading = true;
    m_downloadFileName = fileName.isEmpty() ? QStringLiteral("slides.pdf") : fileName;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("در حال دریافت %1 از سرور دانشگاه...").arg(m_downloadFileName);
    m_lastError.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    QNetworkReply *reply = m_nam.get(req);
    m_activeReply = reply;

    connect(reply, &QNetworkReply::downloadProgress, this, [this, reply](qint64 rec, qint64 tot) {
        if (m_activeReply != reply) {
            return;
        }
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دریافت %1 (%2 از %3)")
                                       .arg(m_downloadFileName, formatBytes(rec), formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دریافت %1 (%2)").arg(m_downloadFileName, formatBytes(rec));
        }
        emit downloadStateChanged();
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, targetCtId]() {
        if (m_activeReply != reply) {
            reply->deleteLater();
            return;
        }
        m_activeReply = nullptr;
        m_downloading = false;

        const auto netErr = reply->error();
        const QString errStr = reply->errorString();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->readAll();
        reply->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            emit downloadStateChanged();
            return;
        }

        if (netErr != QNetworkReply::NoError || (httpStatus >= 400 && httpStatus > 0)) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("خطا در دریافت فایل از سرور (کد %1). مطمئن شوید به اینترنت متصل هستید و در تب «کلاس آنلاین» وارد سامانه شده‌اید.")
                              .arg(httpStatus > 0 ? QString::number(httpStatus) : errStr);
            emit lastErrorChanged();
            emit downloadStateChanged();
            emit pdfDownloadNeedsLogin(m_lastError);
            return;
        }

        // Verify payload is an actual PDF (%PDF-) rather than an HTML login redirect page
        if (!data.startsWith("%PDF-")) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("سرور به‌جای فایل PDF صفحهٔ ورود برگرداند. ابتدا در تب «کلاس آنلاین» وارد سامانهٔ دانشگاه شوید و دوباره امتحان کنید.");
            emit lastErrorChanged();
            emit downloadStateChanged();
            emit pdfDownloadNeedsLogin(m_lastError);
            return;
        }

        QDir().mkpath(m_downloadsDir);
        QString safeName = QFileInfo(m_downloadFileName).fileName();
        if (!safeName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
            safeName += QStringLiteral(".pdf");
        }
        const QString outPath = QDir(m_downloadsDir).filePath(safeName);
        QFile f(outPath);
        if (!f.open(QIODevice::WriteOnly)) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("ذخیرهٔ فایل PDF در مسیر %1 ناموفق بود.").arg(outPath);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }
        f.write(data);
        f.close();

        m_downloadProgress = 1.0;
        m_downloadStatusText = tr("فایل %1 با موفقیت دریافت شد").arg(safeName);
        emit downloadStateChanged();
        emit pdfDownloadCompleted(outPath, targetCtId);
    });
}

void WebSessionManager::cancelDownload()
{
    if (m_activeReply) {
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply = nullptr;
    }
    cleanupActiveZipFile(true);
    if (m_activeWebDownload) {
        m_activeWebDownload->cancel();
        m_activeWebDownload = nullptr;
    }
    if (m_downloading) {
        m_downloading = false;
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        emit downloadStateChanged();
    }
}

void WebSessionManager::clearLastError()
{
    if (!m_lastError.isEmpty()) {
        m_lastError.clear();
        emit lastErrorChanged();
    }
}
