#include "FormatUtils.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QStringList>

namespace LibreConnect::FormatUtils {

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
        return fail(QCoreApplication::translate("FormatUtils", "نام نمی‌تواند خالی باشد."));
    }
    if (s == QLatin1String(".") || s == QLatin1String("..")) {
        return fail(QCoreApplication::translate("FormatUtils", "نام واردشده معتبر نیست."));
    }
    if (s.contains(QLatin1Char('/')) || s.contains(QLatin1Char('\\'))) {
        return fail(QCoreApplication::translate("FormatUtils", "نام نباید شامل جداکنندهٔ مسیر (/ یا \\) باشد."));
    }

    for (const QChar ch : s) {
        const ushort u = ch.unicode();
        if (u <= 0x1F || u == 0x7F) {
            return fail(QCoreApplication::translate("FormatUtils", "نام شامل کاراکترهای کنترلی نامعتبر است."));
        }
    }

    static const QRegularExpression winIllegalRe(QStringLiteral(R"([<>:"|?*])"));
    if (winIllegalRe.match(s).hasMatch()) {
        return fail(QCoreApplication::translate("FormatUtils", "نام نباید شامل کاراکترهای غیرمجاز (< > : \" | ? *) باشد."));
    }

    if (s.endsWith(QLatin1Char('.'))) {
        return fail(QCoreApplication::translate("FormatUtils", "نام نباید به نقطه ختم شود."));
    }

    static const QRegularExpression reservedRe(
        QStringLiteral(R"(^(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))"),
        QRegularExpression::CaseInsensitiveOption);
    if (reservedRe.match(s).hasMatch()) {
        return fail(QCoreApplication::translate("FormatUtils", "این نام جزو نام‌های رزروشدهٔ سیستم‌عامل است."));
    }

    if (s.size() > 120) {
        return fail(QCoreApplication::translate("FormatUtils", "طول نام بیش از ۱۲۰ کاراکتر است."));
    }

    if (cleanOut) {
        *cleanOut = s;
    }
    if (errorOut) {
        errorOut->clear();
    }
    return true;
}

QString extractRecordingSlug(const QString &urlStr)
{
    const QUrl u(urlStr.trimmed());
    if (!u.isValid()) {
        return {};
    }
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return {};
    }
    const QStringList segs = u.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segs.isEmpty()) {
        return {};
    }
    static const QRegularExpression slugRe(
        QStringLiteral(R"(^p[a-z0-9]{6,20}$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (slugRe.match(segs.constFirst()).hasMatch()) {
        return segs.constFirst();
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

    const QString cleanSlug = slug.trimmed();
    static const QRegularExpression slugRe(
        QStringLiteral(R"(^p[a-z0-9]{6,20}$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (cleanSlug.isEmpty() || !slugRe.match(cleanSlug).hasMatch()) {
        return {};
    }

    QString origin = scheme + QStringLiteral("://") + base.host();
    if (base.port() > 0) {
        origin += QStringLiteral(":%1").arg(base.port());
    }
    return QUrl(QStringLiteral("%1/%2/output/%2.zip?download=zip").arg(origin, cleanSlug));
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
