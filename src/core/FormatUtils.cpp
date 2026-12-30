#include "FormatUtils.h"
#include "DeepLinkParser.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrlQuery>

namespace LibreConnect::FormatUtils {

namespace {

bool isSafeSlugSegment(const QString &seg)
{
    const QString s = seg.trimmed();
    if (s.isEmpty() || s == QLatin1String(".") || s == QLatin1String("..") || s.size() > 64) {
        return false;
    }
    static const QRegularExpression safeRe(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._-]{1,63}$)"));
    if (!safeRe.match(s).hasMatch()) {
        return false;
    }
    const QString lower = s.toLower();
    static const QSet<QString> nonSlugExts = {
        QStringLiteral(".php"), QStringLiteral(".aspx"), QStringLiteral(".ashx"),
        QStringLiteral(".jsp"), QStringLiteral(".jspx"), QStringLiteral(".html"),
        QStringLiteral(".htm"), QStringLiteral(".js"), QStringLiteral(".css"),
        QStringLiteral(".png"), QStringLiteral(".jpg"), QStringLiteral(".jpeg"),
        QStringLiteral(".gif"), QStringLiteral(".svg"), QStringLiteral(".pdf"),
        QStringLiteral(".zip")
    };
    for (const QString &ext : nonSlugExts) {
        if (lower.endsWith(ext)) {
            return false;
        }
    }
    if (lower == QLatin1String("output") || lower == QLatin1String("default")
        || lower == QLatin1String("login") || lower == QLatin1String("logout")
        || lower == QLatin1String("index") || lower == QLatin1String("source")
        || lower == QLatin1String("list") || lower == QLatin1String("view")
        || lower == QLatin1String("edit") || lower == QLatin1String("new")
        || lower == QLatin1String("create") || lower == QLatin1String("dashboard")
        || lower == QLatin1String("home") || lower == QLatin1String("settings")
        || lower == QLatin1String("help") || lower == QLatin1String("search")
        || lower == QLatin1String("all") || lower == QLatin1String("calendar")
        || lower == QLatin1String("users") || lower == QLatin1String("courses")
        || lower == QLatin1String("profile") || lower == QLatin1String("admin")
        || lower == QLatin1String("error")) {
        return false;
    }
    return true;
}

bool isGenericDeploymentPrefix(const QString &seg)
{
    const QString lower = seg.trimmed().toLower();
    return lower == QLatin1String("ac")
        || lower == QLatin1String("vc")
        || lower == QLatin1String("adobeconnect")
        || lower == QLatin1String("connect")
        || lower == QLatin1String("breeze");
}

bool isRecordingMarkerSegment(const QString &seg)
{
    const QString lower = seg.trimmed().toLower();
    static const QSet<QString> markers = {
        QStringLiteral("recording"),
        QStringLiteral("recordings"),
        QStringLiteral("record"),
        QStringLiteral("rec"),
        QStringLiteral("meeting"),
        QStringLiteral("meetings"),
        QStringLiteral("meet"),
        QStringLiteral("room"),
        QStringLiteral("rooms"),
        QStringLiteral("class"),
        QStringLiteral("classes"),
        QStringLiteral("session"),
        QStringLiteral("sessions"),
        QStringLiteral("playback"),
        QStringLiteral("archive")
    };
    return markers.contains(lower);
}

bool isAllLetterAdobeRecordingSlug(const QString &seg)
{
    static const QRegularExpression pAlphaSlugRe(
        QStringLiteral(R"(^p[a-z]{10,12}$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (!pAlphaSlugRe.match(seg).hasMatch()) {
        return false;
    }
    const QString lower = seg.toLower();
    static const QSet<QString> commonWords = {
        QStringLiteral("participant"),
        QStringLiteral("participants"),
        QStringLiteral("permissions"),
        QStringLiteral("preferences"),
        QStringLiteral("presentation"),
        QStringLiteral("presentations"),
        QStringLiteral("programming"),
        QStringLiteral("publication"),
        QStringLiteral("publications"),
        QStringLiteral("proceedings"),
        QStringLiteral("performance"),
        QStringLiteral("placeholder"),
        QStringLiteral("partnership"),
        QStringLiteral("partnerships"),
        QStringLiteral("prerecorded")
    };
    return !commonWords.contains(lower);
}

bool isAdobeInternalTopSegment(const QString &seg)
{
    const QString lower = seg.trimmed().toLower();
    static const QRegularExpression accountRe(QStringLiteral(R"(^_a\d*$)"));
    if (accountRe.match(lower).hasMatch()) {
        return true;
    }
    return lower == QLatin1String("system")
        || lower == QLatin1String("common")
        || lower == QLatin1String("api")
        || lower == QLatin1String("admin")
        || lower == QLatin1String("app")
        || lower == QLatin1String("servlet")
        || lower == QLatin1String("static")
        || lower == QLatin1String("assets");
}

bool findOutputZipInSegments(const QStringList &segs, qsizetype *outputIdxOut, QString *zipStemOut)
{
    for (qsizetype i = 0; i + 1 < segs.size(); ++i) {
        if (segs.at(i).compare(QLatin1String("output"), Qt::CaseInsensitive) == 0
            && segs.at(i + 1).endsWith(QLatin1String(".zip"), Qt::CaseInsensitive)) {
            const QString file = segs.at(i + 1);
            const QString stem = file.left(file.size() - 4);
            if (stem.isEmpty()) {
                continue;
            }
            if (outputIdxOut) {
                *outputIdxOut = i;
            }
            if (zipStemOut) {
                *zipStemOut = stem;
            }
            return true;
        }
    }
    return false;
}

QString originString(const QUrl &u)
{
    const QString scheme = u.scheme().toLower();
    QString origin = scheme + QStringLiteral("://") + u.host().toLower();
    if (u.port() > 0) {
        origin += QStringLiteral(":%1").arg(u.port());
    }
    return origin;
}

bool isLikelyAdobeConnectHostPrefix(const QString &host)
{
    const QString firstLabel = host.trimmed().toLower().section(QLatin1Char('.'), 0, 0);
    static const QRegularExpression adobeHostRe(
        QStringLiteral(R"(^(?:vc|ac|connect|adobeconnect|breeze)\d*$)"));
    return adobeHostRe.match(firstLabel).hasMatch();
}

bool isGenericPortalHostPrefix(const QString &host)
{
    const QString firstLabel = host.trimmed().toLower().section(QLatin1Char('.'), 0, 0);
    static const QRegularExpression portalLabelRe(
        QStringLiteral(R"(^(?:sess|lms|golestan|elearn|moodle|sso|cas|auth)\d*$)"));
    return portalLabelRe.match(firstLabel).hasMatch();
}

bool hasQueryKey(const QUrl &url, QLatin1String targetKeyLower)
{
    const QUrlQuery q(url);
    const auto items = q.queryItems(QUrl::FullyDecoded);
    for (const auto &pair : items) {
        if (pair.first.compare(targetKeyLower, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

bool hasAdobeSessionQuerySignal(const QUrl &url)
{
    if (!url.isValid() || !url.hasQuery()) {
        return false;
    }
    const bool adobeHost = isLikelyAdobeConnectHostPrefix(url.host());
    const QUrlQuery q(url);
    const auto items = q.queryItems(QUrl::FullyDecoded);
    for (const auto &pair : items) {
        const QString keyLower = pair.first.toLower();
        const QString val = pair.second.trimmed();
        if (keyLower == QLatin1String("pbmode")) {
            return true;
        }
        if (keyLower == QLatin1String("breezesession") && DeepLinkParser::isValidSessionToken(val)) {
            return true;
        }
        if (keyLower == QLatin1String("session") && DeepLinkParser::isValidSessionToken(val)) {
            if (val.startsWith(QLatin1String("breez"), Qt::CaseInsensitive) || adobeHost) {
                return true;
            }
        }
    }
    return false;
}

QUrl appendSessionQueryIfPresent(const QUrl &url, const QString &token)
{
    if (!url.isValid() || token.isEmpty()) {
        return url;
    }
    if (hasQueryKey(url, QLatin1String("session"))
        || hasQueryKey(url, QLatin1String("breezesession"))) {
        return url;
    }
    QUrl out = url;
    QUrlQuery q(out);
    q.addQueryItem(QStringLiteral("session"), token);
    out.setQuery(q);
    return out;
}

} // namespace

QString formatBytes(qint64 bytes)
{
    if (bytes < 0) {
        bytes = 0;
    }

    QString raw;
    if (bytes < 1024) {
        raw = QStringLiteral("%1 B").arg(bytes);
    } else if (bytes < 1024 * 1024) {
        raw = QStringLiteral("%1 KB").arg(QString::number(static_cast<double>(bytes) / 1024.0, 'f', 1));
    } else {
        raw = QStringLiteral("%1 MB").arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 2));
    }
    return QStringLiteral("\u2066%1\u2069").arg(raw);
}

QString sanitizeFileComponent(const QString &raw, const QString &fallback)
{
    QString s = raw.trimmed();
    // Normalize Arabic yeh/kaf to Persian yeh/kaf
    s.replace(QChar(0x064A), QChar(0x06CC));
    s.replace(QChar(0x0643), QChar(0x06A9));

    // Convert line breaks and tabs to spaces before stripping remaining control chars
    static const QRegularExpression wsControlRe(QStringLiteral(R"([\r\n\t]+)"));
    s.replace(wsControlRe, QStringLiteral(" "));

    // Strip ASCII control characters (0x00-0x1F and 0x7F)
    static const QRegularExpression controlRe(QStringLiteral("[\\x{0000}-\\x{001F}\\x{007F}]+"));
    s.remove(controlRe);

    // Replace illegal Windows/POSIX filename characters
    static const QRegularExpression illegalRe(QStringLiteral(R"([\\/:*?"<>|]+)"));
    s.replace(illegalRe, QStringLiteral("-"));

    // Collapse consecutive whitespace
    static const QRegularExpression multiSpaceRe(QStringLiteral(R"(\s+)"));
    s.replace(multiSpaceRe, QStringLiteral(" "));
    s = s.trimmed();

    auto stripEdges = [](QString &str) {
        while (!str.isEmpty() && (str.startsWith(QLatin1Char('.')) || str.startsWith(QLatin1Char('-')) || str.startsWith(QLatin1Char(' ')))) {
            str.remove(0, 1);
        }
        while (!str.isEmpty() && (str.endsWith(QLatin1Char('.')) || str.endsWith(QLatin1Char('-')) || str.endsWith(QLatin1Char(' ')))) {
            str.chop(1);
        }
    };

    stripEdges(s);

    if (s.size() > 96) {
        s = s.left(96);
        stripEdges(s);
    }

    if (s.isEmpty()) {
        return fallback;
    }

    // Prefix Windows reserved device names (CON, PRN, AUX, NUL, COM1-9, LPT1-9)
    static const QRegularExpression reservedRe(
        QStringLiteral(R"(^(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))"),
        QRegularExpression::CaseInsensitiveOption);
    if (reservedRe.match(s).hasMatch()) {
        s.prepend(QLatin1Char('_'));
    }

    return s;
}

QString normalizeForCourseMatch(const QString &raw, bool zwnjToSpace)
{
    QString s = raw;
    // Normalize Arabic yeh/alef-maksura and kaf to Persian yeh/kaf
    s.replace(QChar(0x064A), QChar(0x06CC));
    s.replace(QChar(0x0649), QChar(0x06CC));
    s.replace(QChar(0x0643), QChar(0x06A9));
    // Normalize zero-width non-joiner / zero-width space
    if (zwnjToSpace) {
        s.replace(QChar(0x200C), QLatin1Char(' '));
        s.replace(QChar(0x200B), QLatin1Char(' '));
    } else {
        s.remove(QChar(0x200C));
        s.remove(QChar(0x200B));
    }

    static const QRegularExpression multiSpaceRe(QStringLiteral(R"(\s+)"));
    s.replace(multiSpaceRe, QStringLiteral(" "));
    return s.trimmed().toLower();
}

bool validateLibraryEntryName(const QString &raw,
                              bool stripZipExt,
                              QString *cleanOut,
                              QString *errorOut)
{
    auto fail = [errorOut](const QString &msg) {
        if (errorOut) {
            *errorOut = msg;
        }
        return false;
    };

    QString s = raw.trimmed();
    if (stripZipExt && s.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive)) {
        s.chop(4);
        s = s.trimmed();
    }

    if (s.isEmpty()) {
        return fail(QCoreApplication::translate("FormatUtils", "Name cannot be empty."));
    }
    if (s == QLatin1String(".") || s == QLatin1String("..")) {
        return fail(QCoreApplication::translate("FormatUtils", "The entered name is invalid."));
    }
    if (s.contains(QLatin1Char('/')) || s.contains(QLatin1Char('\\'))) {
        return fail(QCoreApplication::translate("FormatUtils", "Name must not contain path separators (/ or \\)."));
    }

    for (const QChar ch : s) {
        const ushort u = ch.unicode();
        if (u <= 0x1F || u == 0x7F) {
            return fail(QCoreApplication::translate("FormatUtils", "Name contains invalid control characters."));
        }
    }

    static const QRegularExpression winIllegalRe(QStringLiteral(R"([<>:"|?*])"));
    if (winIllegalRe.match(s).hasMatch()) {
        return fail(QCoreApplication::translate("FormatUtils", "Name must not contain illegal characters (< > : \" | ? *)."));
    }

    if (s.endsWith(QLatin1Char('.'))) {
        return fail(QCoreApplication::translate("FormatUtils", "Name must not end with a period."));
    }

    static const QRegularExpression reservedRe(
        QStringLiteral(R"(^(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))"),
        QRegularExpression::CaseInsensitiveOption);
    if (reservedRe.match(s).hasMatch()) {
        return fail(QCoreApplication::translate("FormatUtils", "This name is reserved by the operating system."));
    }

    if (s.size() > 120) {
        return fail(QCoreApplication::translate("FormatUtils", "Name cannot exceed 120 characters."));
    }

    if (cleanOut) {
        *cleanOut = s;
    }
    if (errorOut) {
        errorOut->clear();
    }
    return true;
}

bool isLikelyLmsWrapperUrl(const QString &urlStr)
{
    const QUrl u(urlStr.trimmed());
    if (!u.isValid() || u.host().isEmpty()) {
        return false;
    }
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return false;
    }
    const QString lowerPath = u.path().toLower();
    const QString lowerQuery = u.query().toLower();

    static const QRegularExpression outputZipRe(
        QStringLiteral(R"(/output/[^/]+\.zip$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (outputZipRe.match(lowerPath).hasMatch()) {
        return false;
    }

    if (lowerPath.contains(QLatin1String("/mod/adobeconnect/"))
        || lowerPath.contains(QLatin1String("/mod/onlineclass/"))
        || lowerPath.contains(QLatin1String("/mod/url/"))
        || lowerPath.contains(QLatin1String("/mod/lti/"))
        || lowerPath.contains(QLatin1String("/mod/page/"))
        || lowerPath.contains(QLatin1String("/mod/resource/"))
        || lowerPath.contains(QLatin1String("/mod/bigbluebuttonbn/"))
        || lowerPath.contains(QLatin1String("/course/view.php"))
        || lowerPath.contains(QLatin1String("/login/index.php"))
        || lowerPath.contains(QLatin1String("/sess/script/"))
        || lowerPath.contains(QLatin1String("/sess/service/"))
        || lowerPath.contains(QLatin1String("/cas/login"))
        || lowerPath.contains(QLatin1String("/oauth2/"))
        || lowerPath.contains(QLatin1String("/saml/"))) {
        return true;
    }

    static const QRegularExpression scriptExtRe(
        QStringLiteral(R"(\.(?:php|aspx?|ashx|jsp|jspx|do|cgi)(?:/|$))"),
        QRegularExpression::CaseInsensitiveOption);
    if (scriptExtRe.match(lowerPath).hasMatch()) {
        return true;
    }

    if (lowerPath.contains(QLatin1String("/moodle/"))
        || lowerPath.contains(QLatin1String("/elearn/"))
        || lowerPath.contains(QLatin1String("/course/"))
        || lowerPath.contains(QLatin1String("/auth/realms/"))
        || lowerPath.contains(QLatin1String("/openid-connect/"))) {
        return true;
    }

    const QString firstLabel = u.host().trimmed().toLower().section(QLatin1Char('.'), 0, 0);
    static const QRegularExpression portalHostRe(
        QStringLiteral(R"(^(?:sess|lms|golestan|elearn|moodle|sso|cas|auth)\d*$)"));
    if (portalHostRe.match(firstLabel).hasMatch()) {
        return true;
    }

    if ((lowerPath.contains(QLatin1String("/login")) || lowerPath.contains(QLatin1String("/sso")))
        && !lowerPath.contains(QLatin1String("/system/login"))
        && (lowerQuery.contains(QLatin1String("redirect="))
            || lowerQuery.contains(QLatin1String("returnurl="))
            || lowerQuery.contains(QLatin1String("service=")))) {
        return true;
    }

    return false;
}

bool isLikelyAdobeConnectUrl(const QString &urlStr)
{
    if (isLikelyLmsWrapperUrl(urlStr)) {
        return false;
    }
    const QUrl u(urlStr.trimmed());
    if (!u.isValid() || u.host().isEmpty()) {
        return false;
    }
    const QString scheme = u.scheme().toLower();
    if (scheme == QLatin1String("connectpro") || scheme == QLatin1String("adobeconnect")) {
        return true;
    }
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return false;
    }

    const QString path = u.path();
    const QString lowerPath = path.toLower();
    const QString lowerQuery = u.query().toLower();

    if (lowerPath.contains(QLatin1String("/system/"))
        || lowerPath.contains(QLatin1String("/common/"))
        || lowerPath.contains(QLatin1String("/api/xml"))) {
        return true;
    }

    static const QRegularExpression accountPathRe(
        QStringLiteral(R"((?:^|/)_a\d*(?:/|$))"),
        QRegularExpression::CaseInsensitiveOption);
    if (accountPathRe.match(path).hasMatch()) {
        return true;
    }

    static const QRegularExpression outputZipRe(
        QStringLiteral(R"(/output/[^/]+\.zip$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (outputZipRe.match(lowerPath).hasMatch()) {
        return true;
    }

    if (!extractRecordingSlug(urlStr).isEmpty()) {
        return true;
    }

    return lowerQuery.contains(QLatin1String("html-view="))
        || lowerQuery.contains(QLatin1String("pbmode="))
        || lowerQuery.contains(QLatin1String("session=breez"))
        || lowerQuery.contains(QLatin1String("breezesession="))
        || lowerQuery.contains(QLatin1String("appinstance="))
        || lowerQuery.contains(QLatin1String("swfurl="))
        || lowerQuery.contains(QLatin1String("download-url="))
        || lowerQuery.contains(QLatin1String("launcher="));
}

QString extractSessionTokenFromUrl(const QUrl &url)
{
    if (!url.isValid()) {
        return {};
    }
    const QUrlQuery q(url);
    const auto items = q.queryItems(QUrl::FullyDecoded);
    QString fallback;
    for (const auto &pair : items) {
        const QString keyLower = pair.first.toLower();
        if (keyLower == QLatin1String("session") || keyLower == QLatin1String("breezesession")) {
            const QString candidate = pair.second.trimmed();
            if (DeepLinkParser::isValidSessionToken(candidate)) {
                if (keyLower == QLatin1String("breezesession")) {
                    return candidate;
                }
                if (fallback.isEmpty()) {
                    fallback = candidate;
                }
            }
        }
    }
    return fallback;
}

QString extractRecordingSlug(const QString &urlStr)
{
    const QUrl u(urlStr.trimmed());
    if (!u.isValid() || u.host().isEmpty()) {
        return {};
    }
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return {};
    }
    if (isLikelyLmsWrapperUrl(urlStr)) {
        return {};
    }

    const QStringList segs = u.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segs.isEmpty()) {
        return {};
    }

    qsizetype outputIdx = -1;
    QString zipStem;
    if (findOutputZipInSegments(segs, &outputIdx, &zipStem)) {
        if (outputIdx > 0) {
            const QString &parentSeg = segs.at(outputIdx - 1);
            if (!isGenericDeploymentPrefix(parentSeg)
                && !isRecordingMarkerSegment(parentSeg)
                && !isAdobeInternalTopSegment(parentSeg)
                && isSafeSlugSegment(parentSeg)) {
                return parentSeg;
            }
        }
        if (isSafeSlugSegment(zipStem)) {
            return zipStem;
        }
        return {};
    }

    if (isAdobeInternalTopSegment(segs.constFirst())) {
        return {};
    }

    static const QRegularExpression pSlugRe(
        QStringLiteral(R"(^p(?=[a-z0-9]{6,20}$)[a-z0-9]*\d[a-z0-9]*$)"),
        QRegularExpression::CaseInsensitiveOption);
    for (qsizetype i = 0; i < segs.size(); ++i) {
        const QString &seg = segs.at(i);
        if (isAdobeInternalTopSegment(seg)) {
            return {};
        }
        if (pSlugRe.match(seg).hasMatch()) {
            if (i + 1 < segs.size() && segs.at(i + 1).compare(QLatin1String("source"), Qt::CaseInsensitive) == 0) {
                return {};
            }
            return seg;
        }
        const bool atEnd = (i + 1 == segs.size());
        const bool followedByAdobeLeaf = !atEnd && (
            segs.at(i + 1).compare(QLatin1String("output"), Qt::CaseInsensitive) == 0
            || segs.at(i + 1).compare(QLatin1String("default"), Qt::CaseInsensitive) == 0
            || segs.at(i + 1).compare(QLatin1String("index"), Qt::CaseInsensitive) == 0
            || segs.at(i + 1).compare(QLatin1String("launcher"), Qt::CaseInsensitive) == 0);
        if (!isGenericPortalHostPrefix(u.host())
            && (atEnd || followedByAdobeLeaf)
            && isAllLetterAdobeRecordingSlug(seg)) {
            return seg;
        }
    }

    for (qsizetype i = 0; i + 1 < segs.size(); ++i) {
        if (isRecordingMarkerSegment(segs.at(i))) {
            const QString &candidate = segs.at(i + 1);
            if (isSafeSlugSegment(candidate)
                && !isRecordingMarkerSegment(candidate)
                && !isAdobeInternalTopSegment(candidate)) {
                const bool atEnd = (i + 2 == segs.size());
                const bool followedByAdobeLeaf = !atEnd && (
                    segs.at(i + 2).compare(QLatin1String("output"), Qt::CaseInsensitive) == 0
                    || segs.at(i + 2).compare(QLatin1String("default"), Qt::CaseInsensitive) == 0
                    || segs.at(i + 2).compare(QLatin1String("index"), Qt::CaseInsensitive) == 0
                    || segs.at(i + 2).compare(QLatin1String("launcher"), Qt::CaseInsensitive) == 0);
                if (atEnd || followedByAdobeLeaf) {
                    return candidate;
                }
            }
        }
    }

    if (segs.size() == 1 && !isGenericPortalHostPrefix(u.host()) && hasAdobeSessionQuerySignal(u)) {
        const bool hasHtmlView = hasQueryKey(u, QLatin1String("html-view"));
        const bool hasPbMode = hasQueryKey(u, QLatin1String("pbmode"));
        if (!(hasHtmlView && !hasPbMode)) {
            const QString &onlySeg = segs.constFirst();
            if (isSafeSlugSegment(onlySeg)
                && !isGenericDeploymentPrefix(onlySeg)
                && !isRecordingMarkerSegment(onlySeg)
                && !isAdobeInternalTopSegment(onlySeg)) {
                return onlySeg;
            }
        }
    }

    return {};
}

QUrl buildZipDownloadUrl(const QString &serverBaseUrl, const QString &slug)
{
    const QUrl base(serverBaseUrl.trimmed());
    if (!base.isValid() || base.host().isEmpty()) {
        return {};
    }
    const QString scheme = base.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return {};
    }
    if (isLikelyLmsWrapperUrl(serverBaseUrl)) {
        return {};
    }

    const QString origin = originString(base);
    const QStringList segs = base.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);

    qsizetype outputIdx = -1;
    if (findOutputZipInSegments(segs, &outputIdx, nullptr)) {
        QUrl directUrl = base;
        directUrl.setScheme(scheme);
        directUrl.setHost(base.host().toLower());
        directUrl.setFragment(QString());
        QUrlQuery q(directUrl);
        if (hasQueryKey(directUrl, QLatin1String("proto"))) {
            QUrlQuery filtered;
            const auto items = q.queryItems(QUrl::FullyDecoded);
            for (const auto &pair : items) {
                if (pair.first.compare(QLatin1String("proto"), Qt::CaseInsensitive) != 0) {
                    filtered.addQueryItem(pair.first, pair.second);
                }
            }
            q = filtered;
        }
        if (!hasQueryKey(directUrl, QLatin1String("download"))) {
            q.addQueryItem(QStringLiteral("download"), QStringLiteral("zip"));
        }
        directUrl.setQuery(q);
        return appendSessionQueryIfPresent(directUrl, extractSessionTokenFromUrl(base));
    }

    const QString cleanSlug = slug.trimmed();
    if (!isSafeSlugSegment(cleanSlug)) {
        return {};
    }

    QStringList prefixSegs;
    qsizetype slugIdx = -1;
    for (qsizetype i = 0; i < segs.size(); ++i) {
        if (segs.at(i).compare(cleanSlug, Qt::CaseInsensitive) == 0) {
            slugIdx = i;
            break;
        }
    }
    if (slugIdx >= 0) {
        prefixSegs = segs.mid(0, slugIdx);
    } else {
        prefixSegs = segs;
        if (!prefixSegs.isEmpty() && prefixSegs.constLast().contains(QLatin1Char('.'))) {
            prefixSegs.removeLast();
        }
    }

    QStringList pathSegs = prefixSegs;
    pathSegs.append(cleanSlug);
    pathSegs.append(QStringLiteral("output"));
    pathSegs.append(cleanSlug + QStringLiteral(".zip"));

    return appendSessionQueryIfPresent(
        QUrl(QStringLiteral("%1/%2?download=zip").arg(origin, pathSegs.join(QLatin1Char('/')))),
        extractSessionTokenFromUrl(base));
}

QList<QUrl> buildZipDownloadCandidates(const QString &recordingUrl, const QString &slug)
{
    QList<QUrl> out;
    const QUrl base(recordingUrl.trimmed());
    if (!base.isValid() || base.host().isEmpty()) {
        return out;
    }
    const QString scheme = base.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return out;
    }

    const QString effectiveSlug = slug.trimmed().isEmpty()
                                      ? extractRecordingSlug(recordingUrl)
                                      : slug.trimmed();
    const QUrl primary = buildZipDownloadUrl(recordingUrl, effectiveSlug);
    if (!primary.isValid()) {
        return out;
    }

    auto appendUnique = [&out](const QUrl &candidate) {
        if (candidate.isValid() && !out.contains(candidate)) {
            out.append(candidate);
        }
    };

    appendUnique(primary);

    QUrl withoutDownloadQuery = primary;
    QUrlQuery q(withoutDownloadQuery);
    if (q.hasQueryItem(QStringLiteral("download"))) {
        q.removeAllQueryItems(QStringLiteral("download"));
        withoutDownloadQuery.setQuery(q);
        appendUnique(withoutDownloadQuery);
    }

    const QString sessionToken = extractSessionTokenFromUrl(base);
    const QStringList baseSegs = base.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const bool alreadyDirectOutputZip = findOutputZipInSegments(baseSegs, nullptr, nullptr);
    if (!alreadyDirectOutputZip && isSafeSlugSegment(effectiveSlug)) {
        const QString rootPath = QStringLiteral("/%1/output/%1.zip").arg(effectiveSlug);
        if (primary.path().compare(rootPath, Qt::CaseInsensitive) != 0) {
            const QString origin = originString(base);
            appendUnique(appendSessionQueryIfPresent(
                QUrl(origin + rootPath + QStringLiteral("?download=zip")), sessionToken));
            appendUnique(appendSessionQueryIfPresent(
                QUrl(origin + rootPath), sessionToken));
        }
    }

    return out;
}

QString redactUrlForDebug(const QString &urlStr)
{
    const QString trimmed = urlStr.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    QUrl u(trimmed);
    QString out = u.isValid() ? u.toString(QUrl::RemoveUserInfo) : trimmed;
    static const QRegularExpression userInfoFallbackRe(QStringLiteral(R"((https?://)[^/@\s]+@)"));
    out.replace(userInfoFallbackRe, QStringLiteral(R"(\1)"));
    static const QRegularExpression tokenRe(
        QStringLiteral(R"(([?&;](?:ticket|session|BREEZESESSION|token|access_token|id_token|refresh_token|auth|authToken|sessionToken|sessionId|breezeSession|password|passwd|pwd|secret|code|jsessionid|SAMLResponse|SAMLRequest)=)[^&#\s]*)"),
        QRegularExpression::CaseInsensitiveOption);
    out.replace(tokenRe, QStringLiteral(R"(\1<REDACTED>)"));
    static const QRegularExpression encodedTokenRe(
        QStringLiteral(R"(((?:%3F|%26|%3B)(?:ticket|session|BREEZESESSION|token|access_token|id_token|refresh_token|auth|authToken|sessionToken|sessionId|breezeSession|password|passwd|pwd|secret|code|jsessionid|SAMLResponse|SAMLRequest)%3D)(?:(?!%26|%23|%3B)[^&#\s])*)"),
        QRegularExpression::CaseInsensitiveOption);
    out.replace(encodedTokenRe, QStringLiteral(R"(\1<REDACTED>)"));
    return out;
}

QString resumeKeyHash(const QString &zipPath)
{
    const QString clean = QDir::cleanPath(zipPath.trimmed());
    if (clean.isEmpty()) {
        return {};
    }
    return QString::fromLatin1(
        QCryptographicHash::hash(clean.toUtf8(), QCryptographicHash::Sha1).toHex());
}

} // namespace LibreConnect::FormatUtils
