#include "DeepLinkParser.h"

#include <QCoreApplication>
#include <QUrl>
#include <QStringList>
#include <QUrlQuery>

namespace {

constexpr qsizetype kMaxInputLength = 4096;
constexpr qsizetype kMinSessionTokenLen = 4;
constexpr qsizetype kMaxSessionTokenLen = 512;

bool containsControlChars(const QString &s)
{
    for (const QChar ch : s) {
        const ushort code = ch.unicode();
        if (code < 0x20 || code == 0x7F) {
            return true;
        }
    }
    return false;
}

bool isForbiddenScheme(const QString &lowerScheme)
{
    return lowerScheme == QLatin1String("javascript")
        || lowerScheme == QLatin1String("file")
        || lowerScheme == QLatin1String("data")
        || lowerScheme == QLatin1String("blob")
        || lowerScheme == QLatin1String("ftp")
        || lowerScheme == QLatin1String("about")
        || lowerScheme == QLatin1String("chrome")
        || lowerScheme == QLatin1String("vbscript");
}

} // namespace

bool DeepLinkParser::isConnectDeepLink(const QString &raw)
{
    const QString s = raw.trimmed();
    return s.startsWith(QLatin1String("connectpro://"), Qt::CaseInsensitive)
        || s.startsWith(QLatin1String("adobeconnect://"), Qt::CaseInsensitive);
}

bool DeepLinkParser::isSupportedUrlInput(const QString &raw)
{
    const QString s = raw.trimmed();
    if (s.isEmpty() || s.size() > kMaxInputLength || containsControlChars(s)) {
        return false;
    }
    if (isConnectDeepLink(s)
        || s.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        || s.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)) {
        return true;
    }
    // Reject any other explicit scheme (e.g. file://, javascript:, mailto:)
    const qsizetype colon = s.indexOf(QLatin1Char(':'));
    const qsizetype slash = s.indexOf(QLatin1Char('/'));
    if (colon > 0 && (slash < 0 || colon < slash)) {
        // Allow host:port/path only when the part after ':' begins with a digit
        if (colon + 1 >= s.size() || !s.at(colon + 1).isDigit()) {
            return false;
        }
    }
    return s.contains(QLatin1Char('.'));
}

bool DeepLinkParser::isValidHost(const QString &host)
{
    if (host.isEmpty() || host.size() > 253) {
        return false;
    }
    if (host.startsWith(QLatin1Char('.')) || host.endsWith(QLatin1Char('.'))
        || host.contains(QLatin1String(".."))) {
        return false;
    }
    const QStringList labels = host.split(QLatin1Char('.'));
    for (const QString &label : labels) {
        if (label.isEmpty() || label.size() > 63
            || label.startsWith(QLatin1Char('-')) || label.endsWith(QLatin1Char('-'))) {
            return false;
        }
        for (const QChar ch : label) {
            const ushort c = ch.unicode();
            const bool ok = (c >= 'a' && c <= 'z')
                         || (c >= 'A' && c <= 'Z')
                         || (c >= '0' && c <= '9')
                         || c == '-';
            if (!ok) {
                return false;
            }
        }
    }
    return true;
}

bool DeepLinkParser::isValidSessionToken(const QString &token)
{
    if (token.size() < kMinSessionTokenLen || token.size() > kMaxSessionTokenLen) {
        return false;
    }
    for (const QChar ch : token) {
        const ushort c = ch.unicode();
        if (c <= 0x20 || c >= 0x7F) {
            return false;
        }
        if (c == ';' || c == ',' || c == '"' || c == '\\') {
            return false;
        }
    }
    return true;
}

ParsedDeepLink DeepLinkParser::parse(const QString &raw)
{
    ParsedDeepLink out;
    QString trimmed = raw.trimmed();

    if (trimmed.isEmpty()) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "The entered URL is empty.");
        return out;
    }
    if (trimmed.size() > kMaxInputLength) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "The URL exceeds the maximum allowed length.");
        return out;
    }
    if (containsControlChars(trimmed)) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "The URL contains invalid characters.");
        return out;
    }

    // Handle bare host/room inputs (e.g., "connect.example.edu/myroom")
    QString parseInput = trimmed;
    const bool hasScheme = trimmed.contains(QLatin1String("://"));
    if (!hasScheme) {
        const qsizetype colon = trimmed.indexOf(QLatin1Char(':'));
        const qsizetype slash = trimmed.indexOf(QLatin1Char('/'));
        if (colon > 0 && (slash < 0 || colon < slash)) {
            const QString maybeScheme = trimmed.left(colon).toLower();
            if (isForbiddenScheme(maybeScheme) || colon + 1 >= trimmed.size() || !trimmed.at(colon + 1).isDigit()) {
                out.errorMessage = QCoreApplication::translate("DeepLinkParser", "This URL protocol is not supported.");
                return out;
            }
        }
        parseInput = QStringLiteral("https://") + trimmed;
    }

    const QUrl url(parseInput, QUrl::TolerantMode);
    if (!url.isValid()) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "The URL format is invalid.");
        return out;
    }

    const QString lowerScheme = url.scheme().toLower();
    if (isForbiddenScheme(lowerScheme)) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "This URL protocol is not allowed.");
        return out;
    }

    const bool deepLink = (lowerScheme == QLatin1String("connectpro")
                        || lowerScheme == QLatin1String("adobeconnect"));
    const bool httpLike = (lowerScheme == QLatin1String("https")
                        || lowerScheme == QLatin1String("http"));
    if (!deepLink && !httpLike) {
        out.errorMessage = QCoreApplication::translate(
            "DeepLinkParser",
            "Only https://, http://, connectpro://, and adobeconnect:// URLs are supported.");
        return out;
    }

    // Prevent userinfo host-spoofing (e.g. connectpro://trusted.edu@evil.com/room)
    if (!url.userInfo().isEmpty()) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "The URL contains an invalid username section.");
        return out;
    }

    const QString host = url.host().toLower();
    if (!isValidHost(host)) {
        out.errorMessage = QCoreApplication::translate("DeepLinkParser", "The server domain name is invalid.");
        return out;
    }

    bool useHttps = (lowerScheme != QLatin1String("http"));
    QString extractedSession;
    bool extractedFromBreezeSession = false;
    QString extractedGuest;

    const QUrlQuery inQuery(url);
    QUrlQuery outQuery;
    const auto items = inQuery.queryItems(QUrl::FullyDecoded);
    for (const auto &pair : items) {
        const QString keyLower = pair.first.toLower();
        if (keyLower == QLatin1String("session") || keyLower == QLatin1String("breezesession")) {
            const QString candidate = pair.second.trimmed();
            if (isValidSessionToken(candidate)) {
                const bool isBreezeKey = (keyLower == QLatin1String("breezesession"));
                if (isBreezeKey || !extractedFromBreezeSession) {
                    extractedSession = candidate;
                    if (isBreezeKey) {
                        extractedFromBreezeSession = true;
                    }
                }
            }
            // Strip session token from visible roomUrl so it does not leak in URL bar / history
            continue;
        }
        if (deepLink && keyLower == QLatin1String("proto")) {
            if (pair.second.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0) {
                useHttps = false;
            }
            continue;
        }
        if (deepLink && (keyLower == QLatin1String("launcher") || keyLower == QLatin1String("html-view"))) {
            continue;
        }
        if (keyLower == QLatin1String("guestname")) {
            extractedGuest = pair.second.trimmed();
        }
        outQuery.addQueryItem(pair.first, pair.second);
    }

    // Force HTML5 view when arriving via connectpro:// so QtWebEngine does not bounce back into connectpro://
    if (deepLink) {
        outQuery.addQueryItem(QStringLiteral("html-view"), QStringLiteral("true"));
    }

    const QString targetScheme = useHttps ? QStringLiteral("https") : QStringLiteral("http");
    const int port = url.port();

    QUrl origin;
    origin.setScheme(targetScheme);
    origin.setHost(host);
    if (port > 0) {
        origin.setPort(port);
    }

    QUrl room = origin;
    const QString path = url.path();
    room.setPath(path.isEmpty() ? QStringLiteral("/") : path);
    if (!outQuery.isEmpty()) {
        room.setQuery(outQuery);
    }

    out.valid = true;
    out.isDeepLinkScheme = deepLink;
    out.useHttps = useHttps;
    out.port = port;
    out.scheme = lowerScheme;
    out.host = host;
    out.originUrl = origin.toString(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment);
    out.roomUrl = room.toString(QUrl::FullyEncoded);
    out.sessionToken = extractedSession;
    out.guestName = extractedGuest;
    return out;
}
