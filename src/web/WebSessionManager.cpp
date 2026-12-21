#include "WebSessionManager.h"
#include "DeepLinkParser.h"
#include "FormatUtils.h"
#include "LiveRoomBootstrap.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrlQuery>
#include <QtWebEngineCore/QWebEngineDownloadRequest>
#include <QtWebEngineQuick/QQuickWebEngineProfile>

#include <chrono>
#include <memory>

namespace {

constexpr std::chrono::milliseconds kNetworkTransferTimeout{30000};

bool isLiveDebugEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
}

} // namespace

QString WebSessionManager::defaultDownloadsDir()
{
    const QString dlBase = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return QDir(dlBase.isEmpty() ? QDir::homePath() : dlBase).filePath(QStringLiteral("LibreConnect"));
}

WebSessionManager::WebSessionManager(QObject *parent)
    : QObject(parent)
    , m_recordingQueue(this)
    , m_cookieStore(this)
{
    m_cookieJar = new QNetworkCookieJar(&m_nam);
    m_nam.setCookieJar(m_cookieJar);

    connect(&m_cookieStore, &LibreConnect::HostCookieStore::cookieCountChanged,
            this, &WebSessionManager::cookieCountChanged);

    m_profileStore.load();

    QSettings settings;
    const QString savedDlDir = settings.value(QStringLiteral("web/downloadsDir")).toString().trimmed();
    m_downloadsDir = savedDlDir.isEmpty() ? defaultDownloadsDir() : savedDlDir;
    QDir().mkpath(m_downloadsDir);
    m_recordingQueue.setBaseDownloadsDir(m_downloadsDir);

    connect(&m_recordingQueue, &RecordingQueueModel::detectedRecordingUrl,
            this, [this](const QString &recUrl) { noteVisitedUrl(QUrl(recUrl)); });
    connect(&m_recordingQueue, &RecordingQueueModel::browserDownloadRequested,
            this, [this](const QString &, const QString &recordingUrl, const QString &, bool) {
                injectBreezeSessionFromUrl(QUrl(recordingUrl));
            });
}

WebSessionManager::~WebSessionManager()
{
    cancelDownloadInternal(false);
}

bool WebSessionManager::isGenericPortalHost(const QString &hostOrUrl)
{
    return LibreConnect::ServerProfileStore::isGenericPortalHost(hostOrUrl);
}

bool WebSessionManager::isConfirmedAdobeHost(const QString &hostOrUrl) const
{
    return m_profileStore.isConfirmedAdobeHost(hostOrUrl);
}

void WebSessionManager::confirmAdobeHost(const QString &hostOrUrl)
{
    m_profileStore.confirmAdobeHost(hostOrUrl);
}

bool WebSessionManager::isAdobeConnectServerUrl(const QUrl &url) const
{
    return m_profileStore.isAdobeConnectServerUrl(url);
}

int WebSessionManager::activeHostCookieCount() const
{
    return cookieCountForHost(activeHost());
}

bool WebSessionManager::addServerProfile(const QString &name, const QString &url)
{
    const auto res = m_profileStore.addProfile(name, url);
    if (!res.ok) {
        return false;
    }
    if (res.profilesChanged) {
        emit serverProfilesChanged();
    }
    if (res.baseUrlChanged) {
        emit serverBaseUrlChanged();
        emit cookieCountChanged();
    }
    return true;
}

bool WebSessionManager::removeServerProfile(int index)
{
    if (!m_profileStore.removeProfile(index)) {
        return false;
    }
    emit serverProfilesChanged();
    return true;
}

bool WebSessionManager::selectServerProfile(int index)
{
    bool changed = false;
    if (!m_profileStore.selectProfile(index, &changed)) {
        return false;
    }
    if (changed) {
        emit serverBaseUrlChanged();
        emit cookieCountChanged();
    }
    return true;
}

bool WebSessionManager::saveServerBaseUrl(const QString &url)
{
    bool changed = false;
    if (!m_profileStore.saveServerBaseUrl(url, &changed)) {
        return false;
    }
    if (changed) {
        emit serverBaseUrlChanged();
        emit cookieCountChanged();
    }
    return true;
}

void WebSessionManager::setServerBaseUrl(const QString &url)
{
    saveServerBaseUrl(url);
}

bool WebSessionManager::injectBreezeSessionFromUrl(const QUrl &url)
{
    if (!url.isValid() || url.host().isEmpty()) {
        return false;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return false;
    }
    const QString urlStr = url.toString();
    if (LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(urlStr) || isGenericPortalHost(urlStr)) {
        return false;
    }
    const QString token = LibreConnect::FormatUtils::extractSessionTokenFromUrl(url);
    if (token.isEmpty() || !DeepLinkParser::isValidSessionToken(token)) {
        return false;
    }
    if (!isAdobeConnectServerUrl(url)) {
        return false;
    }
    const QString host = LibreConnect::ServerProfileStore::normalizeHostKey(url.host());
    if (host.isEmpty()) {
        return false;
    }

    QNetworkCookie cookie(QByteArrayLiteral("BREEZESESSION"), token.toUtf8());
    cookie.setDomain(host);
    cookie.setPath(QStringLiteral("/"));
    cookie.setSecure(scheme == QLatin1String("https"));
    cookie.setHttpOnly(true);
    cookie.setExpirationDate(QDateTime::currentDateTimeUtc().addDays(1));

    const QUrl origin(LibreConnect::ServerProfileStore::originFromUrl(url, host));
    m_cookieStore.setInjectedCookie(cookie, origin, m_cookieJar);
    return true;
}

QVariantMap WebSessionManager::resolveAndPrepareUrl(const QString &rawUrl)
{
    QVariantMap out;
    const ParsedDeepLink parsed = DeepLinkParser::parse(rawUrl);
    if (!parsed.valid) {
        out.insert(QStringLiteral("valid"), false);
        out.insert(QStringLiteral("error"), parsed.errorMessage);
        return out;
    }

    const QString trimmed = rawUrl.trimmed();
    const QUrl normalizedInputUrl = trimmed.contains(QLatin1String("://"))
                                        ? QUrl(trimmed)
                                        : QUrl(QStringLiteral("%1://%2").arg(
                                              parsed.useHttps ? QStringLiteral("https") : QStringLiteral("http"),
                                              trimmed));
    noteVisitedUrl(normalizedInputUrl);

    bool injected = false;
    if (!parsed.sessionToken.isEmpty()) {
        QUrl injectUrl = parsed.isDeepLinkScheme ? QUrl(parsed.roomUrl) : normalizedInputUrl;
        if (parsed.isDeepLinkScheme) {
            QUrlQuery q(injectUrl);
            q.addQueryItem(QStringLiteral("session"), parsed.sessionToken);
            injectUrl.setQuery(q);
        }
        injected = injectBreezeSessionFromUrl(injectUrl);
    }

    out.insert(QStringLiteral("valid"), true);
    out.insert(QStringLiteral("roomUrl"), parsed.roomUrl);
    out.insert(QStringLiteral("host"), parsed.host);
    out.insert(QStringLiteral("originUrl"), parsed.originUrl);
    out.insert(QStringLiteral("injectedSession"), injected);
    out.insert(QStringLiteral("isDeepLink"), parsed.isDeepLinkScheme);
    out.insert(QStringLiteral("error"), QString());
    return out;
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

int WebSessionManager::cookieCountForHost(const QString &hostOrUrl) const
{
    return m_cookieStore.cookieCountForHost(hostOrUrl);
}

QString WebSessionManager::breezeSessionForHost(const QString &hostOrUrl) const
{
    return m_cookieStore.breezeSessionForHost(hostOrUrl);
}

bool WebSessionManager::hasBreezeSessionForHost(const QString &hostOrUrl) const
{
    return m_cookieStore.hasBreezeSessionForHost(hostOrUrl);
}

QList<QNetworkCookie> WebSessionManager::cookiesForHost(const QString &hostOrUrl) const
{
    return m_cookieStore.cookiesForHost(hostOrUrl);
}

QList<QNetworkCookie> WebSessionManager::allCookies() const
{
    return m_cookieStore.allCookies();
}

QByteArray WebSessionManager::cookieHeaderForHost(const QString &hostOrUrl) const
{
    return m_cookieStore.cookieHeaderForHost(hostOrUrl);
}

void WebSessionManager::syncCookiesIntoJar(QNetworkCookieJar *jar,
                                           const QString &fallbackHost,
                                           bool includeAllHosts) const
{
    m_cookieStore.syncIntoCookieJar(
        jar,
        fallbackHost,
        includeAllHosts
            ? LibreConnect::HostCookieStore::JarSyncScope::AllHosts
            : LibreConnect::HostCookieStore::JarSyncScope::MatchingHost);
}

void WebSessionManager::clearCookiesForHost(const QString &hostOrUrl)
{
    m_cookieStore.clearForHost(hostOrUrl, m_cookieJar);
}

void WebSessionManager::clearSessionCookies()
{
    m_cookieJar = new QNetworkCookieJar(&m_nam);
    m_nam.setCookieJar(m_cookieJar);
    m_cookieStore.setCookieJar(m_cookieJar);
    m_cookieStore.clearAll();
}

void WebSessionManager::attachProfile(QObject *profileObj)
{
    auto *profile = qobject_cast<QQuickWebEngineProfile *>(profileObj);
    if (!profile) {
        return;
    }
    m_cookieStore.attachProfile(profile, m_cookieJar);
}

void WebSessionManager::refreshCookiesFromProfile()
{
    m_cookieStore.refreshFromProfile();
}

void WebSessionManager::syncCookiesForHost(const QString &hostOrUrl,
                                           QObject *receiver,
                                           const std::function<void()> &callback)
{
    m_cookieStore.syncCookiesForHost(hostOrUrl, receiver, callback);
}

QString WebSessionManager::liveObserverScriptSource() const
{
    return LibreConnect::LiveRoomBootstrap::observerScriptSource();
}

void WebSessionManager::noteVisitedUrl(const QUrl &url)
{
    if (m_profileStore.noteAdobeUrl(url)) {
        emit serverBaseUrlChanged();
        emit cookieCountChanged();
    }
}

void WebSessionManager::applyProgressUpdate(qint64 receivedBytes,
                                            qint64 totalBytes,
                                            const QString &fileName,
                                            LibreConnect::DownloadPayloadUtils::ProgressVerb verb)
{
    const auto update = LibreConnect::DownloadPayloadUtils::formatDownloadProgress(
        receivedBytes, totalBytes, fileName, verb);
    m_downloadProgress = update.progress;
    m_downloadStatusText = update.statusText;
    emit downloadStateChanged();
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
    m_downloadStatusText = tr("Downloading %1...").arg(m_downloadFileName);
    m_lastError.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    const QPointer<QWebEngineDownloadRequest> dlPtr(dl);

    auto updateProgress = [this, dlPtr]() {
        if (!dlPtr || m_activeWebDownload != dlPtr) {
            return;
        }
        applyProgressUpdate(dlPtr->receivedBytes(),
                            dlPtr->totalBytes(),
                            m_downloadFileName,
                            LibreConnect::DownloadPayloadUtils::ProgressVerb::Download);
    };

    connect(dl, &QWebEngineDownloadRequest::receivedBytesChanged, this, updateProgress);
    connect(dl, &QWebEngineDownloadRequest::totalBytesChanged, this, updateProgress);

    connect(dl, &QWebEngineDownloadRequest::stateChanged, this, [this, dlPtr](QWebEngineDownloadRequest::DownloadState state) {
        if (!dlPtr) {
            return;
        }
        if (state == QWebEngineDownloadRequest::DownloadCompleted) {
            const QString fileName = dlPtr->downloadFileName();
            const QString fullPath = QDir(dlPtr->downloadDirectory()).filePath(fileName);
            const bool isActive = (m_activeWebDownload == dlPtr);
            if (isActive) {
                m_downloading = false;
                m_downloadProgress = 1.0;
                m_downloadStatusText = tr("Downloaded %1").arg(fileName);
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
            if (m_activeWebDownload != dlPtr) {
                return;
            }
            m_downloading = false;
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            if (state == QWebEngineDownloadRequest::DownloadInterrupted) {
                m_lastError = tr("Download of %1 was interrupted.").arg(dlPtr->downloadFileName());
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
    const QString trimmedUrl = recordingUrl.trimmed();
    if (LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(trimmedUrl)) {
        m_lastError = tr("This link is an LMS/Moodle wrapper page, not a direct Adobe Connect recording URL. Open it in Web View first.");
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Zip] rejected LMS wrapper url=%1")
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(trimmedUrl));
        }
        emit lastErrorChanged();
        return;
    }

    const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(trimmedUrl);
    const QList<QUrl> candidates = LibreConnect::FormatUtils::buildZipDownloadCandidates(trimmedUrl, slug);
    if (slug.isEmpty() || candidates.isEmpty()) {
        const QUrl parsed(trimmedUrl);
        const QString scheme = parsed.scheme().toLower();
        const bool validHttp = parsed.isValid() && !parsed.host().isEmpty()
                               && (scheme == QLatin1String("http") || scheme == QLatin1String("https"));
        m_lastError = validHttp
            ? tr("This page or URL is not a supported Adobe Connect recording (no recording path or ZIP file detected).")
            : tr("The current URL is not a valid Adobe Connect recording.");
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Zip] invalid/unsupported url=%1 reason=%2")
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(trimmedUrl),
                                          validHttp ? QStringLiteral("no-recording-slug") : QStringLiteral("invalid-url"));
        }
        emit lastErrorChanged();
        return;
    }

    const QString cleanName = LibreConnect::FormatUtils::sanitizeFileComponent(titleHint, slug) + QStringLiteral(".zip");
    const QString host = LibreConnect::ServerProfileStore::normalizeHostKey(candidates.constFirst().host());

    cancelDownload();
    const int zipSerial = ++m_zipRequestSerial;
    QDir().mkpath(m_downloadsDir);
    const QString finalPath = QDir(m_downloadsDir).filePath(cleanName);

    m_downloading = true;
    m_downloadFileName = cleanName;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("Syncing session and downloading %1...").arg(cleanName);
    m_lastError.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    syncCookiesForHost(host, this, [this, zipSerial, candidates, host, finalPath, cleanName, trimmedUrl]() {
        if (zipSerial != m_zipRequestSerial || !m_downloading) {
            return;
        }
        injectBreezeSessionFromUrl(QUrl(trimmedUrl));
        startZipDownloadAttempt(zipSerial, candidates, 0, host, finalPath, cleanName, trimmedUrl);
    });
}

void WebSessionManager::startZipDownloadAttempt(int zipSerial,
                                                const QList<QUrl> &candidates,
                                                int attemptIdx,
                                                const QString &host,
                                                const QString &finalPath,
                                                const QString &cleanName,
                                                const QString &recordingUrl)
{
    using AppendResult = LibreConnect::DownloadPayloadUtils::ZipStreamWriter::AppendResult;

    if (zipSerial != m_zipRequestSerial || !m_downloading || attemptIdx < 0 || attemptIdx >= candidates.size()) {
        return;
    }

    const QUrl dlUrl = candidates.at(attemptIdx);
    const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(recordingUrl);

    if (!m_zipWriter.open(finalPath)) {
        m_downloading = false;
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        m_lastError = tr("Failed to create file in %1.").arg(m_downloadsDir);
        emit lastErrorChanged();
        emit downloadStateChanged();
        return;
    }

    m_cookieStore.syncIntoCookieJar(m_cookieJar, host, LibreConnect::HostCookieStore::JarSyncScope::AllHosts);

    m_downloadStatusText = tr("Downloading %1...").arg(cleanName);
    emit downloadStateChanged();

    if (isLiveDebugEnabled()) {
        const QList<QNetworkCookie> hostCookies = cookiesForHost(host);
        QStringList cookieNames;
        cookieNames.reserve(hostCookies.size());
        for (const QNetworkCookie &c : hostCookies) {
            const QString cn = QString::fromUtf8(c.name()).trimmed();
            if (!cn.isEmpty() && !cookieNames.contains(cn)) {
                cookieNames.append(cn);
            }
        }
        const QUrl recParsed(recordingUrl);
        qInfo().noquote() << QStringLiteral(
            "[LiveDebug Zip] attempt=%1/%2 targetOrigin=%3 targetPath=%4 dlUrl=%5 cookies=%6 names=[%7] hasBreezeSession=%8")
            .arg(attemptIdx + 1)
            .arg(candidates.size())
            .arg(QStringLiteral("%1://%2").arg(recParsed.scheme().toLower(), host))
            .arg(recParsed.path().isEmpty() ? QStringLiteral("/") : recParsed.path())
            .arg(LibreConnect::FormatUtils::redactUrlForDebug(dlUrl.toString()))
            .arg(hostCookies.size())
            .arg(cookieNames.join(QLatin1Char(',')))
            .arg(hasBreezeSessionForHost(host) ? 1 : 0);
    }

    const QNetworkRequest req = buildPdfRequest(dlUrl, host);
    QNetworkReply *reply = m_nam.get(req);
    m_activeReply = reply;
    const QPointer<QNetworkReply> replyPtr(reply);
    auto redirectCount = std::make_shared<int>(0);

    connect(reply, &QNetworkReply::redirected, this, [redirectCount](const QUrl &url) {
        ++(*redirectCount);
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Zip] redirect #%1 -> %2")
                                     .arg(*redirectCount)
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(url.toString()));
        }
    });

    connect(reply, &QNetworkReply::readyRead, this, [this, replyPtr]() {
        if (!replyPtr || m_activeReply != replyPtr || !m_zipWriter.isOpen() || m_zipWriter.hasWriteError()) {
            return;
        }
        const AppendResult res = m_zipWriter.appendChunk(replyPtr->readAll());
        if (res != AppendResult::Ok) {
            replyPtr->abort();
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [this, replyPtr](qint64 rec, qint64 tot) {
        if (!replyPtr || m_activeReply != replyPtr) {
            return;
        }
        applyProgressUpdate(rec, tot, m_downloadFileName, LibreConnect::DownloadPayloadUtils::ProgressVerb::Download);
    });

    connect(reply, &QNetworkReply::finished, this,
            [this, replyPtr, zipSerial, candidates, attemptIdx, host, finalPath, cleanName, recordingUrl, slug, redirectCount]() {
        if (!replyPtr) {
            return;
        }
        if (m_activeReply != replyPtr || zipSerial != m_zipRequestSerial) {
            replyPtr->deleteLater();
            return;
        }

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const int httpStatus = replyPtr->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString contentType = replyPtr->header(QNetworkRequest::ContentTypeHeader).toString();
        const QString finalUrl = replyPtr->url().toString();

        const QByteArray tail = replyPtr->readAll();
        if (!tail.isEmpty() && m_zipWriter.isOpen() && !m_zipWriter.hasWriteError()) {
            m_zipWriter.appendChunk(tail);
        } else {
            m_zipWriter.finalizePendingMagic();
        }

        const bool writeFailed = m_zipWriter.hasWriteError();
        const bool validZip = m_zipWriter.isValidZip();
        const QByteArray nonZipSnippet = m_zipWriter.nonZipSnippet();
        const bool abortedOnNonZip = (!validZip && !nonZipSnippet.isEmpty() && netErr == QNetworkReply::OperationCanceledError);

        m_activeReply = nullptr;
        replyPtr->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError && !abortedOnNonZip && !writeFailed && !validZip) {
            m_downloading = false;
            m_zipWriter.cancel();
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            emit downloadStateChanged();
            return;
        }

        if (validZip && !writeFailed && (netErr == QNetworkReply::NoError) && (httpStatus == 0 || httpStatus < 400)) {
            m_downloading = false;
            if (!m_zipWriter.commit()) {
                m_zipWriter.cancel();
                m_downloadProgress = 0.0;
                m_downloadStatusText.clear();
                m_lastError = tr("Failed to save ZIP file to %1.").arg(finalPath);
                emit lastErrorChanged();
                emit downloadStateChanged();
                return;
            }
            m_downloadProgress = 1.0;
            m_downloadStatusText = tr("Downloaded %1").arg(cleanName);
            m_lastDownloadedZipPath = finalPath;
            m_lastDownloadedZipName = cleanName;
            emit downloadStateChanged();
            emit zipDownloadCompleted(finalPath);
            return;
        }

        const QString bodyLower = QString::fromUtf8(nonZipSnippet).toLower();
        const bool isLogin = LibreConnect::ServerProfileStore::isLoginLikeHtml(httpStatus, finalUrl, bodyLower);
        const bool isExplicit404 = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
        const bool isSoft404 = !isLogin && (httpStatus == 200 || httpStatus == 0)
                               && LibreConnect::ServerProfileStore::looksLike404Body(bodyLower);

        if ((isExplicit404 || isSoft404) && attemptIdx + 1 < candidates.size()) {
            if (isLiveDebugEnabled()) {
                qInfo().noquote() << QStringLiteral(
                    "[LiveDebug Zip] 404 fallback: dlUrl=%1 finalUrl=%2 httpStatus=%3 redirects=%4 nextAttempt=%5")
                    .arg(LibreConnect::FormatUtils::redactUrlForDebug(candidates.at(attemptIdx).toString()))
                    .arg(LibreConnect::FormatUtils::redactUrlForDebug(finalUrl))
                    .arg(httpStatus)
                    .arg(*redirectCount)
                    .arg(LibreConnect::FormatUtils::redactUrlForDebug(candidates.at(attemptIdx + 1).toString()));
            }
            m_zipWriter.cancel();
            startZipDownloadAttempt(zipSerial, candidates, attemptIdx + 1, host, finalPath, cleanName, recordingUrl);
            return;
        }

        if (isLiveDebugEnabled()) {
            QString reasonTag = QStringLiteral("unknown");
            if (writeFailed) {
                reasonTag = QStringLiteral("disk-write-error");
            } else if (isExplicit404 || isSoft404) {
                reasonTag = QStringLiteral("404-not-found");
            } else if (httpStatus == 401 || isLogin || netErr == QNetworkReply::AuthenticationRequiredError) {
                reasonTag = QStringLiteral("401-or-login-redirect");
            } else if (httpStatus == 403 || netErr == QNetworkReply::ContentAccessDenied) {
                reasonTag = QStringLiteral("403-forbidden");
            } else if (!validZip) {
                reasonTag = QStringLiteral("non-zip-response");
            } else if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
                reasonTag = QStringLiteral("network-or-http-error");
            }
            qInfo().noquote() << QStringLiteral(
                "[LiveDebug Zip] failed: dlUrl=%1 finalUrl=%2 httpStatus=%3 redirects=%4 netErr=%5 contentType=%6 snippetBytes=%7 reason=%8")
                .arg(LibreConnect::FormatUtils::redactUrlForDebug(candidates.at(attemptIdx).toString()))
                .arg(LibreConnect::FormatUtils::redactUrlForDebug(finalUrl))
                .arg(httpStatus)
                .arg(*redirectCount)
                .arg(static_cast<int>(netErr))
                .arg(contentType)
                .arg(nonZipSnippet.size())
                .arg(reasonTag);
        }

        m_downloading = false;
        m_zipWriter.cancel();

        if (writeFailed) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("Failed to save ZIP file to %1.").arg(finalPath);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        failZipDownload(httpStatus,
                        abortedOnNonZip ? QNetworkReply::NoError : netErr,
                        errStr,
                        finalUrl,
                        contentType,
                        nonZipSnippet,
                        slug);
    });
}

void WebSessionManager::failZipDownload(int httpStatus,
                                        QNetworkReply::NetworkError netErr,
                                        const QString &errStr,
                                        const QString &finalUrl,
                                        const QString &contentType,
                                        const QByteArray &rawSnippet,
                                        const QString &slug)
{
    m_downloadProgress = 0.0;
    m_downloadStatusText.clear();
    m_lastError = LibreConnect::DownloadPayloadUtils::classifyZipFailure(
        httpStatus, netErr, errStr, finalUrl, contentType, rawSnippet, slug).message;
    emit lastErrorChanged();
    emit downloadStateChanged();
}

QUrl WebSessionManager::resolvePdfDownloadUrl(const QString &serverBaseUrl,
                                              const QString &relativeOrAbsoluteUrl,
                                              QString *errorOut)
{
    return LibreConnect::ServerProfileStore::resolveSameOriginUrl(
        serverBaseUrl, relativeOrAbsoluteUrl, errorOut);
}

QNetworkRequest WebSessionManager::buildPdfRequest(const QUrl &url, const QString &host) const
{
    m_cookieStore.syncIntoCookieJar(m_cookieJar, host, LibreConnect::HostCookieStore::JarSyncScope::MatchingHost);

    QNetworkRequest req(url);
    req.setTransferTimeout(static_cast<int>(kNetworkTransferTimeout.count()));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, LibreConnect::LiveRoomBootstrap::defaultChromeUserAgent());

    const QByteArray cookieHeader = cookieHeaderForHost(host);
    if (!cookieHeader.isEmpty()) {
        req.setRawHeader("Cookie", cookieHeader);
    }

    const QString referer = LibreConnect::ServerProfileStore::originFromUrl(url, host) + QLatin1Char('/');
    req.setRawHeader("Referer", referer.toUtf8());
    return req;
}

bool WebSessionManager::extractPdfFromZipBytes(const QByteArray &zipBytes, QByteArray &pdfBytesOut)
{
    return LibreConnect::DownloadPayloadUtils::extractPdfFromZipBytes(zipBytes, pdfBytesOut);
}

void WebSessionManager::setWebEnginePdfBridgeReady(bool ready)
{
    m_webEnginePdfBridgeReady = ready;
}

void WebSessionManager::failPdfDownload(int httpStatus,
                                        QNetworkReply::NetworkError netErr,
                                        const QString &errStr,
                                        const QString &finalUrl,
                                        const QString &contentType,
                                        const QByteArray &rawData)
{
    m_webPdfPending = false;
    m_webPdfDownloadAccepted = false;
    m_webPdfTempDir.reset();
    m_pendingPdfOrigin.clear();
    m_pendingPdfHost.clear();

    m_downloading = false;
    m_downloadProgress = 0.0;
    m_downloadStatusText.clear();

    const auto failure = LibreConnect::DownloadPayloadUtils::classifyPdfFailure(
        httpStatus, netErr, errStr, finalUrl, contentType, rawData);
    m_lastError = failure.message;
    emit lastErrorChanged();
    emit downloadStateChanged();
    if (failure.needsLogin) {
        emit pdfDownloadNeedsLogin(m_lastError);
    }
}

void WebSessionManager::saveVerifiedPdfBytes(const QByteArray &pdfData, const QString &fileName, int targetCtId)
{
    m_webPdfPending = false;
    m_webPdfDownloadAccepted = false;
    m_webPdfTempDir.reset();
    m_downloading = false;

    QDir(m_downloadsDir).mkpath(QStringLiteral("."));
    QString safeName;
    const QString outPath = LibreConnect::DownloadPayloadUtils::buildSafePdfOutputPath(
        m_downloadsDir, fileName, &safeName);
    if (outPath.isEmpty()) {
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        m_lastError = tr("PDF save path is invalid.");
        emit lastErrorChanged();
        emit downloadStateChanged();
        return;
    }

    QSaveFile f(outPath);
    if (!f.open(QIODevice::WriteOnly) || f.write(pdfData) != pdfData.size() || !f.commit()) {
        f.cancelWriting();
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        m_lastError = tr("Failed to save PDF file to %1.").arg(outPath);
        emit lastErrorChanged();
        emit downloadStateChanged();
        return;
    }

    const QString verifiedOrigin = m_pendingPdfOrigin;
    const QString verifiedHost = m_pendingPdfHost;
    m_pendingPdfOrigin.clear();
    m_pendingPdfHost.clear();
    if (!verifiedOrigin.isEmpty() && !isGenericPortalHost(verifiedHost)) {
        setServerBaseUrl(verifiedOrigin);
    }

    m_downloadProgress = 1.0;
    m_downloadStatusText = tr("Received %1 successfully").arg(safeName);
    emit downloadStateChanged();
    emit pdfDownloadCompleted(outPath, targetCtId);
}

void WebSessionManager::startWebEnginePdfDownload(const QUrl &targetUrl,
                                                  const QString &host,
                                                  const QString &fileName,
                                                  int targetCtId)
{
    m_webEnginePdfTried = true;
    m_webPdfPending = true;
    m_webPdfDownloadAccepted = false;
    m_webPdfHost = host;
    m_webPdfFileName = fileName;
    m_webPdfTargetCtId = targetCtId;
    m_webPdfTempDir = std::make_unique<QTemporaryDir>();

    m_downloadProgress = -1.0;
    m_downloadStatusText = tr("Receiving %1 with browser session...").arg(fileName);
    emit downloadStateChanged();

    const int serial = m_pdfRequestSerial;
    qInfo().noquote() << "[PdfDownload] delegating to WebEngine profile jar:"
                      << LibreConnect::FormatUtils::redactUrlForDebug(targetUrl.toString(QUrl::RemoveUserInfo));
    emit webEnginePdfRequested(targetUrl, serial);

    QTimer::singleShot(45000, this, [this, serial]() {
        if (!m_webPdfPending || m_webPdfDownloadAccepted || serial != m_pdfRequestSerial) {
            return;
        }
        emit webEnginePdfCancelRequested();
        failPdfDownload(0,
                        QNetworkReply::TimeoutError,
                        tr("Timed out waiting for browser response"),
                        QString(),
                        QString(),
                        QByteArray());
    });
}

bool WebSessionManager::tryHandleWebDownload(QObject *downloadObj)
{
    if (!m_webPdfPending || !m_downloading) {
        return false;
    }
    auto *dl = qobject_cast<QWebEngineDownloadRequest *>(downloadObj);
    if (!dl || !m_webPdfTempDir || !m_webPdfTempDir->isValid()) {
        return false;
    }

    m_webPdfDownloadAccepted = true;
    dl->setDownloadDirectory(m_webPdfTempDir->path());
    m_activeWebDownload = dl;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("Receiving %1...").arg(m_webPdfFileName);
    emit downloadStateChanged();

    const QPointer<QWebEngineDownloadRequest> dlPtr(dl);
    const int reqSerial = m_pdfRequestSerial;
    const QString fileName = m_webPdfFileName;
    const int targetCtId = m_webPdfTargetCtId;

    auto updateProgress = [this, dlPtr, reqSerial, fileName]() {
        if (!dlPtr || m_activeWebDownload != dlPtr || reqSerial != m_pdfRequestSerial) {
            return;
        }
        applyProgressUpdate(dlPtr->receivedBytes(),
                            dlPtr->totalBytes(),
                            fileName,
                            LibreConnect::DownloadPayloadUtils::ProgressVerb::Receive);
    };

    connect(dl, &QWebEngineDownloadRequest::receivedBytesChanged, this, updateProgress);
    connect(dl, &QWebEngineDownloadRequest::totalBytesChanged, this, updateProgress);

    connect(dl, &QWebEngineDownloadRequest::stateChanged, this, [this, dlPtr, reqSerial, fileName, targetCtId](QWebEngineDownloadRequest::DownloadState state) {
        if (!dlPtr || reqSerial != m_pdfRequestSerial) {
            return;
        }
        if (state == QWebEngineDownloadRequest::DownloadCompleted) {
            if (m_activeWebDownload == dlPtr) {
                m_activeWebDownload = nullptr;
            }
            const QString downloadedPath = QDir(dlPtr->downloadDirectory()).filePath(dlPtr->downloadFileName());
            QFile f(downloadedPath);
            QByteArray rawData;
            if (f.open(QIODevice::ReadOnly)) {
                rawData = f.readAll();
                f.close();
            }
            emit webEnginePdfCancelRequested();

            QByteArray pdfData;
            bool isPdf = rawData.startsWith("%PDF-");
            if (isPdf) {
                pdfData = rawData;
            } else if (rawData.startsWith("PK\x03\x04")) {
                isPdf = extractPdfFromZipBytes(rawData, pdfData);
            }

            if (!isPdf) {
                qInfo().noquote() << "[PdfDownload WebEngine] non-PDF file received:" << downloadedPath
                                  << "bytes=" << rawData.size()
                                  << "preview=" << QString::fromUtf8(rawData.left(250)).simplified();
                failPdfDownload(200,
                                QNetworkReply::NoError,
                                QString(),
                                dlPtr->url().toString(),
                                dlPtr->mimeType(),
                                rawData);
                return;
            }
            saveVerifiedPdfBytes(pdfData, fileName, targetCtId);
        } else if (state == QWebEngineDownloadRequest::DownloadCancelled ||
                   state == QWebEngineDownloadRequest::DownloadInterrupted) {
            if (m_activeWebDownload != dlPtr) {
                return;
            }
            m_activeWebDownload = nullptr;
            emit webEnginePdfCancelRequested();
            if (state == QWebEngineDownloadRequest::DownloadCancelled) {
                m_webPdfPending = false;
                m_webPdfDownloadAccepted = false;
                m_webPdfTempDir.reset();
                m_downloading = false;
                m_downloadProgress = 0.0;
                m_downloadStatusText.clear();
                emit downloadStateChanged();
            } else {
                failPdfDownload(0,
                                QNetworkReply::UnknownNetworkError,
                                dlPtr->interruptReasonString(),
                                dlPtr->url().toString(),
                                dlPtr->mimeType(),
                                QByteArray());
            }
        }
    });

    dl->accept();
    return true;
}

void WebSessionManager::notifyWebEnginePdfPageLoaded(int requestSerial,
                                                     const QUrl &pageUrl,
                                                     const QString &pageTitle,
                                                     const QString &bodyText)
{
    if (!m_webPdfPending || m_webPdfDownloadAccepted || requestSerial != m_pdfRequestSerial) {
        return;
    }
    emit webEnginePdfCancelRequested();
    const QByteArray combined = (pageTitle + QLatin1Char('\n') + bodyText).toUtf8();
    qInfo().noquote() << "[PdfDownload WebEngine] HTML loaded instead of download url="
                      << LibreConnect::FormatUtils::redactUrlForDebug(pageUrl.toString())
                      << "title=" << pageTitle
                      << "preview=" << QString::fromUtf8(combined.left(250)).simplified();
    failPdfDownload(200,
                    QNetworkReply::NoError,
                    QString(),
                    pageUrl.toString(),
                    QStringLiteral("text/html"),
                    combined);
}

void WebSessionManager::notifyWebEnginePdfLoadFailed(int requestSerial,
                                                     const QUrl &pageUrl,
                                                     const QString &errorString)
{
    if (!m_webPdfPending || m_webPdfDownloadAccepted || requestSerial != m_pdfRequestSerial) {
        return;
    }
    emit webEnginePdfCancelRequested();
    qInfo().noquote() << "[PdfDownload WebEngine] loadFailed url="
                      << LibreConnect::FormatUtils::redactUrlForDebug(pageUrl.toString())
                      << "err=" << errorString;
    failPdfDownload(0,
                    QNetworkReply::UnknownNetworkError,
                    errorString.isEmpty() ? tr("Browser error") : errorString,
                    pageUrl.toString(),
                    QString(),
                    QByteArray());
}

void WebSessionManager::downloadPdfFromServer(const QString &serverBaseUrl,
                                              const QString &relativeDownloadUrl,
                                              const QString &fileName,
                                              int targetCtId)
{
    QString errMsg;
    const QString baseInput = serverBaseUrl.trimmed().isEmpty() ? m_profileStore.serverBaseUrl() : serverBaseUrl;
    const QUrl fullUrl = resolvePdfDownloadUrl(baseInput, relativeDownloadUrl, &errMsg);
    if (!fullUrl.isValid()) {
        m_lastError = errMsg;
        emit lastErrorChanged();
        return;
    }

    const QString normServer = LibreConnect::ServerProfileStore::originFromUrl(fullUrl);

    cancelDownload();
    const int reqSerial = ++m_pdfRequestSerial;
    m_webEnginePdfTried = false;

    const QString host = fullUrl.host().toLower();
    m_pendingPdfOrigin = normServer;
    m_pendingPdfHost = host;

    m_downloading = true;
    m_downloadFileName = fileName.isEmpty() ? QStringLiteral("slides.pdf") : fileName;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("Receiving %1 from university server...").arg(m_downloadFileName);
    m_lastError.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    syncCookiesForHost(host, this, [this, reqSerial, fullUrl, host, targetCtId]() {
        if (reqSerial != m_pdfRequestSerial || !m_downloading) {
            return;
        }
        startPdfRequestAttempt(fullUrl, host, m_downloadFileName, targetCtId, 0);
    });
}

void WebSessionManager::startPdfRequestAttempt(const QUrl &initialUrl,
                                               const QString &host,
                                               const QString &fileName,
                                               int targetCtId,
                                               int attemptStage,
                                               int formHopsRemaining,
                                               const QByteArray &postBody,
                                               bool isPost)
{
    QUrl attemptUrl = initialUrl;
    const QString breezeSession = breezeSessionForHost(host);

    if (!isPost) {
        if (attemptStage == 1) {
            QUrlQuery q(attemptUrl);
            if (!q.hasQueryItem(QStringLiteral("session")) && !breezeSession.isEmpty()) {
                q.addQueryItem(QStringLiteral("session"), breezeSession);
                attemptUrl.setQuery(q);
            }
        } else if (attemptStage == 2) {
            QUrlQuery q(attemptUrl);
            if (!q.hasQueryItem(QStringLiteral("download"))) {
                q.addQueryItem(QStringLiteral("download"), QStringLiteral("true"));
            }
            if (!q.hasQueryItem(QStringLiteral("session")) && !breezeSession.isEmpty()) {
                q.addQueryItem(QStringLiteral("session"), breezeSession);
            }
            attemptUrl.setQuery(q);
        }
    }

    QNetworkRequest req = buildPdfRequest(attemptUrl, host);
    QNetworkReply *reply = nullptr;
    if (isPost) {
        req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/x-www-form-urlencoded"));
        reply = m_nam.post(req, postBody);
    } else {
        reply = m_nam.get(req);
    }
    m_activeReply = reply;
    const QPointer<QNetworkReply> replyPtr(reply);
    const int reqSerial = m_pdfRequestSerial;

    connect(reply, &QNetworkReply::downloadProgress, this, [this, replyPtr](qint64 rec, qint64 tot) {
        if (!replyPtr || m_activeReply != replyPtr) {
            return;
        }
        applyProgressUpdate(rec, tot, m_downloadFileName, LibreConnect::DownloadPayloadUtils::ProgressVerb::Receive);
    });

    connect(reply, &QNetworkReply::finished, this, [this, replyPtr, initialUrl, attemptUrl, host, fileName, targetCtId, attemptStage, formHopsRemaining, reqSerial, breezeSession]() {
        if (!replyPtr) {
            return;
        }
        if (m_activeReply != replyPtr || reqSerial != m_pdfRequestSerial) {
            replyPtr->deleteLater();
            return;
        }
        m_activeReply = nullptr;

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const int httpStatus = replyPtr->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString contentType = replyPtr->header(QNetworkRequest::ContentTypeHeader).toString();
        const QUrl replyUrl = replyPtr->url();
        const QString finalUrl = replyUrl.toString();
        const QByteArray rawData = replyPtr->readAll();
        replyPtr->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError) {
            m_downloading = false;
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            emit downloadStateChanged();
            return;
        }

        QByteArray pdfData;
        bool isPdf = rawData.startsWith("%PDF-");
        if (isPdf) {
            pdfData = rawData;
        } else if (rawData.startsWith("PK\x03\x04")) {
            isPdf = extractPdfFromZipBytes(rawData, pdfData);
        }

        if (!isPdf) {
            QString preview = QString::fromUtf8(rawData.left(250)).simplified();
            if (preview.isEmpty() && !rawData.isEmpty()) {
                preview = QStringLiteral("hex:") + QString::fromLatin1(rawData.left(32).toHex(' '));
            }
            qInfo().noquote() << "[PdfDownload] stage=" << attemptStage
                              << "req=" << LibreConnect::FormatUtils::redactUrlForDebug(attemptUrl.toString())
                              << "final=" << LibreConnect::FormatUtils::redactUrlForDebug(finalUrl)
                              << "status=" << httpStatus
                              << "netErr=" << static_cast<int>(netErr)
                              << "contentType=" << contentType
                              << "cookies=" << cookiesForHost(host).size()
                              << "hasBreeze=" << (breezeSession.isEmpty() ? 0 : 1)
                              << "bytes=" << rawData.size()
                              << "preview=" << preview;

            if (formHopsRemaining > 0 && netErr == QNetworkReply::NoError && httpStatus == 200) {
                const QString htmlStr = QString::fromUtf8(rawData);
                const auto form = LibreConnect::DownloadPayloadUtils::parseDownloadFormHtml(htmlStr, replyUrl, host);
                if (form.found && form.targetUrl.isValid()) {
                    qInfo().noquote() << "[PdfDownload] following downloadForm ("
                                      << (form.isPost ? "POST" : "GET")
                                      << ") ->" << LibreConnect::FormatUtils::redactUrlForDebug(form.targetUrl.toString());
                    if (breezeSession.isEmpty() && m_webEnginePdfBridgeReady && !m_webEnginePdfTried) {
                        startWebEnginePdfDownload(form.isPost ? replyUrl : form.targetUrl, host, fileName, targetCtId);
                        return;
                    }
                    startPdfRequestAttempt(form.targetUrl,
                                           host,
                                           fileName,
                                           targetCtId,
                                           attemptStage,
                                           formHopsRemaining - 1,
                                           form.postBody,
                                           form.isPost);
                    return;
                }
            }

            const QString bodyLower = QString::fromUtf8(rawData.left(16384)).toLower();
            const bool isExplicitNotFound = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
            const bool isLoginLike = LibreConnect::ServerProfileStore::isLoginLikeHtml(httpStatus, finalUrl, bodyLower);

            if (!isExplicitNotFound && m_webEnginePdfBridgeReady && !m_webEnginePdfTried
                && (isLoginLike || httpStatus == 401 || httpStatus == 403
                    || (breezeSession.isEmpty() && netErr == QNetworkReply::NoError && !rawData.isEmpty()))) {
                startWebEnginePdfDownload(attemptUrl, host, fileName, targetCtId);
                return;
            }

            const bool shouldRetryAuth = !isExplicitNotFound
                && ((netErr == QNetworkReply::NoError && !rawData.isEmpty()) || httpStatus == 401 || httpStatus == 403);
            if (shouldRetryAuth) {
                if (attemptStage == 0 && !breezeSession.isEmpty() && (isLoginLike || httpStatus == 403 || httpStatus == 200)) {
                    startPdfRequestAttempt(initialUrl, host, fileName, targetCtId, 1);
                    return;
                }
                if (attemptStage <= 1 && !QUrlQuery(initialUrl).hasQueryItem(QStringLiteral("download"))) {
                    startPdfRequestAttempt(initialUrl, host, fileName, targetCtId, 2);
                    return;
                }
            }

            failPdfDownload(httpStatus, netErr, errStr, finalUrl, contentType, rawData);
            return;
        }

        saveVerifiedPdfBytes(pdfData, fileName, targetCtId);
    });
}

void WebSessionManager::cancelDownloadInternal(bool emitSignals)
{
    ++m_pdfRequestSerial;
    ++m_zipRequestSerial;
    m_webPdfPending = false;
    m_webPdfDownloadAccepted = false;
    m_webPdfTempDir.reset();
    m_pendingPdfOrigin.clear();
    m_pendingPdfHost.clear();
    emit webEnginePdfCancelRequested();

    if (m_activeReply) {
        disconnect(m_activeReply, nullptr, this, nullptr);
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply = nullptr;
    }
    m_zipWriter.cancel();
    if (m_activeWebDownload) {
        disconnect(m_activeWebDownload, nullptr, this, nullptr);
        m_activeWebDownload->cancel();
        m_activeWebDownload = nullptr;
    }
    if (m_downloading) {
        m_downloading = false;
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        if (emitSignals) {
            emit downloadStateChanged();
        }
    }
}

void WebSessionManager::cancelDownload()
{
    cancelDownloadInternal(true);
}

void WebSessionManager::clearLastError()
{
    if (!m_lastError.isEmpty()) {
        m_lastError.clear();
        emit lastErrorChanged();
    }
}
