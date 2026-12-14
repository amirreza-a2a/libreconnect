#include "WebSessionManager.h"
#include "DeepLinkParser.h"
#include "FormatUtils.h"
#include "LiveRoomBootstrap.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QtWebEngineCore/QWebEngineCookieStore>
#include <QtWebEngineCore/QWebEngineDownloadRequest>
#include <QtWebEngineQuick/QQuickWebEngineProfile>

#include <algorithm>

namespace {

constexpr int kNetworkTransferTimeoutMs = 30000;

int effectivePort(const QUrl &url)
{
    if (url.port() > 0) {
        return url.port();
    }
    return url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0 ? 443 : 80;
}

bool sameCookieIdentity(const QNetworkCookie &a, const QNetworkCookie &b)
{
    QString da = a.domain().trimmed().toLower();
    QString db = b.domain().trimmed().toLower();
    while (da.startsWith(QLatin1Char('.'))) {
        da.remove(0, 1);
    }
    while (db.startsWith(QLatin1Char('.'))) {
        db.remove(0, 1);
    }
    return a.name() == b.name()
        && da == db
        && a.path() == b.path();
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
{
    m_cookieJar = new QNetworkCookieJar(&m_nam);
    m_nam.setCookieJar(m_cookieJar);

    loadServerProfiles();

    QSettings settings;
    const QString fallbackUrl = !m_serverProfiles.isEmpty()
        ? m_serverProfiles.constFirst().toMap().value(QStringLiteral("url")).toString()
        : QStringLiteral("https://vc2.shirazu.ac.ir");
    m_serverBaseUrl = normalizeServerBaseUrl(
        settings.value(QStringLiteral("web/serverBaseUrl"), fallbackUrl).toString());
    if (m_serverBaseUrl.isEmpty()) {
        m_serverBaseUrl = fallbackUrl;
    }

    const QString savedDlDir = settings.value(QStringLiteral("web/downloadsDir")).toString().trimmed();
    m_downloadsDir = savedDlDir.isEmpty() ? defaultDownloadsDir() : savedDlDir;
    QDir().mkpath(m_downloadsDir);
    m_recordingQueue.setBaseDownloadsDir(m_downloadsDir);
}

WebSessionManager::~WebSessionManager()
{
    cancelDownloadInternal(false);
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
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return {};
    }
    QString origin = scheme + QStringLiteral("://") + u.host().toLower();
    if (u.port() > 0) {
        origin += QStringLiteral(":%1").arg(u.port());
    }
    return origin;
}

QString WebSessionManager::normalizeHostKey(const QString &hostOrUrl)
{
    QString s = hostOrUrl.trimmed();
    if (s.isEmpty()) {
        return {};
    }
    if (s.contains(QLatin1String("://"))) {
        const QUrl u(s);
        s = u.host();
    } else if (s.contains(QLatin1Char('/'))) {
        const QUrl u(QStringLiteral("https://") + s);
        s = u.host();
    }
    s = s.trimmed().toLower();
    while (s.startsWith(QLatin1Char('.'))) {
        s.remove(0, 1);
    }
    return s;
}

QString WebSessionManager::activeHost() const
{
    return normalizeHostKey(m_serverBaseUrl);
}

int WebSessionManager::activeHostCookieCount() const
{
    return cookieCountForHost(activeHost());
}

void WebSessionManager::loadServerProfiles()
{
    QSettings settings;
    const QByteArray raw = settings.value(QStringLiteral("web/serverProfiles")).toByteArray();
    QVariantList loaded;

    if (!raw.isEmpty()) {
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (doc.isArray()) {
            const QJsonArray arr = doc.array();
            for (const QJsonValue &val : arr) {
                if (!val.isObject()) {
                    continue;
                }
                const QJsonObject obj = val.toObject();
                const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
                const QString normUrl = normalizeServerBaseUrl(obj.value(QStringLiteral("url")).toString());
                if (!name.isEmpty() && !normUrl.isEmpty()) {
                    QVariantMap item;
                    item.insert(QStringLiteral("name"), name);
                    item.insert(QStringLiteral("url"), normUrl);
                    loaded.append(item);
                }
            }
        }
    }

    if (loaded.isEmpty()) {
        // Initial editable presets — user can add, switch, or delete any server
        QVariantMap p1;
        p1.insert(QStringLiteral("name"), tr("دانشگاه شیراز (vc2)"));
        p1.insert(QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir"));
        loaded.append(p1);

        QVariantMap p2;
        p2.insert(QStringLiteral("name"), tr("پورتال سس شیراز (SESS)"));
        p2.insert(QStringLiteral("url"), QStringLiteral("https://sess.shirazu.ac.ir"));
        loaded.append(p2);
    }

    m_serverProfiles = loaded;
}

void WebSessionManager::saveServerProfiles()
{
    QJsonArray arr;
    for (const QVariant &v : std::as_const(m_serverProfiles)) {
        const QVariantMap m = v.toMap();
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), m.value(QStringLiteral("name")).toString());
        obj.insert(QStringLiteral("url"), m.value(QStringLiteral("url")).toString());
        arr.append(obj);
    }
    QSettings settings;
    settings.setValue(QStringLiteral("web/serverProfiles"),
                      QJsonDocument(arr).toJson(QJsonDocument::Compact));
    settings.sync();
}

bool WebSessionManager::addServerProfile(const QString &name, const QString &url)
{
    const QString normUrl = normalizeServerBaseUrl(url);
    if (normUrl.isEmpty()) {
        return false;
    }
    QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        cleanName = normalizeHostKey(normUrl);
    }

    for (int i = 0; i < static_cast<int>(m_serverProfiles.size()); ++i) {
        const QVariantMap existing = m_serverProfiles.at(i).toMap();
        if (existing.value(QStringLiteral("url")).toString().compare(normUrl, Qt::CaseInsensitive) == 0) {
            QVariantMap updated = existing;
            updated.insert(QStringLiteral("name"), cleanName);
            m_serverProfiles[i] = updated;
            saveServerProfiles();
            emit serverProfilesChanged();
            saveServerBaseUrl(normUrl);
            return true;
        }
    }

    QVariantMap item;
    item.insert(QStringLiteral("name"), cleanName);
    item.insert(QStringLiteral("url"), normUrl);
    m_serverProfiles.append(item);
    saveServerProfiles();
    emit serverProfilesChanged();
    saveServerBaseUrl(normUrl);
    return true;
}

bool WebSessionManager::removeServerProfile(int index)
{
    if (index < 0 || index >= static_cast<int>(m_serverProfiles.size())) {
        return false;
    }
    m_serverProfiles.removeAt(index);
    saveServerProfiles();
    emit serverProfilesChanged();
    return true;
}

bool WebSessionManager::selectServerProfile(int index)
{
    if (index < 0 || index >= static_cast<int>(m_serverProfiles.size())) {
        return false;
    }
    const QString url = m_serverProfiles.at(index).toMap().value(QStringLiteral("url")).toString();
    return saveServerBaseUrl(url);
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
        emit cookieCountChanged();
    }
    return true;
}

void WebSessionManager::setServerBaseUrl(const QString &url)
{
    saveServerBaseUrl(url);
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

    if (parsed.isDeepLinkScheme
        || parsed.host.startsWith(QLatin1String("vc"))
        || parsed.host.contains(QLatin1String("connect"))
        || parsed.host.contains(QLatin1String("adobe"))) {
        saveServerBaseUrl(parsed.originUrl);
    }

    bool injected = false;
    if (!parsed.sessionToken.isEmpty()) {
        QNetworkCookie cookie(QByteArrayLiteral("BREEZESESSION"), parsed.sessionToken.toUtf8());
        cookie.setDomain(parsed.host);
        cookie.setPath(QStringLiteral("/"));
        cookie.setSecure(parsed.useHttps);
        cookie.setHttpOnly(true);
        cookie.setExpirationDate(QDateTime::currentDateTimeUtc().addDays(1));

        const QUrl origin(parsed.originUrl);
        if (m_profile) {
            if (auto *store = m_profile->cookieStore()) {
                store->setCookie(cookie, origin);
            }
        } else {
            m_pendingInjectedCookies.append(qMakePair(cookie, origin));
        }
        if (m_cookieJar) {
            m_cookieJar->insertCookie(cookie);
        }
        trackCookieAdded(cookie);
        injected = true;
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

void WebSessionManager::trackCookieAdded(const QNetworkCookie &cookie)
{
    const QString hostKey = normalizeHostKey(cookie.domain());
    if (hostKey.isEmpty()) {
        return;
    }
    auto &list = m_cookiesByHost[hostKey];
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (sameCookieIdentity(list.at(i), cookie)) {
            list[i] = cookie;
            recomputeCookieCount();
            return;
        }
    }
    list.append(cookie);
    recomputeCookieCount();
}

void WebSessionManager::trackCookieRemoved(const QNetworkCookie &cookie)
{
    const QString hostKey = normalizeHostKey(cookie.domain());
    auto it = m_cookiesByHost.find(hostKey);
    if (it == m_cookiesByHost.end()) {
        return;
    }
    auto &list = it.value();
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (sameCookieIdentity(list.at(i), cookie)) {
            list.removeAt(i);
            break;
        }
    }
    if (list.isEmpty()) {
        m_cookiesByHost.erase(it);
    }
    recomputeCookieCount();
}

void WebSessionManager::recomputeCookieCount()
{
    int total = 0;
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        total += static_cast<int>(it.value().size());
    }
    m_cookieCount = total;
    emit cookieCountChanged();
}

int WebSessionManager::cookieCountForHost(const QString &hostOrUrl) const
{
    const QString target = normalizeHostKey(hostOrUrl);
    if (target.isEmpty()) {
        return 0;
    }
    int count = 0;
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        const QString &cookieHost = it.key();
        if (target == cookieHost || target.endsWith(QLatin1Char('.') + cookieHost)) {
            count += static_cast<int>(it.value().size());
        }
    }
    return count;
}

bool WebSessionManager::hasBreezeSessionForHost(const QString &hostOrUrl) const
{
    const QList<QNetworkCookie> cookies = cookiesForHost(hostOrUrl);
    for (const QNetworkCookie &c : cookies) {
        if (c.name().compare(QByteArrayLiteral("BREEZESESSION"), Qt::CaseInsensitive) == 0
            && !c.value().trimmed().isEmpty()) {
            return true;
        }
    }
    return false;
}

QList<QNetworkCookie> WebSessionManager::cookiesForHost(const QString &hostOrUrl) const
{
    QList<QNetworkCookie> out;
    const QString target = normalizeHostKey(hostOrUrl);
    if (target.isEmpty()) {
        return out;
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        const QString &cookieHost = it.key();
        if (target == cookieHost || target.endsWith(QLatin1Char('.') + cookieHost)) {
            for (const QNetworkCookie &c : it.value()) {
                if (c.expirationDate().isValid() && c.expirationDate() <= now) {
                    continue;
                }
                out.append(c);
            }
        }
    }
    return out;
}

QByteArray WebSessionManager::cookieHeaderForHost(const QString &hostOrUrl) const
{
    const QList<QNetworkCookie> cookies = cookiesForHost(hostOrUrl);
    if (cookies.isEmpty()) {
        return {};
    }
    const QString exactHost = normalizeHostKey(hostOrUrl);
    QHash<QByteArray, QByteArray> merged;
    // First add parent-domain cookies, then let exact-host cookies win on duplicate names
    for (const QNetworkCookie &c : cookies) {
        if (!c.name().isEmpty() && normalizeHostKey(c.domain()) != exactHost) {
            merged.insert(c.name(), c.value());
        }
    }
    for (const QNetworkCookie &c : cookies) {
        if (!c.name().isEmpty() && normalizeHostKey(c.domain()) == exactHost) {
            merged.insert(c.name(), c.value());
        }
    }
    QByteArray header;
    for (auto it = merged.cbegin(); it != merged.cend(); ++it) {
        if (!header.isEmpty()) {
            header.append("; ");
        }
        header.append(it.key());
        header.append('=');
        header.append(it.value());
    }
    return header;
}

void WebSessionManager::clearCookiesForHost(const QString &hostOrUrl)
{
    const QString target = normalizeHostKey(hostOrUrl);
    if (target.isEmpty()) {
        return;
    }

    QList<QNetworkCookie> toRemove;
    for (auto it = m_cookiesByHost.begin(); it != m_cookiesByHost.end(); ) {
        const QString &cookieHost = it.key();
        if (target == cookieHost || target.endsWith(QLatin1Char('.') + cookieHost)) {
            toRemove.append(it.value());
            it = m_cookiesByHost.erase(it);
        } else {
            ++it;
        }
    }

    QWebEngineCookieStore *store = m_profile ? m_profile->cookieStore() : nullptr;
    for (const QNetworkCookie &cookie : std::as_const(toRemove)) {
        if (store) {
            store->deleteCookie(cookie);
        }
        if (m_cookieJar) {
            m_cookieJar->deleteCookie(cookie);
        }
    }
    recomputeCookieCount();
}

void WebSessionManager::clearSessionCookies()
{
    if (m_profile) {
        if (auto *store = m_profile->cookieStore()) {
            store->deleteAllCookies();
        }
    }
    m_cookiesByHost.clear();
    m_pendingInjectedCookies.clear();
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

    if (m_profile) {
        if (auto *oldStore = m_profile->cookieStore()) {
            disconnect(oldStore, nullptr, this, nullptr);
        }
    }

    m_profile = profile;

    if (auto *store = profile->cookieStore()) {
        connect(store, &QWebEngineCookieStore::cookieAdded, this, [this](const QNetworkCookie &cookie) {
            QNetworkCookie c = cookie;
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
            if (m_cookieJar) {
                m_cookieJar->insertCookie(c);
            }
            trackCookieAdded(c);
        });
        connect(store, &QWebEngineCookieStore::cookieRemoved, this, [this](const QNetworkCookie &cookie) {
            if (m_cookieJar) {
                m_cookieJar->deleteCookie(cookie);
            }
            trackCookieRemoved(cookie);
        });
        for (const auto &pending : std::as_const(m_pendingInjectedCookies)) {
            store->setCookie(pending.first, pending.second);
        }
        m_pendingInjectedCookies.clear();
        store->loadAllCookies();
    }
}

void WebSessionManager::refreshCookiesFromProfile()
{
    if (m_profile) {
        if (auto *store = m_profile->cookieStore()) {
            store->loadAllCookies();
        }
    }
}

void WebSessionManager::syncCookiesForHost(const QString &hostOrUrl,
                                           QObject *receiver,
                                           const std::function<void()> &callback)
{
    if (!callback) {
        return;
    }

    QWebEngineCookieStore *store = m_profile ? m_profile->cookieStore() : nullptr;
    if (!store) {
        callback();
        return;
    }

    const QString targetHost = normalizeHostKey(hostOrUrl);
    const QPointer<QObject> guard(receiver);
    auto done = std::make_shared<bool>(false);
    auto conn = std::make_shared<QMetaObject::Connection>();

    auto *settleTimer = new QTimer(this);
    auto *maxTimer = new QTimer(this);
    settleTimer->setSingleShot(true);
    maxTimer->setSingleShot(true);

    auto finish = [done, conn, settleTimer, maxTimer, guard, callback]() {
        if (*done) {
            return;
        }
        *done = true;
        if (*conn) {
            QObject::disconnect(*conn);
        }
        settleTimer->stop();
        maxTimer->stop();
        settleTimer->deleteLater();
        maxTimer->deleteLater();
        if (!guard) {
            return;
        }
        callback();
    };

    connect(settleTimer, &QTimer::timeout, this, finish);
    connect(maxTimer, &QTimer::timeout, this, finish);

    *conn = connect(store, &QWebEngineCookieStore::cookieAdded, this,
                    [targetHost, settleTimer, done](const QNetworkCookie &cookie) {
                        if (*done) {
                            return;
                        }
                        const QString ch = normalizeHostKey(cookie.domain());
                        if (targetHost.isEmpty() || targetHost == ch || targetHost.endsWith(QLatin1Char('.') + ch)) {
                            settleTimer->start(80);
                        }
                    });

    store->loadAllCookies();
    settleTimer->start(120);
    maxTimer->start(320);
}

QString WebSessionManager::liveObserverScriptSource() const
{
    return LibreConnect::LiveRoomBootstrap::observerScriptSource();
}

void WebSessionManager::noteVisitedUrl(const QUrl &url)
{
    if (!url.isValid() || url.host().isEmpty()) {
        return;
    }
    const QString host = url.host().toLower();
    // Auto-remember Adobe Connect hosts (not generic university portals) as the active server base URL
    if (host.startsWith(QStringLiteral("vc")) ||
        host.contains(QStringLiteral("connect")) ||
        host.contains(QStringLiteral("adobe"))) {
        setServerBaseUrl(url.toString());
    }
}

void WebSessionManager::cleanupActiveZipFile(bool cancelSave)
{
    if (m_activeZipFile) {
        if (cancelSave) {
            m_activeZipFile->cancelWriting();
        }
        m_activeZipFile.reset();
    }
    m_zipMagicChecked = false;
    m_zipMagicValid = false;
    m_zipWriteError = false;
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

    const QPointer<QWebEngineDownloadRequest> dlPtr(dl);

    auto updateProgress = [this, dlPtr]() {
        if (!dlPtr || m_activeWebDownload != dlPtr) {
            return;
        }
        const qint64 rec = dlPtr->receivedBytes();
        const qint64 tot = dlPtr->totalBytes();
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دانلود %1 (%2 از %3)")
                                       .arg(m_downloadFileName,
                                            LibreConnect::FormatUtils::formatBytes(rec),
                                            LibreConnect::FormatUtils::formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دانلود %1 (%2)")
                                       .arg(m_downloadFileName, LibreConnect::FormatUtils::formatBytes(rec));
        }
        emit downloadStateChanged();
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
            if (m_activeWebDownload != dlPtr) {
                return;
            }
            m_downloading = false;
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            if (state == QWebEngineDownloadRequest::DownloadInterrupted) {
                m_lastError = tr("دانلود %1 متوقف شد.").arg(dlPtr->downloadFileName());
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
    const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(recordingUrl);
    if (slug.isEmpty()) {
        m_lastError = tr("آدرس فعلی یک کلاس ضبط‌شدهٔ معتبر ادوبی کانکت نیست.");
        emit lastErrorChanged();
        return;
    }

    const QString cleanName = LibreConnect::FormatUtils::sanitizeFileComponent(titleHint, slug) + QStringLiteral(".zip");
    const QUrl dlUrl = LibreConnect::FormatUtils::buildZipDownloadUrl(recordingUrl, slug);
    if (!dlUrl.isValid()) {
        m_lastError = tr("ساخت لینک دانلود ZIP برای این جلسه ناموفق بود.");
        emit lastErrorChanged();
        return;
    }

    cancelDownload();
    QDir().mkpath(m_downloadsDir);

    const QString finalPath = QDir(m_downloadsDir).filePath(cleanName);
    m_activeZipFile = std::make_unique<QSaveFile>(finalPath);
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
    m_zipWriteError = false;
    m_zipMagicBuf.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    QNetworkRequest req(dlUrl);
    req.setTransferTimeout(kNetworkTransferTimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"));

    QNetworkReply *reply = m_nam.get(req);
    m_activeReply = reply;
    const QPointer<QNetworkReply> replyPtr(reply);

    connect(reply, &QNetworkReply::readyRead, this, [this, replyPtr]() {
        if (!replyPtr || m_activeReply != replyPtr || !m_activeZipFile || m_zipWriteError) {
            return;
        }
        const QByteArray chunk = replyPtr->readAll();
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
                replyPtr->abort();
                return;
            }
            if (m_activeZipFile->write(m_zipMagicBuf) != m_zipMagicBuf.size()) {
                m_zipWriteError = true;
                replyPtr->abort();
                return;
            }
            m_zipMagicBuf.clear();
        } else {
            if (m_activeZipFile->write(chunk) != chunk.size()) {
                m_zipWriteError = true;
                replyPtr->abort();
            }
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [this, replyPtr](qint64 rec, qint64 tot) {
        if (!replyPtr || m_activeReply != replyPtr) {
            return;
        }
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دانلود %1 (%2 از %3)")
                                       .arg(m_downloadFileName,
                                            LibreConnect::FormatUtils::formatBytes(rec),
                                            LibreConnect::FormatUtils::formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دانلود %1 (%2)")
                                       .arg(m_downloadFileName, LibreConnect::FormatUtils::formatBytes(rec));
        }
        emit downloadStateChanged();
    });

    connect(reply, &QNetworkReply::finished, this, [this, replyPtr, finalPath, cleanName]() {
        if (!replyPtr) {
            return;
        }
        if (m_activeReply != replyPtr) {
            replyPtr->deleteLater();
            return;
        }

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const int httpStatus = replyPtr->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        // Drain any remaining bytes even if magic bytes only arrived in finished()
        const QByteArray tail = replyPtr->readAll();
        if (!tail.isEmpty() && m_activeZipFile && m_activeZipFile->isOpen() && !m_zipWriteError) {
            if (!m_zipMagicChecked) {
                m_zipMagicBuf.append(tail);
                if (m_zipMagicBuf.size() >= 4) {
                    m_zipMagicChecked = true;
                    m_zipMagicValid = m_zipMagicBuf.startsWith(QByteArray("\x50\x4B\x03\x04", 4));
                    if (m_zipMagicValid) {
                        if (m_activeZipFile->write(m_zipMagicBuf) != m_zipMagicBuf.size()) {
                            m_zipWriteError = true;
                        }
                        m_zipMagicBuf.clear();
                    }
                }
            } else if (m_zipMagicValid) {
                if (m_activeZipFile->write(tail) != tail.size()) {
                    m_zipWriteError = true;
                }
            }
        }

        const bool writeFailed = m_zipWriteError;
        const bool invalidZip = !m_zipMagicChecked || !m_zipMagicValid;

        m_activeReply = nullptr;
        m_downloading = false;
        replyPtr->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError && !invalidZip && !writeFailed) {
            cleanupActiveZipFile(true);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            emit downloadStateChanged();
            return;
        }

        if (invalidZip || httpStatus == 401 || httpStatus == 403) {
            cleanupActiveZipFile(true);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("سرور فایل ZIP معتبری برنگرداند. مطمئن شوید نشست کلاس فعال است.");
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        if (netErr != QNetworkReply::NoError || (httpStatus >= 400 && httpStatus > 0)) {
            cleanupActiveZipFile(true);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("خطا در دانلود جلسه (کد %1).").arg(httpStatus > 0 ? QString::number(httpStatus) : errStr);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        if (writeFailed || !m_activeZipFile || !m_activeZipFile->commit()) {
            cleanupActiveZipFile(true);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("ذخیرهٔ فایل ZIP در مسیر %1 ناموفق بود.").arg(finalPath);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        cleanupActiveZipFile(false);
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
        m_lastError = tr("آدرس سرور Adobe Connect معتبر نیست (مثلاً https://connect.example.edu).");
        emit lastErrorChanged();
        return;
    }
    setServerBaseUrl(origin);

    const QString trimmedRel = relativeDownloadUrl.trimmed();
    if (trimmedRel.isEmpty()) {
        m_lastError = tr("مسیر دانلود PDF در متادیتای این کلاس ثبت نشده است.");
        emit lastErrorChanged();
        return;
    }

    // Security (SSRF): resolve against origin and verify exact same scheme + host + port before sending cookies
    const QUrl originUrl(origin);
    const QUrl fullUrl = originUrl.resolved(QUrl(trimmedRel));
    const QString resolvedScheme = fullUrl.scheme().toLower();
    const bool sameOrigin =
        fullUrl.isValid()
        && (resolvedScheme == QLatin1String("http") || resolvedScheme == QLatin1String("https"))
        && resolvedScheme == originUrl.scheme().toLower()
        && fullUrl.host().compare(originUrl.host(), Qt::CaseInsensitive) == 0
        && effectivePort(fullUrl) == effectivePort(originUrl);
    if (!sameOrigin) {
        m_lastError = tr("آدرس دانلود PDF با دامنهٔ سرور دانشگاه مطابقت ندارد و مسدود شد.");
        emit lastErrorChanged();
        return;
    }

    cancelDownload();

    QNetworkRequest req(fullUrl);
    req.setTransferTimeout(kNetworkTransferTimeoutMs);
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
    const QPointer<QNetworkReply> replyPtr(reply);

    connect(reply, &QNetworkReply::downloadProgress, this, [this, replyPtr](qint64 rec, qint64 tot) {
        if (!replyPtr || m_activeReply != replyPtr) {
            return;
        }
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دریافت %1 (%2 از %3)")
                                       .arg(m_downloadFileName,
                                            LibreConnect::FormatUtils::formatBytes(rec),
                                            LibreConnect::FormatUtils::formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دریافت %1 (%2)")
                                       .arg(m_downloadFileName, LibreConnect::FormatUtils::formatBytes(rec));
        }
        emit downloadStateChanged();
    });

    connect(reply, &QNetworkReply::finished, this, [this, replyPtr, targetCtId]() {
        if (!replyPtr) {
            return;
        }
        if (m_activeReply != replyPtr) {
            replyPtr->deleteLater();
            return;
        }
        m_activeReply = nullptr;
        m_downloading = false;

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const int httpStatus = replyPtr->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = replyPtr->readAll();
        replyPtr->deleteLater();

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

        // Security (path traversal): sanitize filename and verify target stays inside m_downloadsDir
        QDir dlDir(m_downloadsDir);
        dlDir.mkpath(QStringLiteral("."));
        QString rawStem = QFileInfo(m_downloadFileName).fileName();
        if (rawStem.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
            rawStem.chop(4);
        }
        const QString safeName =
            LibreConnect::FormatUtils::sanitizeFileComponent(rawStem, QStringLiteral("slides"))
            + QStringLiteral(".pdf");

        const QString baseClean = QDir::cleanPath(dlDir.absolutePath());
        const QString outPath = QDir::cleanPath(dlDir.filePath(safeName));
        const QString dirPrefix = baseClean.endsWith(QLatin1Char('/'))
                                      ? baseClean
                                      : (baseClean + QLatin1Char('/'));
        if (!outPath.startsWith(dirPrefix)) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("مسیر ذخیرهٔ فایل PDF معتبر نیست.");
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        QSaveFile f(outPath);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
            f.cancelWriting();
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("ذخیرهٔ فایل PDF در مسیر %1 ناموفق بود.").arg(outPath);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        m_downloadProgress = 1.0;
        m_downloadStatusText = tr("فایل %1 با موفقیت دریافت شد").arg(safeName);
        emit downloadStateChanged();
        emit pdfDownloadCompleted(outPath, targetCtId);
    });
}

void WebSessionManager::cancelDownloadInternal(bool emitSignals)
{
    if (m_activeReply) {
        disconnect(m_activeReply, nullptr, this, nullptr);
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply = nullptr;
    }
    cleanupActiveZipFile(true);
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
