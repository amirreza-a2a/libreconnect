#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <functional>
#include <utility>

class QNetworkCookieJar;
class QQuickWebEngineProfile;

namespace LibreConnect {

class HostCookieStore : public QObject
{
    Q_OBJECT

public:
    explicit HostCookieStore(QObject *parent = nullptr);

    static bool sameCookieIdentity(const QNetworkCookie &a, const QNetworkCookie &b);

    void trackCookieAdded(const QNetworkCookie &cookie);
    void trackCookieRemoved(const QNetworkCookie &cookie);
    void setInjectedCookie(const QNetworkCookie &cookie, const QUrl &origin, QNetworkCookieJar *jar);

    int cookieCount() const { return m_cookieCount; }
    int cookieCountForHost(const QString &hostOrUrl) const;
    QString breezeSessionForHost(const QString &hostOrUrl) const;
    bool hasBreezeSessionForHost(const QString &hostOrUrl) const;
    QList<QNetworkCookie> cookiesForHost(const QString &hostOrUrl) const;
    QList<QNetworkCookie> allCookies() const;
    QByteArray cookieHeaderForHost(const QString &hostOrUrl) const;

    enum class JarSyncScope
    {
        MatchingHost,
        AllHosts
    };

    void attachProfile(QQuickWebEngineProfile *profile, QNetworkCookieJar *jar);
    void setCookieJar(QNetworkCookieJar *jar);
    void refreshFromProfile();
    void clearForHost(const QString &hostOrUrl, QNetworkCookieJar *jar);
    void clearAll();
    void syncCookiesForHost(const QString &hostOrUrl,
                            QObject *receiver,
                            const std::function<void()> &callback);
    void syncIntoCookieJar(QNetworkCookieJar *jar,
                           const QString &fallbackHost = QString(),
                           JarSyncScope scope = JarSyncScope::MatchingHost) const;

signals:
    void cookieCountChanged();

private:
    void recomputeCookieCount();

    QPointer<QQuickWebEngineProfile> m_profile;
    QPointer<QNetworkCookieJar> m_cookieJar;
    QHash<QString, QList<QNetworkCookie>> m_cookiesByHost;
    QList<std::pair<QNetworkCookie, QUrl>> m_pendingInjectedCookies;
    int m_cookieCount = 0;
};

} // namespace LibreConnect
