#pragma once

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
QString extractRecordingSlug(const QString &urlStr);
QUrl buildZipDownloadUrl(const QString &serverBaseUrl, const QString &slug);
QString resumeKeyHash(const QString &zipPath);

} // namespace LibreConnect::FormatUtils
