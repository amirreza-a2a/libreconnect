#pragma once

#include <QSet>
#include <QString>
#include <QUrl>
#include <QVariantList>

namespace LibreConnect {

class ServerProfileStore
{
public:
    struct ProfileChangeResult
    {
        bool ok = false;
        bool profilesChanged = false;
        bool baseUrlChanged = false;
    };

    ServerProfileStore() = default;

    // Static URL & host classification helpers
    static QString normalizeServerBaseUrl(const QString &raw);
    static QString normalizeHostKey(const QString &hostOrUrl);
    static int effectivePort(const QUrl &url);
    static bool isLoopbackHost(const QString &host);
    static QString originFromUrl(const QUrl &url, const QString &hostOverride = QString());
    static bool isGenericPortalHost(const QString &hostOrUrl);
    static bool hostMatchesDomain(const QString &targetHost, const QString &cookieDomain);
    static QUrl resolveSameOriginUrl(const QString &serverBaseUrl,
                                     const QString &relativeOrAbsoluteUrl,
                                     QString *errorOut = nullptr);

    // Response classification
    static bool looksLike404Body(const QString &bodyLower);
    static bool isLoginLikeHtml(int httpStatus, const QString &finalUrl, const QString &bodyLower);

    // QSettings-backed persistence
    void load();
    QString serverBaseUrl() const { return m_serverBaseUrl; }
    QString activeHost() const { return normalizeHostKey(m_serverBaseUrl); }
    QVariantList serverProfiles() const { return m_serverProfiles; }

    bool saveServerBaseUrl(const QString &url, bool *changedOut = nullptr);
    ProfileChangeResult addProfile(const QString &name, const QString &url);
    bool removeProfile(int index);
    bool selectProfile(int index, bool *baseUrlChangedOut = nullptr);

    void confirmAdobeHost(const QString &hostOrUrl);
    bool isConfirmedAdobeHost(const QString &hostOrUrl) const;
    bool isAdobeConnectServerUrl(const QUrl &url) const;
    bool noteAdobeUrl(const QUrl &url);

private:
    void loadServerProfiles();
    void saveServerProfiles() const;

    QString m_serverBaseUrl;
    QVariantList m_serverProfiles;
    QSet<QString> m_confirmedAdobeHosts;
};

} // namespace LibreConnect
