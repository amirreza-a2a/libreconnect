#include "ServerProfileStore.h"
#include "DeepLinkParser.h"
#include "FormatUtils.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <utility>

namespace LibreConnect {

QString ServerProfileStore::normalizeServerBaseUrl(const QString &raw)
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

QString ServerProfileStore::normalizeHostKey(const QString &hostOrUrl)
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

int ServerProfileStore::effectivePort(const QUrl &url)
{
    if (url.port() > 0) {
        return url.port();
    }
    return url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0 ? 443 : 80;
}

bool ServerProfileStore::isLoopbackHost(const QString &host)
{
    const QString h = host.trimmed().toLower();
    return h == QLatin1String("localhost") || h == QLatin1String("127.0.0.1") || h == QLatin1String("::1");
}

QString ServerProfileStore::originFromUrl(const QUrl &url, const QString &hostOverride)
{
    const QString host = hostOverride.isEmpty() ? url.host().toLower() : hostOverride.toLower();
    QString origin = QStringLiteral("%1://%2").arg(url.scheme().toLower(), host);
    if (url.port() > 0) {
        origin += QStringLiteral(":%1").arg(url.port());
    }
    return origin;
}

bool ServerProfileStore::isGenericPortalHost(const QString &hostOrUrl)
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

bool ServerProfileStore::hostMatchesDomain(const QString &targetHost, const QString &cookieDomain)
{
    const QString target = normalizeHostKey(targetHost);
    const QString domain = normalizeHostKey(cookieDomain);
    if (target.isEmpty() || domain.isEmpty()) {
        return false;
    }
    return target == domain || target.endsWith(QLatin1Char('.') + domain);
}

QUrl ServerProfileStore::resolveSameOriginUrl(const QString &serverBaseUrl,
                                              const QString &relativeOrAbsoluteUrl,
                                              QString *errorOut)
{
    const QString normOrigin = normalizeServerBaseUrl(serverBaseUrl);
    if (normOrigin.isEmpty()) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate(
                "WebSessionManager",
                "Invalid Adobe Connect server URL (for example, https://connect.example.edu).");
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
            *errorOut = QCoreApplication::translate(
                "WebSessionManager",
                "PDF download path is missing from this class's metadata.");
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
            *errorOut = QCoreApplication::translate(
                "WebSessionManager",
                "PDF download URL does not match the university server domain and was blocked.");
        }
        return {};
    }

    return fullUrl;
}

bool ServerProfileStore::looksLike404Body(const QString &bodyLower)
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

bool ServerProfileStore::isLoginLikeHtml(int httpStatus, const QString &finalUrl, const QString &bodyLower)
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

void ServerProfileStore::load()
{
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

    m_confirmedAdobeHosts.clear();
    const QStringList savedConfirmed = settings.value(QStringLiteral("web/confirmedAdobeHosts")).toStringList();
    for (const QString &h : savedConfirmed) {
        const QString cleanHost = normalizeHostKey(h);
        if (!cleanHost.isEmpty() && !isGenericPortalHost(cleanHost)) {
            m_confirmedAdobeHosts.insert(cleanHost);
        }
    }
}

void ServerProfileStore::loadServerProfiles()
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
        p1.insert(QStringLiteral("name"),
                  QCoreApplication::translate("WebSessionManager", "Shiraz University (vc2)"));
        p1.insert(QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir"));
        loaded.append(p1);

        QVariantMap p2;
        p2.insert(QStringLiteral("name"),
                  QCoreApplication::translate("WebSessionManager", "Shiraz SESS Portal (SESS)"));
        p2.insert(QStringLiteral("url"), QStringLiteral("https://sess.shirazu.ac.ir"));
        loaded.append(p2);
    }

    m_serverProfiles = loaded;
}

void ServerProfileStore::saveServerProfiles() const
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

bool ServerProfileStore::saveServerBaseUrl(const QString &url, bool *changedOut)
{
    if (changedOut) {
        *changedOut = false;
    }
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
        if (changedOut) {
            *changedOut = true;
        }
    }
    return true;
}

ServerProfileStore::ProfileChangeResult ServerProfileStore::addProfile(const QString &name, const QString &url)
{
    ProfileChangeResult res;
    const QString normUrl = normalizeServerBaseUrl(url);
    if (normUrl.isEmpty()) {
        return res;
    }
    QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        cleanName = normalizeHostKey(normUrl);
    }

    bool updatedExisting = false;
    for (int i = 0; i < static_cast<int>(m_serverProfiles.size()); ++i) {
        const QVariantMap existing = m_serverProfiles.at(i).toMap();
        if (existing.value(QStringLiteral("url")).toString().compare(normUrl, Qt::CaseInsensitive) == 0) {
            QVariantMap updated = existing;
            updated.insert(QStringLiteral("name"), cleanName);
            m_serverProfiles[i] = updated;
            updatedExisting = true;
            break;
        }
    }

    if (!updatedExisting) {
        QVariantMap item;
        item.insert(QStringLiteral("name"), cleanName);
        item.insert(QStringLiteral("url"), normUrl);
        m_serverProfiles.append(item);
    }

    saveServerProfiles();
    res.ok = true;
    res.profilesChanged = true;
    if (!isGenericPortalHost(normUrl)) {
        saveServerBaseUrl(normUrl, &res.baseUrlChanged);
    }
    return res;
}

bool ServerProfileStore::removeProfile(int index)
{
    if (index < 0 || index >= static_cast<int>(m_serverProfiles.size())) {
        return false;
    }
    m_serverProfiles.removeAt(index);
    saveServerProfiles();
    return true;
}

bool ServerProfileStore::selectProfile(int index, bool *baseUrlChangedOut)
{
    if (baseUrlChangedOut) {
        *baseUrlChangedOut = false;
    }
    if (index < 0 || index >= static_cast<int>(m_serverProfiles.size())) {
        return false;
    }
    const QString url = m_serverProfiles.at(index).toMap().value(QStringLiteral("url")).toString();
    if (isGenericPortalHost(url)) {
        return false;
    }
    return saveServerBaseUrl(url, baseUrlChangedOut);
}

void ServerProfileStore::confirmAdobeHost(const QString &hostOrUrl)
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

bool ServerProfileStore::isConfirmedAdobeHost(const QString &hostOrUrl) const
{
    const QString host = normalizeHostKey(hostOrUrl);
    return !host.isEmpty() && m_confirmedAdobeHosts.contains(host);
}

bool ServerProfileStore::isAdobeConnectServerUrl(const QUrl &url) const
{
    if (!url.isValid()) {
        return false;
    }
    const QString host = normalizeHostKey(url.host());
    if (host.isEmpty() || isGenericPortalHost(host)
        || FormatUtils::isLikelyLmsWrapperUrl(url.toString())) {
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

    return FormatUtils::isLikelyAdobeConnectUrl(url.toString());
}

bool ServerProfileStore::noteAdobeUrl(const QUrl &url)
{
    if (!isAdobeConnectServerUrl(url)) {
        return false;
    }
    const QString host = normalizeHostKey(url.host());
    confirmAdobeHost(host);

    bool changed = false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("connectpro") || scheme == QLatin1String("adobeconnect")) {
        const ParsedDeepLink parsed = DeepLinkParser::parse(url.toString());
        if (parsed.valid && !isGenericPortalHost(parsed.host)) {
            saveServerBaseUrl(parsed.originUrl, &changed);
        }
        return changed;
    }

    QUrl normalized = url;
    if (scheme == QLatin1String("http") && !isLoopbackHost(host)) {
        normalized.setScheme(QStringLiteral("https"));
        if (normalized.port() == 80) {
            normalized.setPort(-1);
        }
    }
    saveServerBaseUrl(normalized.toString(), &changed);
    return changed;
}

} // namespace LibreConnect
