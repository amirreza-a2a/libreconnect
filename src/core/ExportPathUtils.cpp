#include "ExportPathUtils.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

namespace LibreConnect {

QString exportCategorySubfolder(ExportCategory category)
{
    switch (category) {
    case ExportCategory::Media:
        return QStringLiteral("Media");
    case ExportCategory::Slides:
        return QStringLiteral("Slides");
    case ExportCategory::Study:
        return QStringLiteral("Study");
    }
    return QStringLiteral("Study");
}

QString resolveExportDirectory(const QString &archivePath,
                               const QString &fallbackDir,
                               ExportCategory category,
                               bool createIfMissing)
{
    QString baseDir;
    const QString cleanArchive = archivePath.trimmed();
    if (!cleanArchive.isEmpty()) {
        const QFileInfo archiveInfo(cleanArchive);
        if (archiveInfo.exists() && !archiveInfo.absolutePath().isEmpty()) {
            baseDir = archiveInfo.absolutePath();
        }
    }

    if (baseDir.isEmpty()) {
        baseDir = fallbackDir.trimmed();
    }

    if (baseDir.isEmpty()) {
        const auto location = (category == ExportCategory::Media)
                                  ? QStandardPaths::MoviesLocation
                                  : QStandardPaths::DocumentsLocation;
        baseDir = QStandardPaths::writableLocation(location);
        if (baseDir.isEmpty()) {
            baseDir = QDir::homePath();
        }
    }

    const QString exportDir = QDir::cleanPath(
        QDir(baseDir).filePath(QStringLiteral("Exports/") + exportCategorySubfolder(category)));
    if (createIfMissing) {
        QDir().mkpath(exportDir);
    }
    return exportDir;
}

bool revealInFileManager(const QString &filePath)
{
    const QString clean = QDir::cleanPath(filePath.trimmed());
    if (clean.isEmpty()) {
        return false;
    }

    const QFileInfo fi(clean);
    const QString parentDir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (parentDir.isEmpty() || !QFileInfo::exists(parentDir)) {
        return false;
    }

    if (fi.exists() && fi.isFile()) {
#ifdef Q_OS_WIN
        if (QProcess::startDetached(
                QStringLiteral("explorer.exe"),
                {QStringLiteral("/select,") + QDir::toNativeSeparators(fi.absoluteFilePath())})) {
            return true;
        }
#elif defined(Q_OS_MACOS)
        if (QProcess::startDetached(
                QStringLiteral("open"),
                {QStringLiteral("-R"), fi.absoluteFilePath()})) {
            return true;
        }
#else
        // Linux: Freedesktop FileManager1 D-Bus ShowItems highlights the file in
        // Nautilus (GNOME Files), Dolphin (KDE), Nemo, Thunar, and Caja.
        const QString fileUri = QUrl::fromLocalFile(fi.absoluteFilePath()).toString(QUrl::FullyEncoded);
        QProcess dbusProc;
        dbusProc.start(
            QStringLiteral("dbus-send"),
            {QStringLiteral("--session"),
             QStringLiteral("--print-reply=literal"),
             QStringLiteral("--reply-timeout=1500"),
             QStringLiteral("--dest=org.freedesktop.FileManager1"),
             QStringLiteral("/org/freedesktop/FileManager1"),
             QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
             QStringLiteral("array:string:") + fileUri,
             QStringLiteral("string:")});
        if (dbusProc.waitForFinished(1800)
            && dbusProc.exitStatus() == QProcess::NormalExit
            && dbusProc.exitCode() == 0) {
            return true;
        }
#endif
    }

    return QDesktopServices::openUrl(QUrl::fromLocalFile(parentDir));
}

} // namespace LibreConnect
