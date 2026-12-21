#pragma once

#include <QList>
#include <QString>
#include <QUrl>
#include <QtGlobal>

namespace LibreConnect::FormatUtils {

inline constexpr qint64 kMinValidZipBytes = 1024;

QString formatBytes(qint64 bytes);
QString sanitizeFileComponent(const QString &raw, const QString &fallback = QString());
QString normalizeForCourseMatch(const QString &raw, bool zwnjToSpace = true);
bool validateLibraryEntryName(const QString &raw,
                              bool stripZipExt,
                              QString *cleanOut,
                              QString *errorOut = nullptr);
bool isLikelyLmsWrapperUrl(const QString &urlStr);
bool isLikelyAdobeConnectUrl(const QString &urlStr);
QString extractSessionTokenFromUrl(const QUrl &url);
QString extractRecordingSlug(const QString &urlStr);
QUrl buildZipDownloadUrl(const QString &serverBaseUrl, const QString &slug);
QList<QUrl> buildZipDownloadCandidates(const QString &recordingUrl, const QString &slug = QString());
QString redactUrlForDebug(const QString &urlStr);
QString resumeKeyHash(const QString &zipPath);

} // namespace LibreConnect::FormatUtils
