#include "WebSessionManager.h"
#include "DeepLinkParser.h"
#include "FormatUtils.h"
#include "LiveRoomBootstrap.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>
#include <QtWebEngineCore/QWebEngineCookieStore>
#include <QtWebEngineCore/QWebEngineDownloadRequest>
#include <QtWebEngineQuick/QQuickWebEngineProfile>

#include <algorithm>

namespace {

constexpr int kNetworkTransferTimeoutMs = 30000;
constexpr int kMaxNonZipSnippetBytes = 65536;

bool looksLike404Body(const QString &bodyLower)
{
    if (bodyLower.contains(QLatin1String("not found"))
        || bodyLower.contains(QLatin1String("no-such-item"))
        || bodyLower.contains(QLatin1String("cannot find"))
        || bodyLower.contains(QLatin1String("does not exist"))) {
        return true;
    }
    static const QRegularExpression http404Re(
        QStringLiteral(R"((?:<title[^>]*>[^<]*\b404\b|\b(?:http|error|status)\s*[:/]?\s*404\b|\b404\s+(?:not\s+found|error)\b))"));
    return http404Re.match(bodyLower).hasMatch();
}

bool isLiveDebugEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
}

int effectivePort(const QUrl &url)
{
    if (url.port() > 0) {
        return url.port();
    }
    return url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0 ? 443 : 80;
}

bool isLoopbackHost(const QString &host)
{
    const QString h = host.trimmed().toLower();
    return h == QLatin1String("localhost") || h == QLatin1String("127.0.0.1") || h == QLatin1String("::1");
}

QString unescapeHtmlAttr(QString s)
{
    s.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    s.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    s.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    s.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    s.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    return s.trimmed();
}

struct DownloadFormSubmission
{
    bool found = false;
    bool isPost = false;
    QUrl targetUrl;
    QByteArray postBody;
};

DownloadFormSubmission parseDownloadFormHtml(const QString &html,
                                             const QUrl &responseUrl,
                                             const QString &host)
{
    DownloadFormSubmission out;
    const bool looksLikeSharePage =
        html.contains(QLatin1String("downloadForm"), Qt::CaseInsensitive)
        || html.contains(QLatin1String("<title>Adobe Connect File Share</title>"), Qt::CaseInsensitive);
    if (!looksLikeSharePage) {
        return out;
    }

    static const QRegularExpression formRe(
        QStringLiteral(R"(<form\b([^>]*)>(.*?)</form>)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression nameRe(
        QStringLiteral(R"(\bname\s*=\s*(?:["']([^"']*)["']|([^\s>]+)))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression actionRe(
        QStringLiteral(R"(\baction\s*=\s*(?:["']([^"']*)["']|([^\s>]+)))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression methodRe(
        QStringLiteral(R"(\bmethod\s*=\s*(?:["']([^"']*)["']|([^\s>]+)))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression inputRe(
        QStringLiteral(R"(<input\b([^>]*)>)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression valueRe(
        QStringLiteral(R"(\bvalue\s*=\s*(?:["']([^"']*)["']|([^\s>]+)))"),
        QRegularExpression::CaseInsensitiveOption);

    QString formAttrs;
    QString formBody;
    QRegularExpressionMatchIterator formIt = formRe.globalMatch(html);
    while (formIt.hasNext()) {
        const QRegularExpressionMatch m = formIt.next();
        const QString attrs = m.captured(1);
        const QRegularExpressionMatch nm = nameRe.match(attrs);
        const QString fName = nm.hasMatch() ? (!nm.captured(1).isEmpty() ? nm.captured(1) : nm.captured(2)) : QString();
        if (fName.compare(QLatin1String("downloadForm"), Qt::CaseInsensitive) == 0) {
            formAttrs = attrs;
            formBody = m.captured(2);
            break;
        }
        if (formAttrs.isEmpty()) {
            formAttrs = attrs;
            formBody = m.captured(2);
        }
    }

    QString actionRaw;
    if (!formAttrs.isEmpty()) {
        const QRegularExpressionMatch am = actionRe.match(formAttrs);
        if (am.hasMatch()) {
            actionRaw = unescapeHtmlAttr(!am.captured(1).isEmpty() ? am.captured(1) : am.captured(2));
        }
        const QRegularExpressionMatch mm = methodRe.match(formAttrs);
        if (mm.hasMatch()) {
            const QString mStr = (!mm.captured(1).isEmpty() ? mm.captured(1) : mm.captured(2)).trimmed();
            out.isPost = (mStr.compare(QLatin1String("POST"), Qt::CaseInsensitive) == 0);
        }
    }

    QList<QPair<QString, QString>> inputs;
    if (!formBody.isEmpty()) {
        QRegularExpressionMatchIterator inIt = inputRe.globalMatch(formBody);
        while (inIt.hasNext()) {
            const QString attrs = inIt.next().captured(1);
            const QRegularExpressionMatch nm = nameRe.match(attrs);
            if (!nm.hasMatch()) {
                continue;
            }
            const QString inName = unescapeHtmlAttr(!nm.captured(1).isEmpty() ? nm.captured(1) : nm.captured(2));
            if (inName.isEmpty()) {
                continue;
            }
            const QRegularExpressionMatch vm = valueRe.match(attrs);
            const QString inVal = vm.hasMatch()
                ? unescapeHtmlAttr(!vm.captured(1).isEmpty() ? vm.captured(1) : vm.captured(2))
                : QString();
            inputs.append(qMakePair(inName, inVal));
        }
    }

    QString originStr = QStringLiteral("%1://%2").arg(responseUrl.scheme().toLower(), host.toLower());
    if (responseUrl.port() > 0) {
        originStr += QStringLiteral(":%1").arg(responseUrl.port());
    }

    QUrl resolvedTarget;
    if (!actionRaw.isEmpty() && actionRaw != QLatin1String("#")) {
        const QUrl candidate = responseUrl.resolved(QUrl(actionRaw));
        resolvedTarget = WebSessionManager::resolvePdfDownloadUrl(originStr, candidate.toString());
    } else if (responseUrl.path().contains(QLatin1String("/system/download"), Qt::CaseInsensitive)) {
        // Fallback: build direct /_a7/.../source/<percent-encoded-name>?download=true
        const QUrlQuery rq(responseUrl);
        QString dlPath = rq.queryItemValue(QStringLiteral("download-url"), QUrl::FullyDecoded).trimmed();
        QString dlName = rq.queryItemValue(QStringLiteral("name"), QUrl::FullyEncoded).trimmed();
        dlName.replace(QLatin1Char('+'), QLatin1Char(' '));
        dlName = QUrl::fromPercentEncoding(dlName.toUtf8()).trimmed();
        if (!dlPath.isEmpty()) {
            if (!dlName.isEmpty() && !dlPath.endsWith(dlName, Qt::CaseInsensitive)) {
                if (!dlPath.endsWith(QLatin1Char('/'))) {
                    dlPath.append(QLatin1Char('/'));
                }
                dlPath.append(QString::fromUtf8(QUrl::toPercentEncoding(dlName)));
            }
            resolvedTarget = WebSessionManager::resolvePdfDownloadUrl(originStr, dlPath);
            if (resolvedTarget.isValid()) {
                QUrlQuery tq(resolvedTarget);
                if (!tq.hasQueryItem(QStringLiteral("download"))) {
                    tq.addQueryItem(QStringLiteral("download"), QStringLiteral("true"));
                    resolvedTarget.setQuery(tq);
                }
            }
            out.isPost = false;
        }
    }

    if (!resolvedTarget.isValid()) {
        return out;
    }

    if (out.isPost) {
        QUrlQuery postQuery;
        for (const auto &pair : inputs) {
            postQuery.addQueryItem(pair.first, pair.second);
        }
        out.postBody = postQuery.toString(QUrl::FullyEncoded).toUtf8();
    } else if (!inputs.isEmpty()) {
        QUrlQuery getQuery(resolvedTarget);
        for (const auto &pair : inputs) {
            if (!getQuery.hasQueryItem(pair.first)) {
                getQuery.addQueryItem(pair.first, pair.second);
            }
        }
        resolvedTarget.setQuery(getQuery);
    }

    out.found = true;
    out.targetUrl = resolvedTarget;
    return out;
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
    QString fallbackUrl = QStringLiteral("https://vc2.shirazu.ac.ir");
    for (const QVariant &v : std::as_const(m_serverProfiles)) {
        const QString u = normalizeServerBaseUrl(v.toMap().value(QStringLiteral("url")).toString());
        if (!u.isEmpty() && !isGenericPortalHost(u)) {
            fallbackUrl = u;
            break;
        }
    }
    m_serverBaseUrl = normalizeServerBaseUrl(
        settings.value(QStringLiteral("web/serverBaseUrl"), fallbackUrl).toString());
    if (m_serverBaseUrl.isEmpty() || isGenericPortalHost(m_serverBaseUrl)) {
        m_serverBaseUrl = fallbackUrl;
        settings.setValue(QStringLiteral("web/serverBaseUrl"), m_serverBaseUrl);
        settings.sync();
    }

    const QStringList savedConfirmed = settings.value(QStringLiteral("web/confirmedAdobeHosts")).toStringList();
    for (const QString &h : savedConfirmed) {
        const QString cleanHost = normalizeHostKey(h);
        if (!cleanHost.isEmpty() && !isGenericPortalHost(cleanHost)) {
            m_confirmedAdobeHosts.insert(cleanHost);
        }
    }

    const QString savedDlDir = settings.value(QStringLiteral("web/downloadsDir")).toString().trimmed();
    m_downloadsDir = savedDlDir.isEmpty() ? defaultDownloadsDir() : savedDlDir;
    QDir().mkpath(m_downloadsDir);
    m_recordingQueue.setBaseDownloadsDir(m_downloadsDir);

    connect(&m_recordingQueue, &RecordingQueueModel::detectedRecordingUrl,
            this, [this](const QString &recUrl) { noteVisitedUrl(QUrl(recUrl)); });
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

bool WebSessionManager::isGenericPortalHost(const QString &hostOrUrl)
{
    const QString host = normalizeHostKey(hostOrUrl);
    if (host.isEmpty()) {
        return false;
    }
    const QString firstLabel = host.section(QLatin1Char('.'), 0, 0);
    static const QRegularExpression portalLabelRe(
        QStringLiteral(R"(^(?:sess|lms|golestan|elearn|moodle|sso|cas|auth)\d*$)"));
    return portalLabelRe.match(firstLabel).hasMatch();
}

bool WebSessionManager::isConfirmedAdobeHost(const QString &hostOrUrl) const
{
    const QString host = normalizeHostKey(hostOrUrl);
    return !host.isEmpty() && m_confirmedAdobeHosts.contains(host);
}

void WebSessionManager::confirmAdobeHost(const QString &hostOrUrl)
{
    const QString host = normalizeHostKey(hostOrUrl);
    if (host.isEmpty() || isGenericPortalHost(host) || m_confirmedAdobeHosts.contains(host)) {
        return;
    }
    m_confirmedAdobeHosts.insert(host);
    QSettings settings;
    QStringList list(m_confirmedAdobeHosts.cbegin(), m_confirmedAdobeHosts.cend());
    std::sort(list.begin(), list.end());
    settings.setValue(QStringLiteral("web/confirmedAdobeHosts"), list);
    settings.sync();
}

bool WebSessionManager::isAdobeConnectServerUrl(const QUrl &url) const
{
    if (!url.isValid()) {
        return false;
    }
    const QString host = normalizeHostKey(url.host());
    if (host.isEmpty() || isGenericPortalHost(host)
        || LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(url.toString())) {
        return false;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("connectpro") || scheme == QLatin1String("adobeconnect")) {
        return true;
    }
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return false;
    }
    if (m_confirmedAdobeHosts.contains(host)) {
        return true;
    }

    return LibreConnect::FormatUtils::isLikelyAdobeConnectUrl(url.toString());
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
            if (!isGenericPortalHost(normUrl)) {
                saveServerBaseUrl(normUrl);
            }
            return true;
        }
    }

    QVariantMap item;
    item.insert(QStringLiteral("name"), cleanName);
    item.insert(QStringLiteral("url"), normUrl);
    m_serverProfiles.append(item);
    saveServerProfiles();
    emit serverProfilesChanged();
    if (!isGenericPortalHost(normUrl)) {
        saveServerBaseUrl(normUrl);
    }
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
    if (isGenericPortalHost(url)) {
        return false;
    }
    return saveServerBaseUrl(url);
}

bool WebSessionManager::saveServerBaseUrl(const QString &url)
{
    const QString norm = normalizeServerBaseUrl(url);
    if (norm.isEmpty() || isGenericPortalHost(norm)) {
        return false;
    }
    confirmAdobeHost(norm);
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

    noteVisitedUrl(parsed.isDeepLinkScheme ? QUrl(rawUrl.trimmed()) : QUrl(parsed.roomUrl));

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
    QNetworkCookie normalized = cookie;
    if (normalized.path().isEmpty()) {
        normalized.setPath(QStringLiteral("/"));
    }
    const QString hostKey = normalizeHostKey(normalized.domain());
    if (hostKey.isEmpty()) {
        return;
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const bool expired = normalized.expirationDate().isValid() && normalized.expirationDate() <= now;
    auto &list = m_cookiesByHost[hostKey];
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (sameCookieIdentity(list.at(i), normalized)) {
            if (expired) {
                list.removeAt(i);
                if (list.isEmpty()) {
                    m_cookiesByHost.remove(hostKey);
                }
            } else {
                list[i] = normalized;
            }
            recomputeCookieCount();
            return;
        }
    }
    if (!expired) {
        list.append(normalized);
        recomputeCookieCount();
    }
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

QString WebSessionManager::breezeSessionForHost(const QString &hostOrUrl) const
{
    const QList<QNetworkCookie> cookies = cookiesForHost(hostOrUrl);
    const QString exactHost = normalizeHostKey(hostOrUrl);
    QString fallback;
    for (const QNetworkCookie &c : cookies) {
        if (c.name().compare(QByteArrayLiteral("BREEZESESSION"), Qt::CaseInsensitive) == 0) {
            const QString val = QString::fromUtf8(c.value()).trimmed();
            if (!val.isEmpty()) {
                if (normalizeHostKey(c.domain()) == exactHost) {
                    return val;
                }
                if (fallback.isEmpty()) {
                    fallback = val;
                }
            }
        }
    }
    return fallback;
}

bool WebSessionManager::hasBreezeSessionForHost(const QString &hostOrUrl) const
{
    return !breezeSessionForHost(hostOrUrl).isEmpty();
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

QList<QNetworkCookie> WebSessionManager::allCookies() const
{
    QList<QNetworkCookie> out;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        for (const QNetworkCookie &c : it.value()) {
            if (c.expirationDate().isValid() && c.expirationDate() <= now) {
                continue;
            }
            out.append(c);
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
                        const bool hostMatch = targetHost.isEmpty()
                                               || targetHost == ch
                                               || targetHost.endsWith(QLatin1Char('.') + ch);
                        // Keep settle window alive while Chromium streams cookies (including SSO portals)
                        settleTimer->start(hostMatch ? 80 : 60);
                    });

    store->loadAllCookies();
    settleTimer->start(m_cookieCount == 0 ? 220 : 140);
    maxTimer->start(m_cookieCount == 0 ? 600 : 400);
}

QString WebSessionManager::liveObserverScriptSource() const
{
    return LibreConnect::LiveRoomBootstrap::observerScriptSource();
}

void WebSessionManager::noteVisitedUrl(const QUrl &url)
{
    if (!isAdobeConnectServerUrl(url)) {
        return;
    }
    const QString host = normalizeHostKey(url.host());
    confirmAdobeHost(host);

    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("connectpro") || scheme == QLatin1String("adobeconnect")) {
        const ParsedDeepLink parsed = DeepLinkParser::parse(url.toString());
        if (parsed.valid && !isGenericPortalHost(parsed.host)) {
            setServerBaseUrl(parsed.originUrl);
        }
        return;
    }

    QUrl normalized = url;
    if (scheme == QLatin1String("http") && !isLoopbackHost(host)) {
        normalized.setScheme(QStringLiteral("https"));
        if (normalized.port() == 80) {
            normalized.setPort(-1);
        }
    }
    setServerBaseUrl(normalized.toString());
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
    const QString trimmedUrl = recordingUrl.trimmed();
    if (LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(trimmedUrl)) {
        m_lastError = tr("این لینک یک صفحهٔ واسط سامانهٔ آموزشی (LMS/مودل) است، نه آدرس مستقیم ضبط ادوبی کانکت. ابتدا لینک را در «نمای وب» باز کنید.");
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
            ? tr("این صفحه یا آدرس یک کلاس ضبط‌شدهٔ پشتیبانی‌شدهٔ ادوبی کانکت نیست (مسیر ضبط یا فایل ZIP شناسایی نشد).")
            : tr("آدرس فعلی یک کلاس ضبط‌شدهٔ معتبر ادوبی کانکت نیست.");
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Zip] invalid/unsupported url=%1 reason=%2")
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(trimmedUrl),
                                          validHttp ? QStringLiteral("no-recording-slug") : QStringLiteral("invalid-url"));
        }
        emit lastErrorChanged();
        return;
    }

    const QString cleanName = LibreConnect::FormatUtils::sanitizeFileComponent(titleHint, slug) + QStringLiteral(".zip");
    const QString host = normalizeHostKey(candidates.constFirst().host());

    cancelDownload();
    const int zipSerial = ++m_zipRequestSerial;
    QDir().mkpath(m_downloadsDir);
    const QString finalPath = QDir(m_downloadsDir).filePath(cleanName);

    m_downloading = true;
    m_downloadFileName = cleanName;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("در حال همگام‌سازی نشست و دانلود %1...").arg(cleanName);
    m_lastError.clear();
    emit lastErrorChanged();
    emit downloadStateChanged();

    syncCookiesForHost(host, this, [this, zipSerial, candidates, host, finalPath, cleanName, trimmedUrl]() {
        if (zipSerial != m_zipRequestSerial || !m_downloading) {
            return;
        }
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
    if (zipSerial != m_zipRequestSerial || !m_downloading || attemptIdx < 0 || attemptIdx >= candidates.size()) {
        return;
    }

    const QUrl dlUrl = candidates.at(attemptIdx);
    const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(recordingUrl);

    cleanupActiveZipFile(true);
    m_activeZipFile = std::make_unique<QSaveFile>(finalPath);
    if (!m_activeZipFile->open(QIODevice::WriteOnly)) {
        m_activeZipFile.reset();
        m_downloading = false;
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        m_lastError = tr("ساخت فایل در پوشهٔ %1 ناموفق بود.").arg(m_downloadsDir);
        emit lastErrorChanged();
        emit downloadStateChanged();
        return;
    }

    if (m_cookieJar) {
        const QList<QNetworkCookie> allSessionCookies = allCookies();
        for (QNetworkCookie c : allSessionCookies) {
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
            if (c.domain().isEmpty()) {
                c.setDomain(host);
            }
            m_cookieJar->insertCookie(c);
        }
    }

    m_downloadStatusText = tr("در حال دانلود %1...").arg(cleanName);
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
    auto nonZipSnippet = std::make_shared<QByteArray>();

    connect(reply, &QNetworkReply::redirected, this, [redirectCount](const QUrl &url) {
        ++(*redirectCount);
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Zip] redirect #%1 -> %2")
                                     .arg(*redirectCount)
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(url.toString()));
        }
    });

    connect(reply, &QNetworkReply::readyRead, this, [this, replyPtr, nonZipSnippet]() {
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
                *nonZipSnippet = m_zipMagicBuf.left(kMaxNonZipSnippetBytes);
                m_zipMagicBuf.clear();
                if (nonZipSnippet->size() >= kMaxNonZipSnippetBytes) {
                    replyPtr->abort();
                }
                return;
            }
            if (m_activeZipFile->write(m_zipMagicBuf) != m_zipMagicBuf.size()) {
                m_zipWriteError = true;
                replyPtr->abort();
                return;
            }
            m_zipMagicBuf.clear();
        } else if (m_zipMagicValid) {
            if (m_activeZipFile->write(chunk) != chunk.size()) {
                m_zipWriteError = true;
                replyPtr->abort();
            }
        } else {
            if (nonZipSnippet->size() < kMaxNonZipSnippetBytes) {
                nonZipSnippet->append(chunk.left(kMaxNonZipSnippetBytes - nonZipSnippet->size()));
            }
            if (nonZipSnippet->size() >= kMaxNonZipSnippetBytes) {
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

    connect(reply, &QNetworkReply::finished, this,
            [this, replyPtr, zipSerial, candidates, attemptIdx, host, finalPath, cleanName, recordingUrl, slug, redirectCount, nonZipSnippet]() {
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
                    } else {
                        *nonZipSnippet = m_zipMagicBuf.left(kMaxNonZipSnippetBytes);
                        m_zipMagicBuf.clear();
                    }
                } else {
                    *nonZipSnippet = m_zipMagicBuf.left(kMaxNonZipSnippetBytes);
                }
            } else if (m_zipMagicValid) {
                if (m_activeZipFile->write(tail) != tail.size()) {
                    m_zipWriteError = true;
                }
            } else if (nonZipSnippet->size() < kMaxNonZipSnippetBytes) {
                nonZipSnippet->append(tail.left(kMaxNonZipSnippetBytes - nonZipSnippet->size()));
            }
        } else if (!m_zipMagicChecked && !m_zipMagicBuf.isEmpty()) {
            *nonZipSnippet = m_zipMagicBuf.left(kMaxNonZipSnippetBytes);
        }

        const bool writeFailed = m_zipWriteError;
        const bool validZip = m_zipMagicChecked && m_zipMagicValid;
        const bool abortedOnNonZip = (!validZip && !nonZipSnippet->isEmpty() && netErr == QNetworkReply::OperationCanceledError);

        m_activeReply = nullptr;
        replyPtr->deleteLater();

        if (netErr == QNetworkReply::OperationCanceledError && !abortedOnNonZip && !writeFailed && !validZip) {
            // Cancelled before any non-ZIP body arrived
            m_downloading = false;
            cleanupActiveZipFile(true);
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            emit downloadStateChanged();
            return;
        }

        if (validZip && !writeFailed && (netErr == QNetworkReply::NoError) && (httpStatus == 0 || httpStatus < 400)) {
            m_downloading = false;
            if (!m_activeZipFile || !m_activeZipFile->commit()) {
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
            return;
        }

        const QString bodyLower = QString::fromUtf8(*nonZipSnippet).toLower();
        const bool isLogin = isLoginLikeHtml(httpStatus, finalUrl, bodyLower);
        const bool isExplicit404 = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
        const bool isSoft404 = !isLogin && (httpStatus == 200 || httpStatus == 0) && looksLike404Body(bodyLower);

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
            cleanupActiveZipFile(true);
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
                .arg(nonZipSnippet->size())
                .arg(reasonTag);
        }

        m_downloading = false;
        cleanupActiveZipFile(true);

        if (writeFailed) {
            m_downloadProgress = 0.0;
            m_downloadStatusText.clear();
            m_lastError = tr("ذخیرهٔ فایل ZIP در مسیر %1 ناموفق بود.").arg(finalPath);
            emit lastErrorChanged();
            emit downloadStateChanged();
            return;
        }

        failZipDownload(httpStatus,
                        abortedOnNonZip ? QNetworkReply::NoError : netErr,
                        errStr,
                        finalUrl,
                        contentType,
                        *nonZipSnippet,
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

    const QString bodyLower = QString::fromUtf8(rawSnippet).toLower();
    const bool isLogin = isLoginLikeHtml(httpStatus, finalUrl, bodyLower);
    const bool isExplicit404 = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
    const bool isSoft404 = !isLogin && (httpStatus == 200 || httpStatus == 0) && looksLike404Body(bodyLower);
    const bool isForbidden = httpStatus == 403
        || netErr == QNetworkReply::ContentAccessDenied
        || bodyLower.contains(QLatin1String("access denied"))
        || bodyLower.contains(QLatin1String("not authorized"))
        || (bodyLower.contains(QLatin1String("no-access")) && !bodyLower.contains(QLatin1String("no-login")));
    const bool isAuthRequired = httpStatus == 401
        || netErr == QNetworkReply::AuthenticationRequiredError
        || bodyLower.contains(QLatin1String("no-login"))
        || isLogin;

    if (isExplicit404 || isSoft404) {
        m_lastError = tr("فایل ZIP این جلسه روی سرور پیدا نشد (کد ۴۰۴) — سرور مسیر /output/%1.zip را ارائه نمی‌دهد یا دانشگاه از فرمت/مسیر دیگری برای ضبط استفاده می‌کند.")
                          .arg(slug.isEmpty() ? QStringLiteral("<slug>") : slug);
    } else if (isForbidden) {
        m_lastError = tr("دسترسی به فایل ZIP این جلسه مجاز نیست (کد ۴۰۳) — مطمئن شوید با حسابی وارد شده‌اید که مجوز دانلود این کلاس را دارد.");
    } else if (isAuthRequired) {
        m_lastError = tr("نشست کاربری منقضی شده یا سرور صفحهٔ ورود برگرداند (%1) — لطفاً در تب «کلاس آنلاین» دوباره وارد سامانهٔ دانشگاه شوید.")
                          .arg(httpStatus > 0 ? tr("کد %1").arg(httpStatus) : tr("نیازمند ورود"));
    } else if (LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(finalUrl)
               || ((httpStatus == 200 || httpStatus == 0)
                   && netErr == QNetworkReply::NoError
                   && (contentType.contains(QLatin1String("html"), Qt::CaseInsensitive)
                       || bodyLower.contains(QLatin1String("<html"))
                       || !rawSnippet.isEmpty()))) {
        m_lastError = tr("پاسخ سرور یک آرشیو ZIP ادوبی کانکت نبود (صفحهٔ وب غیرپشتیبانی‌شده یا سرور غیرادوبی‌کانکت).");
    } else if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
        m_lastError = tr("خطا در دانلود جلسه (%1).")
                          .arg(httpStatus > 0 ? tr("کد %1").arg(httpStatus) : errStr);
    } else {
        m_lastError = tr("سرور فایل ZIP معتبری برنگرداند (نوع: %1).").arg(contentType.isEmpty() ? QStringLiteral("نامشخص") : contentType);
    }

    emit lastErrorChanged();
    emit downloadStateChanged();
}

QUrl WebSessionManager::resolvePdfDownloadUrl(const QString &serverBaseUrl,
                                            const QString &relativeOrAbsoluteUrl,
                                            QString *errorOut)
{
    const QString normOrigin = normalizeServerBaseUrl(serverBaseUrl);
    if (normOrigin.isEmpty()) {
        if (errorOut) {
            *errorOut = tr("آدرس سرور Adobe Connect معتبر نیست (مثلاً https://connect.example.edu).");
        }
        return {};
    }

    QUrl originUrl(normOrigin);
    if (originUrl.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0
        && !isLoopbackHost(originUrl.host())) {
        originUrl.setScheme(QStringLiteral("https"));
        if (originUrl.port() == 80) {
            originUrl.setPort(-1);
        }
    }

    const QString trimmedRel = relativeOrAbsoluteUrl.trimmed();
    if (trimmedRel.isEmpty()) {
        if (errorOut) {
            *errorOut = tr("مسیر دانلود PDF در متادیتای این کلاس ثبت نشده است.");
        }
        return {};
    }

    QUrl candidate(trimmedRel);
    if (candidate.isValid() && !candidate.isRelative()) {
        if (candidate.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0
            && !isLoopbackHost(candidate.host())) {
            candidate.setScheme(QStringLiteral("https"));
            if (candidate.port() == 80) {
                candidate.setPort(-1);
            }
        }
    }

    const QUrl fullUrl = originUrl.resolved(candidate);
    const QString resolvedScheme = fullUrl.scheme().toLower();
    const bool sameOrigin =
        fullUrl.isValid()
        && (resolvedScheme == QLatin1String("http") || resolvedScheme == QLatin1String("https"))
        && resolvedScheme == originUrl.scheme().toLower()
        && fullUrl.host().compare(originUrl.host(), Qt::CaseInsensitive) == 0
        && effectivePort(fullUrl) == effectivePort(originUrl);
    if (!sameOrigin) {
        if (errorOut) {
            *errorOut = tr("آدرس دانلود PDF با دامنهٔ سرور دانشگاه مطابقت ندارد و مسدود شد.");
        }
        return {};
    }

    return fullUrl;
}

QNetworkRequest WebSessionManager::buildPdfRequest(const QUrl &url, const QString &host) const
{
    if (m_cookieJar) {
        const QList<QNetworkCookie> hostCookies = cookiesForHost(host);
        for (QNetworkCookie c : hostCookies) {
            if (c.path().isEmpty()) {
                c.setPath(QStringLiteral("/"));
            }
            if (c.domain().isEmpty()) {
                c.setDomain(host);
            }
            m_cookieJar->insertCookie(c);
        }
    }

    QNetworkRequest req(url);
    req.setTransferTimeout(kNetworkTransferTimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, LibreConnect::LiveRoomBootstrap::defaultChromeUserAgent());

    const QByteArray cookieHeader = cookieHeaderForHost(host);
    if (!cookieHeader.isEmpty()) {
        req.setRawHeader("Cookie", cookieHeader);
    }

    QString referer = QStringLiteral("%1://%2").arg(url.scheme().toLower(), host.toLower());
    if (url.port() > 0) {
        referer += QStringLiteral(":%1").arg(url.port());
    }
    referer += QLatin1Char('/');
    req.setRawHeader("Referer", referer.toUtf8());
    return req;
}

bool WebSessionManager::extractPdfFromZipBytes(const QByteArray &zipBytes, QByteArray &pdfBytesOut)
{
    if (!zipBytes.startsWith("PK\x03\x04")) {
        return false;
    }

    QTemporaryDir tmpDir;
    if (!tmpDir.isValid()) {
        return false;
    }

    const QString zipPath = tmpDir.filePath(QStringLiteral("payload.zip"));
    const QString extractDir = tmpDir.filePath(QStringLiteral("extracted"));
    if (!QDir().mkpath(extractDir)) {
        return false;
    }

    {
        QFile zf(zipPath);
        if (!zf.open(QIODevice::WriteOnly) || zf.write(zipBytes) != zipBytes.size()) {
            return false;
        }
    }

    bool extractedOk = false;
#ifdef Q_OS_WIN
    const QString nativeZip = QDir::toNativeSeparators(zipPath);
    const QString nativeDest = QDir::toNativeSeparators(extractDir);
    const auto isAsciiOnly = [](const QString &s) {
        return std::all_of(s.cbegin(), s.cend(), [](QChar c) { return c.unicode() < 0x80U; });
    };
    if (isAsciiOnly(nativeZip) && isAsciiOnly(nativeDest)) {
        QProcess tarProc;
        tarProc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), nativeZip, QStringLiteral("-C"), nativeDest});
        if (tarProc.waitForFinished(30000)
            && tarProc.exitStatus() == QProcess::NormalExit
            && tarProc.exitCode() == 0
            && !QDir(extractDir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty()) {
            extractedOk = true;
        }
    }
    if (!extractedOk) {
        QProcess psProc;
        QString psExe = QStandardPaths::findExecutable(QStringLiteral("powershell"));
        if (psExe.isEmpty()) {
            const QString sysRoot = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"));
            const QString sysPs = QDir(sysRoot).filePath(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
            psExe = QFileInfo::exists(sysPs) ? sysPs : QStringLiteral("powershell");
        }
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("LC_ZIP_PATH"), nativeZip);
        env.insert(QStringLiteral("LC_DEST_DIR"), nativeDest);
        psProc.setProcessEnvironment(env);

        const QString psScript = QStringLiteral(
            "$ErrorActionPreference = 'Stop'; "
            "Add-Type -AssemblyName System.IO.Compression.FileSystem; "
            "$destFull = [System.IO.Path]::GetFullPath($env:LC_DEST_DIR); "
            "$destPrefix = $destFull.TrimEnd('\\', '/') + '\\'; "
            "[System.IO.Directory]::CreateDirectory($destFull) | Out-Null; "
            "$zip = [System.IO.Compression.ZipFile]::OpenRead($env:LC_ZIP_PATH); "
            "try { "
            "  foreach ($entry in $zip.Entries) { "
            "    $rel = $entry.FullName.Replace('/', '\\'); "
            "    $target = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($destFull, $rel)); "
            "    if (-not ($target.StartsWith($destPrefix, [System.StringComparison]::OrdinalIgnoreCase) -or $target.Equals($destFull, [System.StringComparison]::OrdinalIgnoreCase))) { "
            "      throw ('Unsafe zip entry: ' + $entry.FullName) "
            "    } "
            "    if ([string]::IsNullOrEmpty($entry.Name) -or $entry.FullName.EndsWith('/') -or $entry.FullName.EndsWith('\\')) { "
            "      [System.IO.Directory]::CreateDirectory($target) | Out-Null; "
            "      continue "
            "    } "
            "    $parent = [System.IO.Path]::GetDirectoryName($target); "
            "    if ($parent) { [System.IO.Directory]::CreateDirectory($parent) | Out-Null } "
            "    [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true) "
            "  } "
            "} finally { $zip.Dispose() }");
        const QByteArray utf16le(reinterpret_cast<const char *>(psScript.utf16()),
                                 static_cast<qsizetype>(psScript.size() * sizeof(char16_t)));
        psProc.start(psExe,
                     {QStringLiteral("-NoProfile"),
                      QStringLiteral("-EncodedCommand"),
                      QString::fromLatin1(utf16le.toBase64())});
        extractedOk = psProc.waitForFinished(30000)
            && psProc.exitStatus() == QProcess::NormalExit
            && psProc.exitCode() == 0;
    }
#else
    QProcess proc;
    proc.start(QStringLiteral("unzip"), {QStringLiteral("-oq"), zipPath, QStringLiteral("-d"), extractDir});
    extractedOk = proc.waitForFinished(30000)
        && proc.exitStatus() == QProcess::NormalExit
        && proc.exitCode() == 0;
#endif
    if (!extractedOk) {
        return false;
    }

    QString fallbackCandidate;
    QDirIterator it(extractDir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            continue;
        }
        if (f.peek(5) != "%PDF-") {
            continue;
        }
        if (path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
            pdfBytesOut = f.readAll();
            return pdfBytesOut.startsWith("%PDF-");
        }
        if (fallbackCandidate.isEmpty()) {
            fallbackCandidate = path;
        }
    }

    if (!fallbackCandidate.isEmpty()) {
        QFile f(fallbackCandidate);
        if (f.open(QIODevice::ReadOnly)) {
            pdfBytesOut = f.readAll();
            return pdfBytesOut.startsWith("%PDF-");
        }
    }
    return false;
}

void WebSessionManager::setWebEnginePdfBridgeReady(bool ready)
{
    m_webEnginePdfBridgeReady = ready;
}

bool WebSessionManager::isLoginLikeHtml(int httpStatus, const QString &finalUrl, const QString &bodyLower)
{
    if (httpStatus == 401) {
        return true;
    }
    const QString lowerUrl = finalUrl.toLower();
    if (lowerUrl.contains(QLatin1String("/system/login"))
        || lowerUrl.contains(QLatin1String("/cas/login"))
        || lowerUrl.contains(QLatin1String("/cas/"))
        || lowerUrl.contains(QLatin1String("/login/index.php"))
        || lowerUrl.contains(QLatin1String("/saml/"))
        || lowerUrl.contains(QLatin1String("/oauth2/"))
        || lowerUrl.contains(QLatin1String("/openid-connect/"))
        || lowerUrl.contains(QLatin1String("/auth/realms/"))
        || lowerUrl.contains(QLatin1String("/sso/"))) {
        return true;
    }
    const QString finalHost = QUrl(finalUrl).host().trimmed().toLower();
    const QString firstLabel = finalHost.section(QLatin1Char('.'), 0, 0);
    if (firstLabel == QLatin1String("sso")
        || firstLabel == QLatin1String("cas")
        || firstLabel == QLatin1String("auth")
        || firstLabel == QLatin1String("login")) {
        return true;
    }
    static const QRegularExpression pwdInputRe(QStringLiteral(R"(type\s*=\s*["']?password\b)"));
    return bodyLower.contains(QLatin1String("/system/login"))
        || bodyLower.contains(QLatin1String("adobe connect central login"))
        || bodyLower.contains(QLatin1String("adobe connect login"))
        || bodyLower.contains(QLatin1String("samlrequest"))
        || bodyLower.contains(QLatin1String("samlresponse"))
        || (bodyLower.contains(QLatin1String("adobe connect")) && bodyLower.contains(QLatin1String("login")))
        || (bodyLower.contains(QLatin1String("login")) && bodyLower.contains(QLatin1String("password")))
        || (bodyLower.contains(QLatin1String("username")) && bodyLower.contains(QLatin1String("password")))
        || (bodyLower.contains(QStringLiteral("نام کاربری"))
            && (bodyLower.contains(QStringLiteral("رمز"))
                || bodyLower.contains(QStringLiteral("کلمه عبور"))
                || bodyLower.contains(QStringLiteral("گذرواژه"))))
        || pwdInputRe.match(bodyLower).hasMatch();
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

    const QString bodyLower = QString::fromUtf8(rawData.left(16384)).toLower();
    const bool isExplicitNotFound = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
    const bool isLoginLike = isLoginLikeHtml(httpStatus, finalUrl, bodyLower);
    const bool isZipWithoutPdf = rawData.startsWith("PK\x03\x04");
    const bool isSoftNotFound = !isLoginLike && (httpStatus == 200 || httpStatus == 0) && looksLike404Body(bodyLower);
    const bool isForbidden = httpStatus == 403
        || netErr == QNetworkReply::ContentAccessDenied
        || bodyLower.contains(QLatin1String("access denied"))
        || bodyLower.contains(QLatin1String("not authorized"))
        || bodyLower.contains(QLatin1String("no-access"));

    if (isZipWithoutPdf) {
        m_lastError = tr("فایل ZIP دریافت‌شده از سرور فاقد فایل PDF معتبر بود.");
    } else if (isExplicitNotFound || isSoftNotFound) {
        m_lastError = tr("فایل PDF در این سرور پیدا نشد (کد ۴۰۴) — اگر این کلاس روی سرور دیگری (مثلاً vc1 به‌جای vc2) برگزار شده، آدرس سرور بالا را تغییر دهید.");
    } else if (isForbidden) {
        m_lastError = tr("دسترسی به فایل PDF روی این سرور مجاز نیست (کد ۴۰۳) — مطمئن شوید با حسابی وارد شده‌اید که به این کلاس دسترسی دارد.");
    } else if (isLoginLike) {
        m_lastError = tr("سرور به‌جای فایل PDF صفحهٔ ورود برگرداند. ابتدا در تب «کلاس آنلاین» وارد سامانهٔ دانشگاه شوید و دوباره امتحان کنید.");
    } else if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
        m_lastError = tr("خطا در دریافت فایل از سرور (کد %1).")
                          .arg(httpStatus > 0 ? QString::number(httpStatus) : errStr);
    } else {
        m_lastError = tr("پاسخ سرور فایل PDF معتبر نبود (نوع: %1، حجم: %2 بایت).")
                          .arg(contentType.isEmpty() ? QStringLiteral("نامشخص") : contentType)
                          .arg(rawData.size());
    }
    emit lastErrorChanged();
    emit downloadStateChanged();
    if (isLoginLike || isForbidden) {
        emit pdfDownloadNeedsLogin(m_lastError);
    }
}

void WebSessionManager::saveVerifiedPdfBytes(const QByteArray &pdfData, const QString &fileName, int targetCtId)
{
    m_webPdfPending = false;
    m_webPdfDownloadAccepted = false;
    m_webPdfTempDir.reset();
    m_downloading = false;

    // Security (path traversal): sanitize filename and verify target stays inside m_downloadsDir
    QDir dlDir(m_downloadsDir);
    dlDir.mkpath(QStringLiteral("."));
    QString rawStem = QFileInfo(fileName).fileName();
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
    if (!f.open(QIODevice::WriteOnly) || f.write(pdfData) != pdfData.size() || !f.commit()) {
        f.cancelWriting();
        m_downloadProgress = 0.0;
        m_downloadStatusText.clear();
        m_lastError = tr("ذخیرهٔ فایل PDF در مسیر %1 ناموفق بود.").arg(outPath);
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
    m_downloadStatusText = tr("فایل %1 با موفقیت دریافت شد").arg(safeName);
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
    m_downloadStatusText = tr("در حال دریافت %1 با نشست مرورگر...").arg(fileName);
    emit downloadStateChanged();

    const int serial = m_pdfRequestSerial;
    qInfo().noquote() << "[PdfDownload] delegating to WebEngine profile jar:" << targetUrl.toString(QUrl::RemoveUserInfo);
    emit webEnginePdfRequested(targetUrl, serial);

    QTimer::singleShot(45000, this, [this, serial]() {
        if (!m_webPdfPending || m_webPdfDownloadAccepted || serial != m_pdfRequestSerial) {
            return;
        }
        emit webEnginePdfCancelRequested();
        failPdfDownload(0,
                        QNetworkReply::TimeoutError,
                        tr("زمان انتظار برای پاسخ مرورگر به پایان رسید"),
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
    m_downloadStatusText = tr("در حال دریافت %1...").arg(m_webPdfFileName);
    emit downloadStateChanged();

    const QPointer<QWebEngineDownloadRequest> dlPtr(dl);
    const int reqSerial = m_pdfRequestSerial;
    const QString fileName = m_webPdfFileName;
    const int targetCtId = m_webPdfTargetCtId;

    auto updateProgress = [this, dlPtr, reqSerial, fileName]() {
        if (!dlPtr || m_activeWebDownload != dlPtr || reqSerial != m_pdfRequestSerial) {
            return;
        }
        const qint64 rec = dlPtr->receivedBytes();
        const qint64 tot = dlPtr->totalBytes();
        if (tot > 0) {
            m_downloadProgress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_downloadStatusText = tr("در حال دریافت %1 (%2 از %3)")
                                       .arg(fileName,
                                            LibreConnect::FormatUtils::formatBytes(rec),
                                            LibreConnect::FormatUtils::formatBytes(tot));
        } else {
            m_downloadProgress = -1.0;
            m_downloadStatusText = tr("در حال دریافت %1 (%2)")
                                       .arg(fileName, LibreConnect::FormatUtils::formatBytes(rec));
        }
        emit downloadStateChanged();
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
    qInfo().noquote() << "[PdfDownload WebEngine] HTML loaded instead of download url=" << pageUrl.toString()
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
    qInfo().noquote() << "[PdfDownload WebEngine] loadFailed url=" << pageUrl.toString() << "err=" << errorString;
    failPdfDownload(0,
                    QNetworkReply::UnknownNetworkError,
                    errorString.isEmpty() ? tr("خطای مرورگر") : errorString,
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
    const QString baseInput = serverBaseUrl.trimmed().isEmpty() ? m_serverBaseUrl : serverBaseUrl;
    const QUrl fullUrl = resolvePdfDownloadUrl(baseInput, relativeDownloadUrl, &errMsg);
    if (!fullUrl.isValid()) {
        m_lastError = errMsg;
        emit lastErrorChanged();
        return;
    }

    QString normServer = QStringLiteral("%1://%2").arg(fullUrl.scheme().toLower(), fullUrl.host().toLower());
    if (fullUrl.port() > 0) {
        normServer += QStringLiteral(":%1").arg(fullUrl.port());
    }

    cancelDownload();
    const int reqSerial = ++m_pdfRequestSerial;
    m_webEnginePdfTried = false;

    const QString host = fullUrl.host().toLower();
    m_pendingPdfOrigin = normServer;
    m_pendingPdfHost = host;

    m_downloading = true;
    m_downloadFileName = fileName.isEmpty() ? QStringLiteral("slides.pdf") : fileName;
    m_downloadProgress = 0.0;
    m_downloadStatusText = tr("در حال دریافت %1 از سرور دانشگاه...").arg(m_downloadFileName);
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
            auto redactUrl = [](QString u) {
                static const QRegularExpression sessRe(QStringLiteral(R"(([?&]session=)[^&]+)"),
                                                       QRegularExpression::CaseInsensitiveOption);
                return u.replace(sessRe, QStringLiteral("\\1<redacted>"));
            };
            QString preview = QString::fromUtf8(rawData.left(250)).simplified();
            if (preview.isEmpty() && !rawData.isEmpty()) {
                preview = QStringLiteral("hex:") + QString::fromLatin1(rawData.left(32).toHex(' '));
            }
            qInfo().noquote() << "[PdfDownload] stage=" << attemptStage
                              << "req=" << redactUrl(attemptUrl.toString())
                              << "final=" << redactUrl(finalUrl)
                              << "status=" << httpStatus
                              << "netErr=" << static_cast<int>(netErr)
                              << "contentType=" << contentType
                              << "cookies=" << cookiesForHost(host).size()
                              << "hasBreeze=" << (breezeSession.isEmpty() ? 0 : 1)
                              << "bytes=" << rawData.size()
                              << "preview=" << preview;

            if (formHopsRemaining > 0 && netErr == QNetworkReply::NoError && httpStatus == 200) {
                const QString htmlStr = QString::fromUtf8(rawData);
                const DownloadFormSubmission form = parseDownloadFormHtml(htmlStr, replyUrl, host);
                if (form.found && form.targetUrl.isValid()) {
                    qInfo().noquote() << "[PdfDownload] following downloadForm ("
                                      << (form.isPost ? "POST" : "GET")
                                      << ") ->" << redactUrl(form.targetUrl.toString());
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
            const bool isLoginLike = isLoginLikeHtml(httpStatus, finalUrl, bodyLower);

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
