#include "HostCookieStore.h"
#include "ServerProfileStore.h"

#include <QDateTime>
#include <QNetworkCookieJar>
#include <QTimer>
#include <QtWebEngineCore/QWebEngineCookieStore>
#include <QtWebEngineQuick/QQuickWebEngineProfile>

#include <memory>

namespace LibreConnect {

HostCookieStore::HostCookieStore(QObject *parent)
    : QObject(parent)
{
}

bool HostCookieStore::sameCookieIdentity(const QNetworkCookie &a, const QNetworkCookie &b)
{
    const QString da = ServerProfileStore::normalizeHostKey(a.domain());
    const QString db = ServerProfileStore::normalizeHostKey(b.domain());
    return a.name() == b.name()
        && da == db
        && a.path() == b.path();
}

void HostCookieStore::trackCookieAdded(const QNetworkCookie &cookie)
{
    QNetworkCookie normalized = cookie;
    if (normalized.path().isEmpty()) {
        normalized.setPath(QStringLiteral("/"));
    }
    const QString hostKey = ServerProfileStore::normalizeHostKey(normalized.domain());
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

void HostCookieStore::trackCookieRemoved(const QNetworkCookie &cookie)
{
    const QString hostKey = ServerProfileStore::normalizeHostKey(cookie.domain());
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

void HostCookieStore::setInjectedCookie(const QNetworkCookie &cookie,
                                        const QUrl &origin,
                                        QNetworkCookieJar *jar)
{
    if (m_profile) {
        if (auto *store = m_profile->cookieStore()) {
            store->setCookie(cookie, origin);
        }
    } else {
        m_pendingInjectedCookies.emplace_back(cookie, origin);
    }
    if (jar) {
        jar->insertCookie(cookie);
    }
    trackCookieAdded(cookie);
}

void HostCookieStore::recomputeCookieCount()
{
    int total = 0;
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        total += static_cast<int>(it.value().size());
    }
    m_cookieCount = total;
    emit cookieCountChanged();
}

int HostCookieStore::cookieCountForHost(const QString &hostOrUrl) const
{
    const QString target = ServerProfileStore::normalizeHostKey(hostOrUrl);
    if (target.isEmpty()) {
        return 0;
    }
    int count = 0;
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        if (ServerProfileStore::hostMatchesDomain(target, it.key())) {
            count += static_cast<int>(it.value().size());
        }
    }
    return count;
}

QString HostCookieStore::breezeSessionForHost(const QString &hostOrUrl) const
{
    const QList<QNetworkCookie> cookies = cookiesForHost(hostOrUrl);
    const QString exactHost = ServerProfileStore::normalizeHostKey(hostOrUrl);
    QString fallback;
    for (const QNetworkCookie &c : cookies) {
        if (c.name().compare(QByteArrayLiteral("BREEZESESSION"), Qt::CaseInsensitive) == 0) {
            const QString val = QString::fromUtf8(c.value()).trimmed();
            if (!val.isEmpty()) {
                if (ServerProfileStore::normalizeHostKey(c.domain()) == exactHost) {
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

bool HostCookieStore::hasBreezeSessionForHost(const QString &hostOrUrl) const
{
    return !breezeSessionForHost(hostOrUrl).isEmpty();
}

QList<QNetworkCookie> HostCookieStore::cookiesForHost(const QString &hostOrUrl) const
{
    QList<QNetworkCookie> out;
    const QString target = ServerProfileStore::normalizeHostKey(hostOrUrl);
    if (target.isEmpty()) {
        return out;
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = m_cookiesByHost.cbegin(); it != m_cookiesByHost.cend(); ++it) {
        if (ServerProfileStore::hostMatchesDomain(target, it.key())) {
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

QList<QNetworkCookie> HostCookieStore::allCookies() const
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

QByteArray HostCookieStore::cookieHeaderForHost(const QString &hostOrUrl) const
{
    const QList<QNetworkCookie> cookies = cookiesForHost(hostOrUrl);
    if (cookies.isEmpty()) {
        return {};
    }
    const QString exactHost = ServerProfileStore::normalizeHostKey(hostOrUrl);
    QHash<QByteArray, QByteArray> merged;
    // First add parent-domain cookies, then let exact-host cookies win on duplicate names
    for (const QNetworkCookie &c : cookies) {
        if (!c.name().isEmpty() && ServerProfileStore::normalizeHostKey(c.domain()) != exactHost) {
            merged.insert(c.name(), c.value());
        }
    }
    for (const QNetworkCookie &c : cookies) {
        if (!c.name().isEmpty() && ServerProfileStore::normalizeHostKey(c.domain()) == exactHost) {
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

void HostCookieStore::setCookieJar(QNetworkCookieJar *jar)
{
    m_cookieJar = jar;
}

void HostCookieStore::attachProfile(QQuickWebEngineProfile *profile, QNetworkCookieJar *jar)
{
    m_cookieJar = jar;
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

void HostCookieStore::refreshFromProfile()
{
    if (m_profile) {
        if (auto *store = m_profile->cookieStore()) {
            store->loadAllCookies();
        }
    }
}

void HostCookieStore::clearForHost(const QString &hostOrUrl, QNetworkCookieJar *jar)
{
    const QString target = ServerProfileStore::normalizeHostKey(hostOrUrl);
    if (target.isEmpty()) {
        return;
    }

    QList<QNetworkCookie> toRemove;
    for (auto it = m_cookiesByHost.begin(); it != m_cookiesByHost.end(); ) {
        if (ServerProfileStore::hostMatchesDomain(target, it.key())) {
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
        if (jar) {
            jar->deleteCookie(cookie);
        }
    }
    recomputeCookieCount();
}

void HostCookieStore::clearAll()
{
    if (m_profile) {
        if (auto *store = m_profile->cookieStore()) {
            store->deleteAllCookies();
        }
    }
    m_cookiesByHost.clear();
    m_pendingInjectedCookies.clear();
    if (m_cookieCount != 0) {
        m_cookieCount = 0;
        emit cookieCountChanged();
    }
}

void HostCookieStore::syncCookiesForHost(const QString &hostOrUrl,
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

    const QString targetHost = ServerProfileStore::normalizeHostKey(hostOrUrl);
    const QPointer<QObject> guard(receiver);
    auto done = std::make_shared<bool>(false);
    auto conn = std::make_shared<QMetaObject::Connection>();

    const QPointer<QTimer> settleTimer(new QTimer(this));
    const QPointer<QTimer> maxTimer(new QTimer(this));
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
        if (settleTimer) {
            settleTimer->stop();
            settleTimer->deleteLater();
        }
        if (maxTimer) {
            maxTimer->stop();
            maxTimer->deleteLater();
        }
        if (!guard) {
            return;
        }
        callback();
    };

    connect(settleTimer.data(), &QTimer::timeout, this, finish);
    connect(maxTimer.data(), &QTimer::timeout, this, finish);

    *conn = connect(store, &QWebEngineCookieStore::cookieAdded, this,
                    [targetHost, settleTimer, done](const QNetworkCookie &cookie) {
                        if (*done || !settleTimer) {
                            return;
                        }
                        const bool hostMatch = targetHost.isEmpty()
                                               || ServerProfileStore::hostMatchesDomain(targetHost, cookie.domain());
                        // Keep settle window alive while Chromium streams cookies (including SSO portals)
                        settleTimer->start(hostMatch ? 80 : 60);
                    });

    store->loadAllCookies();
    settleTimer->start(m_cookieCount == 0 ? 220 : 140);
    maxTimer->start(m_cookieCount == 0 ? 600 : 400);
}

void HostCookieStore::syncIntoCookieJar(QNetworkCookieJar *jar,
                                        const QString &fallbackHost,
                                        JarSyncScope scope) const
{
    if (!jar) {
        return;
    }
    const QString fallbackDomain = ServerProfileStore::normalizeHostKey(fallbackHost);
    const QList<QNetworkCookie> sourceCookies =
        (scope == JarSyncScope::AllHosts || fallbackDomain.isEmpty())
            ? allCookies()
            : cookiesForHost(fallbackDomain);
    for (QNetworkCookie c : sourceCookies) {
        if (c.path().isEmpty()) {
            c.setPath(QStringLiteral("/"));
        }
        if (c.domain().isEmpty() && !fallbackDomain.isEmpty()) {
            c.setDomain(fallbackDomain);
        }
        jar->insertCookie(c);
    }
}

} // namespace LibreConnect
