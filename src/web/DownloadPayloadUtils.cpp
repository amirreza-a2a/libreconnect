#include "DownloadPayloadUtils.h"
#include "FormatUtils.h"
#include "ServerProfileStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrlQuery>

#include <algorithm>
#include <utility>

namespace LibreConnect::DownloadPayloadUtils {

QString unescapeHtmlAttr(QString s)
{
    s.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    s.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    s.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    s.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
    s.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
    return s.trimmed();
}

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

    QList<std::pair<QString, QString>> inputs;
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
            inputs.emplace_back(inName, inVal);
        }
    }

    const QString originStr = ServerProfileStore::originFromUrl(responseUrl, host);

    QUrl resolvedTarget;
    if (!actionRaw.isEmpty() && actionRaw != QLatin1String("#")) {
        const QUrl candidate = responseUrl.resolved(QUrl(actionRaw));
        resolvedTarget = ServerProfileStore::resolveSameOriginUrl(originStr, candidate.toString());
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
            resolvedTarget = ServerProfileStore::resolveSameOriginUrl(originStr, dlPath);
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

bool extractPdfFromZipBytes(const QByteArray &zipBytes, QByteArray &pdfBytesOut)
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
        for (qsizetype i = 0; i < s.size(); ++i) {
            const char16_t ch = s.at(i).unicode();
            if (ch >= 0x80U) {
                return false;
            }
        }
        return true;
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

ZipStreamWriter::~ZipStreamWriter()
{
    cancel();
}

bool ZipStreamWriter::open(const QString &finalPath)
{
    cancel();
    auto file = std::make_unique<QSaveFile>(finalPath);
    if (!file->open(QIODevice::WriteOnly)) {
        return false;
    }
    m_file = std::move(file);
    return true;
}

ZipStreamWriter::AppendResult ZipStreamWriter::appendChunk(const QByteArray &chunk)
{
    if (!m_file || !m_file->isOpen() || m_writeError || chunk.isEmpty()) {
        return m_writeError ? AppendResult::AbortWriteError : AppendResult::Ok;
    }

    if (!m_magicChecked) {
        m_magicBuf.append(chunk);
        if (m_magicBuf.size() < 4) {
            return AppendResult::Ok;
        }
        m_magicChecked = true;
        m_magicValid = m_magicBuf.startsWith(QByteArray("\x50\x4B\x03\x04", 4));
        if (!m_magicValid) {
            m_nonZipSnippet = m_magicBuf.left(kMaxNonZipSnippetBytes);
            m_magicBuf.clear();
            return (m_nonZipSnippet.size() >= kMaxNonZipSnippetBytes)
                ? AppendResult::AbortNonZipFull
                : AppendResult::Ok;
        }
        if (m_file->write(m_magicBuf) != m_magicBuf.size()) {
            m_writeError = true;
            m_magicBuf.clear();
            return AppendResult::AbortWriteError;
        }
        m_magicBuf.clear();
        return AppendResult::Ok;
    }

    if (m_magicValid) {
        if (m_file->write(chunk) != chunk.size()) {
            m_writeError = true;
            return AppendResult::AbortWriteError;
        }
        return AppendResult::Ok;
    }

    if (m_nonZipSnippet.size() < kMaxNonZipSnippetBytes) {
        m_nonZipSnippet.append(chunk.left(kMaxNonZipSnippetBytes - m_nonZipSnippet.size()));
    }
    return (m_nonZipSnippet.size() >= kMaxNonZipSnippetBytes)
        ? AppendResult::AbortNonZipFull
        : AppendResult::Ok;
}

void ZipStreamWriter::finalizePendingMagic()
{
    if (!m_magicChecked && !m_magicBuf.isEmpty()) {
        m_nonZipSnippet = m_magicBuf.left(kMaxNonZipSnippetBytes);
    }
}

bool ZipStreamWriter::commit()
{
    if (!m_file || !m_magicChecked || !m_magicValid || m_writeError) {
        cancel();
        return false;
    }
    const bool ok = m_file->commit();
    m_file.reset();
    m_magicChecked = false;
    m_magicValid = false;
    m_writeError = false;
    m_magicBuf.clear();
    m_nonZipSnippet.clear();
    return ok;
}

void ZipStreamWriter::cancel()
{
    if (m_file) {
        m_file->cancelWriting();
        m_file.reset();
    }
    m_magicChecked = false;
    m_magicValid = false;
    m_writeError = false;
    m_magicBuf.clear();
    m_nonZipSnippet.clear();
}

FailureInfo classifyZipFailure(int httpStatus,
                               QNetworkReply::NetworkError netErr,
                               const QString &errStr,
                               const QString &finalUrl,
                               const QString &contentType,
                               const QByteArray &rawSnippet,
                               const QString &slug)
{
    FailureInfo out;
    const QString bodyLower = QString::fromUtf8(rawSnippet).toLower();
    const bool isLogin = ServerProfileStore::isLoginLikeHtml(httpStatus, finalUrl, bodyLower);
    const bool isExplicit404 = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
    const bool isSoft404 = !isLogin && (httpStatus == 200 || httpStatus == 0)
                           && ServerProfileStore::looksLike404Body(bodyLower);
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
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "This session's ZIP file was not found on the server (404). The server does not provide /output/%1.zip, or the university uses a different recording path/format.")
            .arg(slug.isEmpty() ? QStringLiteral("<slug>") : slug);
    } else if (isForbidden) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "Access to this session's ZIP file is denied (403). Make sure you are signed in with an account permitted to download this class.");
        out.needsLogin = true;
    } else if (isAuthRequired) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "Your session expired or the server returned a login page (%1). Sign in again in the Live Class tab.")
            .arg(httpStatus > 0
                     ? QCoreApplication::translate("WebSessionManager", "code %1").arg(httpStatus)
                     : QCoreApplication::translate("WebSessionManager", "sign-in required"));
        out.needsLogin = true;
    } else if (FormatUtils::isLikelyLmsWrapperUrl(finalUrl)
               || ((httpStatus == 200 || httpStatus == 0)
                   && netErr == QNetworkReply::NoError
                   && (contentType.contains(QLatin1String("html"), Qt::CaseInsensitive)
                       || bodyLower.contains(QLatin1String("<html"))
                       || !rawSnippet.isEmpty()))) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "The server response was not an Adobe Connect ZIP archive (unsupported web page or non-Adobe Connect server).");
    } else if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "Error downloading session (%1).")
            .arg(httpStatus > 0
                     ? QCoreApplication::translate("WebSessionManager", "code %1").arg(httpStatus)
                     : errStr);
    } else {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "The server did not return a valid ZIP file (type: %1).")
            .arg(contentType.isEmpty() ? QCoreApplication::translate("WebSessionManager", "unknown") : contentType);
    }
    return out;
}

FailureInfo classifyPdfFailure(int httpStatus,
                               QNetworkReply::NetworkError netErr,
                               const QString &errStr,
                               const QString &finalUrl,
                               const QString &contentType,
                               const QByteArray &rawData)
{
    FailureInfo out;
    const QString bodyLower = QString::fromUtf8(rawData.left(16384)).toLower();
    const bool isExplicitNotFound = (httpStatus == 404 || netErr == QNetworkReply::ContentNotFoundError);
    const bool isLoginLike = ServerProfileStore::isLoginLikeHtml(httpStatus, finalUrl, bodyLower);
    const bool isZipWithoutPdf = rawData.startsWith("PK\x03\x04");
    const bool isSoftNotFound = !isLoginLike && (httpStatus == 200 || httpStatus == 0)
                                && ServerProfileStore::looksLike404Body(bodyLower);
    const bool isForbidden = httpStatus == 403
        || netErr == QNetworkReply::ContentAccessDenied
        || bodyLower.contains(QLatin1String("access denied"))
        || bodyLower.contains(QLatin1String("not authorized"))
        || bodyLower.contains(QLatin1String("no-access"));

    if (isZipWithoutPdf) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "The downloaded ZIP file did not contain a valid PDF.");
    } else if (isExplicitNotFound || isSoftNotFound) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "The PDF file was not found on this server (404). If the class was held on another server (e.g., vc1 instead of vc2), change the server URL above.");
    } else if (isForbidden) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "Access to the PDF file on this server is denied (403). Make sure you are signed in with an account that has access to this class.");
        out.needsLogin = true;
    } else if (isLoginLike) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "The server returned a login page instead of the PDF. Sign in from the Live Class tab first and try again.");
        out.needsLogin = true;
    } else if (netErr != QNetworkReply::NoError || httpStatus >= 400) {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "Error retrieving file from server (code %1).")
            .arg(httpStatus > 0 ? QString::number(httpStatus) : errStr);
    } else {
        out.message = QCoreApplication::translate(
            "WebSessionManager",
            "The server response was not a valid PDF file (type: %1, size: %2 bytes).")
            .arg(contentType.isEmpty() ? QCoreApplication::translate("WebSessionManager", "unknown") : contentType)
            .arg(rawData.size());
    }
    return out;
}

QString buildSafePdfOutputPath(const QString &downloadsDir,
                               const QString &fileName,
                               QString *safeFileNameOut)
{
    QDir dlDir(downloadsDir);
    QString rawStem = QFileInfo(fileName).fileName();
    if (rawStem.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        rawStem.chop(4);
    }
    const QString safeName =
        FormatUtils::sanitizeFileComponent(rawStem, QStringLiteral("slides"))
        + QStringLiteral(".pdf");

    const QString baseClean = QDir::cleanPath(dlDir.absolutePath());
    const QString outPath = QDir::cleanPath(dlDir.filePath(safeName));
    const QString dirPrefix = baseClean.endsWith(QLatin1Char('/'))
                                  ? baseClean
                                  : (baseClean + QLatin1Char('/'));
    if (!outPath.startsWith(dirPrefix)) {
        return {};
    }
    if (safeFileNameOut) {
        *safeFileNameOut = safeName;
    }
    return outPath;
}

ProgressUpdate formatDownloadProgress(qint64 receivedBytes,
                                      qint64 totalBytes,
                                      const QString &fileName,
                                      ProgressVerb verb)
{
    ProgressUpdate out;
    if (totalBytes > 0) {
        out.progress = std::clamp(static_cast<double>(receivedBytes) / static_cast<double>(totalBytes), 0.0, 1.0);
        out.statusText = (verb == ProgressVerb::Download
                              ? QCoreApplication::translate("WebSessionManager", "Downloading %1 (%2 of %3)")
                              : QCoreApplication::translate("WebSessionManager", "Receiving %1 (%2 of %3)"))
                             .arg(fileName,
                                  FormatUtils::formatBytes(receivedBytes),
                                  FormatUtils::formatBytes(totalBytes));
    } else {
        out.progress = -1.0;
        out.statusText = (verb == ProgressVerb::Download
                              ? QCoreApplication::translate("WebSessionManager", "Downloading %1 (%2)")
                              : QCoreApplication::translate("WebSessionManager", "Receiving %1 (%2)"))
                             .arg(fileName, FormatUtils::formatBytes(receivedBytes));
    }
    return out;
}

} // namespace LibreConnect::DownloadPayloadUtils
