#include "LibraryModel.h"
#include "AppSettings.h"
#include "FormatUtils.h"

#include <QCalendar>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QProcess>
#include <QSettings>
#include <QUrl>

#include <algorithm>

namespace {

constexpr double kWatchedProgressThreshold = 0.90;

} // namespace

LibraryModel::LibraryModel(QObject *parent)
    : QAbstractListModel(parent)
{
    QSettings s;
    m_sortMode = std::clamp(
        s.value(QStringLiteral("library/sortMode"), static_cast<int>(SortNewest)).toInt(),
        static_cast<int>(SortNewest),
        static_cast<int>(SortUnwatchedFirst));
}

QString LibraryModel::allCoursesLabel()
{
    return tr("All");
}

QString LibraryModel::generalCourseLabel()
{
    return tr("General");
}

bool LibraryModel::isAllCoursesAlias(const QString &name)
{
    const QString clean = name.trimmed();
    return clean == allCoursesLabel()
        || clean == tr("All courses")
        || clean == QLatin1String("All")
        || clean == QLatin1String("All courses")
        || clean == QStringLiteral("همه")
        || clean == QStringLiteral("همهٔ دروس");
}

bool LibraryModel::isGeneralCourseAlias(const QString &name)
{
    const QString clean = name.trimmed();
    return clean == generalCourseLabel()
        || clean == QLatin1String("General")
        || clean == QStringLiteral("عمومی");
}

bool LibraryModel::isReservedCourseLabel(const QString &name)
{
    return isAllCoursesAlias(name) || isGeneralCourseAlias(name);
}

bool LibraryModel::usePersianLocale() const
{
    if (!m_uiLanguage.isEmpty()) {
        return m_uiLanguage == QLatin1String("fa");
    }
    return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr
        && QGuiApplication::layoutDirection() == Qt::RightToLeft;
}

QString LibraryModel::formatModifiedDate(const QDateTime &dt, bool usePersianLocale)
{
    if (!dt.isValid()) {
        return {};
    }
    const QDate localDate = dt.toLocalTime().date();
    if (usePersianLocale) {
        const QCalendar jalali(QCalendar::System::Jalali);
        const QLocale faLocale(QLocale::Persian, QLocale::Iran);
        const QString formatted = faLocale.toString(localDate, QStringLiteral("yyyy/MM/dd"), jalali);
        return QStringLiteral("\u2066%1\u2069").arg(formatted);
    }
    return QLocale(QLocale::English, QLocale::UnitedStates).toString(localDate, QStringLiteral("yyyy-MM-dd"));
}

int LibraryModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_filtered.size());
}

QVariant LibraryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_filtered.size()) {
        return {};
    }
    const auto &e = m_filtered.at(index.row());
    switch (role) {
    case CourseNameRole: return e.courseName;
    case TitleRole: return e.title;
    case FileNameRole: return e.fileName;
    case FilePathRole: return e.filePath;
    case SizeTextRole: return e.sizeText;
    case ModifiedDateTextRole: return e.modifiedDateText;
    case ResumeProgressRole: return e.resumeProgress;
    case IsWatchedRole: return e.resumeProgress >= kWatchedProgressThreshold;
    case IsCurrentRole: return !m_currentFilePath.isEmpty()
                               && QDir::cleanPath(e.filePath) == QDir::cleanPath(m_currentFilePath);
    default: return {};
    }
}

QHash<int, QByteArray> LibraryModel::roleNames() const
{
    return {
        {CourseNameRole, "courseName"},
        {TitleRole, "title"},
        {FileNameRole, "fileName"},
        {FilePathRole, "filePath"},
        {SizeTextRole, "sizeText"},
        {ModifiedDateTextRole, "modifiedDateText"},
        {ResumeProgressRole, "resumeProgress"},
        {IsWatchedRole, "isWatched"},
        {IsCurrentRole, "isCurrent"},
    };
}

void LibraryModel::setDownloadsDir(const QString &dir)
{
    const QString clean = QDir::cleanPath(dir.trimmed());
    if (m_downloadsDir == clean) {
        return;
    }
    m_downloadsDir = clean;
    emit downloadsDirChanged();
    refresh();
}

void LibraryModel::setCurrentFilePath(const QString &path)
{
    const QString clean = QDir::cleanPath(path.trimmed());
    if (m_currentFilePath == clean) {
        return;
    }
    m_currentFilePath = clean;
    emit currentFilePathChanged();
    emit navigationChanged();
    if (!m_filtered.isEmpty()) {
        emit dataChanged(index(0), index(static_cast<int>(m_filtered.size()) - 1), {IsCurrentRole});
    }
}

void LibraryModel::setUiLanguage(const QString &lang)
{
    const QString norm = AppSettings::normalizeLanguage(lang);
    if (norm.isEmpty() || m_uiLanguage == norm) {
        return;
    }
    m_uiLanguage = norm;
    emit uiLanguageChanged();
    retranslate();
}

QString LibraryModel::selectedCourse() const
{
    switch (m_selectedFilterKind) {
    case CourseFilterKind::General:
        return generalCourseLabel();
    case CourseFilterKind::NamedFolder:
        return m_selectedFolderName;
    case CourseFilterKind::All:
    default:
        return allCoursesLabel();
    }
}

void LibraryModel::setSelectedCourse(const QString &course)
{
    const QString trimmed = course.trimmed();
    CourseFilterKind nextKind = CourseFilterKind::NamedFolder;
    QString nextFolder;
    if (trimmed.isEmpty() || isAllCoursesAlias(trimmed)) {
        nextKind = CourseFilterKind::All;
    } else if (isGeneralCourseAlias(trimmed)) {
        nextKind = CourseFilterKind::General;
    } else {
        nextFolder = trimmed;
    }

    if (m_selectedFilterKind == nextKind && m_selectedFolderName == nextFolder) {
        return;
    }
    m_selectedFilterKind = nextKind;
    m_selectedFolderName = nextFolder;
    emit filterChanged();
    rebuildFiltered();
}

void LibraryModel::setSearchQuery(const QString &query)
{
    const QString clean = query.trimmed();
    if (m_searchQuery == clean) {
        return;
    }
    m_searchQuery = clean;
    emit filterChanged();
    rebuildFiltered();
}

void LibraryModel::setSortMode(int mode)
{
    const int clamped = std::clamp(mode, static_cast<int>(SortNewest), static_cast<int>(SortUnwatchedFirst));
    if (m_sortMode == clamped) {
        return;
    }
    m_sortMode = clamped;
    QSettings s;
    s.setValue(QStringLiteral("library/sortMode"), m_sortMode);
    s.sync();
    emit filterChanged();
    rebuildFiltered();
}

double LibraryModel::readResumeProgress(const QString &filePath)
{
    const QString key = LibreConnect::FormatUtils::resumeKeyHash(filePath);
    if (key.isEmpty()) {
        return 0.0;
    }
    QSettings s;
    s.beginGroup(QStringLiteral("resumePositions"));
    const double prog = s.value(key + QStringLiteral("_prog"), 0.0).toDouble();
    s.endGroup();
    return std::clamp(prog, 0.0, 1.0);
}

void LibraryModel::setLastError(const QString &error)
{
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    emit lastErrorChanged();
}

QVariantMap LibraryModel::makeResult(bool ok, const QString &error, const QString &filePath)
{
    setLastError(ok ? QString() : error);
    QVariantMap res;
    res.insert(QStringLiteral("ok"), ok);
    res.insert(QStringLiteral("error"), error);
    if (!filePath.isEmpty()) {
        res.insert(QStringLiteral("filePath"), filePath);
    }
    return res;
}

bool LibraryModel::isInsideDownloadsDir(const QString &candidatePath) const
{
    if (m_downloadsDir.isEmpty()) {
        return false;
    }
    const QString cleanBase = QDir::cleanPath(QFileInfo(m_downloadsDir).absoluteFilePath());
    const QString cleanCand = QDir::cleanPath(QFileInfo(candidatePath).absoluteFilePath());
    return cleanCand.startsWith(cleanBase + QLatin1Char('/'));
}

void LibraryModel::openDownloadsFolder() const
{
    if (m_downloadsDir.isEmpty()) {
        return;
    }
    QDir().mkpath(m_downloadsDir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_downloadsDir));
}

void LibraryModel::revealInFileManager(const QString &filePath) const
{
    const QString clean = QDir::cleanPath(filePath.trimmed());
    if (clean.isEmpty()) {
        return;
    }
    const QFileInfo fi(clean);
    const QString parentDir = fi.absolutePath();
    if (parentDir.isEmpty() || !QFileInfo::exists(parentDir)) {
        return;
    }

#ifdef Q_OS_WIN
    if (fi.exists()) {
        if (QProcess::startDetached(
                QStringLiteral("explorer.exe"),
                {QStringLiteral("/select,") + QDir::toNativeSeparators(fi.absoluteFilePath())})) {
            return;
        }
    }
#elif defined(Q_OS_MACOS)
    if (fi.exists()) {
        if (QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), fi.absoluteFilePath()})) {
            return;
        }
    }
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(parentDir));
}

void LibraryModel::rebuildCourseMetadata()
{
    m_courseNames.clear();
    m_courseChips.clear();

    auto makeChip = [](const QString &name, int count, bool isAll, bool isGeneral) {
        QVariantMap m;
        m.insert(QStringLiteral("name"), name);
        m.insert(QStringLiteral("count"), count);
        m.insert(QStringLiteral("isAll"), isAll);
        m.insert(QStringLiteral("isGeneral"), isGeneral);
        return m;
    };

    int rootValidCount = 0;
    QHash<QString, int> folderCounts;
    for (const auto &e : std::as_const(m_allEntries)) {
        if (e.isGeneralCourse) {
            ++rootValidCount;
        } else {
            folderCounts[e.courseName] += 1;
        }
    }

    if (rootValidCount > 0) {
        const QString generalCourse = generalCourseLabel();
        m_courseNames.append(generalCourse);
        m_courseChips.append(makeChip(generalCourse, rootValidCount, false, true));
    }

    for (const QString &cName : std::as_const(m_folderNames)) {
        if (!m_courseNames.contains(cName)) {
            m_courseNames.append(cName);
            m_courseChips.append(makeChip(cName, folderCounts.value(cName, 0), false, false));
        }
    }

    if (!m_courseNames.isEmpty()) {
        const QString allLabel = allCoursesLabel();
        m_courseNames.prepend(allLabel);
        m_courseChips.prepend(makeChip(allLabel, totalCount(), true, false));
    }

    if ((m_selectedFilterKind == CourseFilterKind::General && rootValidCount == 0)
        || (m_selectedFilterKind == CourseFilterKind::NamedFolder && !m_folderNames.contains(m_selectedFolderName))) {
        m_selectedFilterKind = CourseFilterKind::All;
        m_selectedFolderName.clear();
    }
}

void LibraryModel::retranslate()
{
    const bool persian = usePersianLocale();
    const QString generalCourse = generalCourseLabel();
    for (auto &e : m_allEntries) {
        if (e.isGeneralCourse) {
            e.courseName = generalCourse;
        }
        e.modifiedDateText = e.modifiedMs > 0
                                 ? formatModifiedDate(QDateTime::fromMSecsSinceEpoch(e.modifiedMs), persian)
                                 : QString();
    }

    rebuildCourseMetadata();
    emit filterChanged();
    rebuildFiltered();
    emit libraryChanged();
}

void LibraryModel::refresh()
{
    m_allEntries.clear();
    m_folderNames.clear();
    m_courseNames.clear();
    m_courseChips.clear();

    if (m_downloadsDir.isEmpty()) {
        rebuildFiltered();
        emit libraryChanged();
        return;
    }

    const QDir baseDir(m_downloadsDir);
    if (!baseDir.exists()) {
        rebuildFiltered();
        emit libraryChanged();
        return;
    }

    const bool persian = usePersianLocale();
    auto addZipFile = [this, persian](const QString &course, bool isGeneral, const QFileInfo &fi) -> bool {
        if (fi.size() <= LibreConnect::FormatUtils::kMinValidZipBytes) {
            return false;
        }
        LibreConnect::LibraryEntry e;
        e.courseName = course;
        e.isGeneralCourse = isGeneral;
        e.fileName = fi.fileName();
        e.title = fi.completeBaseName();
        e.filePath = QDir::cleanPath(fi.absoluteFilePath());
        e.sizeText = LibreConnect::FormatUtils::formatBytes(fi.size());
        const QDateTime mtime = fi.lastModified();
        e.modifiedMs = mtime.isValid() ? mtime.toMSecsSinceEpoch() : 0;
        e.modifiedDateText = formatModifiedDate(mtime, persian);
        e.resumeProgress = readResumeProgress(e.filePath);
        m_allEntries.push_back(std::move(e));
        return true;
    };

    // 1. Direct .zip files in downloadsDir
    const QFileInfoList rootZips = baseDir.entryInfoList(
        {QStringLiteral("*.zip")}, QDir::Files | QDir::Readable, QDir::Name);
    const QString generalCourse = generalCourseLabel();
    for (const QFileInfo &fi : rootZips) {
        addZipFile(generalCourse, true, fi);
    }

    // 2. Direct non-hidden course subfolders (1 level deep inside LibreConnect downloadsDir), including empty folders
    const QFileInfoList subDirs = baseDir.entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
    for (const QFileInfo &sub : subDirs) {
        const QString cName = sub.fileName();
        if (cName.startsWith(QLatin1Char('.')) || sub.isHidden()) {
            continue;
        }

        const QDir courseDir(sub.absoluteFilePath());
        const QFileInfoList zips = courseDir.entryInfoList(
            {QStringLiteral("*.zip")}, QDir::Files | QDir::Readable, QDir::Name);
        for (const QFileInfo &fi : zips) {
            addZipFile(cName, false, fi);
        }
        if (!m_folderNames.contains(cName)) {
            m_folderNames.append(cName);
        }
    }

    const CourseFilterKind prevKind = m_selectedFilterKind;
    const QString prevFolder = m_selectedFolderName;
    rebuildCourseMetadata();
    if (prevKind != m_selectedFilterKind || prevFolder != m_selectedFolderName) {
        emit filterChanged();
    }

    rebuildFiltered();
    emit libraryChanged();
}

void LibraryModel::refreshProgress()
{
    for (auto &e : m_allEntries) {
        e.resumeProgress = readResumeProgress(e.filePath);
    }
    if (m_sortMode == SortUnwatchedFirst) {
        rebuildFiltered();
        return;
    }
    for (auto &e : m_filtered) {
        e.resumeProgress = readResumeProgress(e.filePath);
    }
    if (!m_filtered.isEmpty()) {
        emit dataChanged(
            index(0),
            index(static_cast<int>(m_filtered.size()) - 1),
            {ResumeProgressRole, IsWatchedRole});
    }
}

QVariantMap LibraryModel::createCourseFolder(const QString &courseName)
{
    if (m_downloadsDir.isEmpty()) {
        return makeResult(false, tr("Library folder path is not set."));
    }

    QString cleanName;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(courseName, false, &cleanName, &err)) {
        return makeResult(false, err);
    }
    if (isReservedCourseLabel(cleanName)) {
        return makeResult(false, tr("This name is reserved for system sections."));
    }

    QDir baseDir(m_downloadsDir);
    if (!baseDir.exists() && !QDir().mkpath(m_downloadsDir)) {
        return makeResult(false, tr("Failed to create the library folder."));
    }

    const QString targetPath = QDir::cleanPath(baseDir.filePath(cleanName));
    if (!isInsideDownloadsDir(targetPath)) {
        return makeResult(false, tr("Folder path is invalid."));
    }
    if (QFileInfo::exists(targetPath)) {
        return makeResult(false, tr("A folder named \"%1\" already exists.").arg(cleanName));
    }

    if (!baseDir.mkdir(cleanName)) {
        return makeResult(false, tr("Failed to create folder \"%1\".").arg(cleanName));
    }

    refresh();
    return makeResult(true);
}

QVariantMap LibraryModel::renameCourseFolder(const QString &oldName, const QString &newName)
{
    if (m_downloadsDir.isEmpty()) {
        return makeResult(false, tr("Library folder path is not set."));
    }

    const QString cleanOldName = oldName.trimmed();
    if (cleanOldName.isEmpty() || isReservedCourseLabel(cleanOldName)) {
        return makeResult(false, tr("This category cannot be renamed."));
    }

    QString cleanNewName;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(newName, false, &cleanNewName, &err)) {
        return makeResult(false, err);
    }
    if (isReservedCourseLabel(cleanNewName)) {
        return makeResult(false, tr("This name is reserved for system sections."));
    }
    if (cleanOldName == cleanNewName) {
        return makeResult(true);
    }

    QDir baseDir(m_downloadsDir);
    const QString oldDirPath = QDir::cleanPath(baseDir.filePath(cleanOldName));
    const QString newDirPath = QDir::cleanPath(baseDir.filePath(cleanNewName));
    if (!isInsideDownloadsDir(oldDirPath) || !isInsideDownloadsDir(newDirPath)) {
        return makeResult(false, tr("Folder path is invalid."));
    }

    const QFileInfo oldInfo(oldDirPath);
    if (!oldInfo.exists() || !oldInfo.isDir()) {
        return makeResult(false, tr("Source folder was not found."));
    }
    if (cleanOldName.compare(cleanNewName, Qt::CaseInsensitive) != 0 && QFileInfo::exists(newDirPath)) {
        return makeResult(false, tr("A folder named \"%1\" already exists.").arg(cleanNewName));
    }
#ifndef Q_OS_WIN
    if (QFileInfo::exists(newDirPath)) {
        return makeResult(false, tr("A folder named \"%1\" already exists.").arg(cleanNewName));
    }
#endif

    // Collect existing files inside oldDirPath before rename so we can update active playback path
    QStringList migratedFileNames;
    const QFileInfoList existingFiles = QDir(oldDirPath).entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : existingFiles) {
        migratedFileNames.append(fi.fileName());
    }

    if (!baseDir.rename(cleanOldName, cleanNewName)) {
        return makeResult(
            false,
            tr("Failed to rename folder. A file inside it may be locked or in use."));
    }

    AppSettings::migrateCourseFolderMetadata(oldDirPath, newDirPath);

    for (const QString &fileName : migratedFileNames) {
        const QString oldSessionPath = QDir::cleanPath(QDir(oldDirPath).filePath(fileName));
        const QString newSessionPath = QDir::cleanPath(QDir(newDirPath).filePath(fileName));
        if (!m_currentFilePath.isEmpty() && QDir::cleanPath(m_currentFilePath) == oldSessionPath) {
            setCurrentFilePath(newSessionPath);
        }
        emit sessionPathMigrated(oldSessionPath, newSessionPath);
    }

    if (m_selectedFilterKind == CourseFilterKind::NamedFolder && m_selectedFolderName == cleanOldName) {
        m_selectedFolderName = cleanNewName;
        emit filterChanged();
    }

    refresh();
    return makeResult(true);
}

QVariantMap LibraryModel::deleteCourseFolder(const QString &courseName)
{
    if (m_downloadsDir.isEmpty()) {
        return makeResult(false, tr("Library folder path is not set."));
    }

    const QString cleanName = courseName.trimmed();
    if (cleanName.isEmpty() || isReservedCourseLabel(cleanName)) {
        return makeResult(false, tr("This category cannot be deleted."));
    }

    QString validated;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(cleanName, false, &validated, &err)) {
        return makeResult(false, err);
    }

    QDir baseDir(m_downloadsDir);
    const QString targetPath = QDir::cleanPath(baseDir.filePath(validated));
    if (!isInsideDownloadsDir(targetPath)) {
        return makeResult(false, tr("Folder path is invalid."));
    }

    const QFileInfo targetInfo(targetPath);
    if (!targetInfo.exists() || !targetInfo.isDir()) {
        return makeResult(false, tr("Folder was not found."));
    }

    const QDir targetDir(targetPath);
    const QFileInfoList contents = targetDir.entryInfoList(
        QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    if (!contents.isEmpty()) {
        return makeResult(
            false,
            tr("This folder is not empty. Move or remove the sessions and files inside it first."));
    }

    if (!baseDir.rmdir(validated)) {
        return makeResult(false, tr("Failed to delete folder \"%1\".").arg(validated));
    }

    if (m_selectedFilterKind == CourseFilterKind::NamedFolder && m_selectedFolderName == validated) {
        m_selectedFilterKind = CourseFilterKind::All;
        m_selectedFolderName.clear();
        emit filterChanged();
    }

    refresh();
    return makeResult(true);
}

QVariantMap LibraryModel::renameSession(const QString &filePath, const QString &newBaseName)
{
    const QString cleanOldPath = QDir::cleanPath(filePath.trimmed());
    if (cleanOldPath.isEmpty() || !isInsideDownloadsDir(cleanOldPath)) {
        return makeResult(false, tr("Session file path is invalid."));
    }

    const QFileInfo oldInfo(cleanOldPath);
    if (!oldInfo.exists() || !oldInfo.isFile()) {
        return makeResult(false, tr("Session file was not found."));
    }

    QString cleanBase;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(newBaseName, true, &cleanBase, &err)) {
        return makeResult(false, err);
    }

    const QString newFileName = cleanBase + QStringLiteral(".zip");
    const QString newPath = QDir::cleanPath(oldInfo.dir().filePath(newFileName));
    if (!isInsideDownloadsDir(newPath)) {
        return makeResult(false, tr("Destination path is invalid."));
    }
    if (cleanOldPath == newPath) {
        return makeResult(true, QString(), newPath);
    }
    if (QFileInfo::exists(newPath)) {
        return makeResult(false, tr("A file named \"%1\" already exists in this folder.").arg(newFileName));
    }

    QFile f(cleanOldPath);
    if (!f.rename(newPath)) {
        return makeResult(
            false,
            tr("Failed to rename session (the file may be locked or in use): %1")
                .arg(f.errorString()));
    }

    AppSettings::migrateSessionMetadata(cleanOldPath, newPath);
    if (!m_currentFilePath.isEmpty() && QDir::cleanPath(m_currentFilePath) == cleanOldPath) {
        setCurrentFilePath(newPath);
    }
    emit sessionPathMigrated(cleanOldPath, newPath);

    refresh();
    return makeResult(true, QString(), newPath);
}

QVariantMap LibraryModel::moveSessionToCourse(const QString &filePath, const QString &targetCourse)
{
    if (m_downloadsDir.isEmpty()) {
        return makeResult(false, tr("Library folder path is not set."));
    }

    const QString cleanOldPath = QDir::cleanPath(filePath.trimmed());
    if (cleanOldPath.isEmpty() || !isInsideDownloadsDir(cleanOldPath)) {
        return makeResult(false, tr("Session file path is invalid."));
    }

    const QFileInfo oldInfo(cleanOldPath);
    if (!oldInfo.exists() || !oldInfo.isFile()) {
        return makeResult(false, tr("Session file was not found."));
    }

    const QString trimmedCourse = targetCourse.trimmed();
    QString destDirPath;
    if (trimmedCourse.isEmpty() || isGeneralCourseAlias(trimmedCourse)) {
        destDirPath = QDir::cleanPath(m_downloadsDir);
    } else {
        QString cleanCourse;
        QString err;
        if (!LibreConnect::FormatUtils::validateLibraryEntryName(trimmedCourse, false, &cleanCourse, &err)) {
            return makeResult(false, err);
        }
        if (isReservedCourseLabel(cleanCourse)) {
            return makeResult(false, tr("Destination folder name is invalid."));
        }
        destDirPath = QDir::cleanPath(QDir(m_downloadsDir).filePath(cleanCourse));
        if (!isInsideDownloadsDir(destDirPath)) {
            return makeResult(false, tr("Destination folder path is invalid."));
        }
        if (!QDir().mkpath(destDirPath)) {
            return makeResult(false, tr("Failed to create the destination folder."));
        }
    }

    const QString newPath = QDir::cleanPath(QDir(destDirPath).filePath(oldInfo.fileName()));
    if (cleanOldPath == newPath) {
        return makeResult(true, QString(), newPath);
    }
    if (QFileInfo::exists(newPath)) {
        return makeResult(false, tr("A file named \"%1\" already exists in the destination folder.").arg(oldInfo.fileName()));
    }

    QFile f(cleanOldPath);
    if (!f.rename(newPath)) {
        return makeResult(
            false,
            tr("Failed to move session (the file may be locked or in use): %1")
                .arg(f.errorString()));
    }

    AppSettings::migrateSessionMetadata(cleanOldPath, newPath);
    if (!m_currentFilePath.isEmpty() && QDir::cleanPath(m_currentFilePath) == cleanOldPath) {
        setCurrentFilePath(newPath);
    }
    emit sessionPathMigrated(cleanOldPath, newPath);

    refresh();
    return makeResult(true, QString(), newPath);
}

QVariantMap LibraryModel::trashSession(const QString &filePath)
{
    const QString cleanPath = QDir::cleanPath(filePath.trimmed());
    if (cleanPath.isEmpty() || !isInsideDownloadsDir(cleanPath)) {
        return makeResult(false, tr("Session file path is invalid."));
    }

    const QFileInfo fi(cleanPath);
    if (!fi.exists() || !fi.isFile()) {
        return makeResult(false, tr("Session file was not found."));
    }

    QFile f(cleanPath);
    if (!f.moveToTrash()) {
        return makeResult(
            false,
            tr("Failed to move file to trash: %1").arg(f.errorString()));
    }

    refresh();
    return makeResult(true);
}

QVector<LibreConnect::LibraryEntry> LibraryModel::entriesForCourse(const QString &courseFilter) const
{
    const QString trimmed = courseFilter.trimmed();
    CourseFilterKind kind = CourseFilterKind::NamedFolder;
    QString folderName;
    if (trimmed.isEmpty() || isAllCoursesAlias(trimmed)) {
        kind = CourseFilterKind::All;
    } else if (isGeneralCourseAlias(trimmed)) {
        kind = CourseFilterKind::General;
    } else {
        folderName = trimmed;
    }

    QVector<LibreConnect::LibraryEntry> out;
    out.reserve(m_allEntries.size());
    for (const LibreConnect::LibraryEntry &e : m_allEntries) {
        if (kind == CourseFilterKind::General && !e.isGeneralCourse) {
            continue;
        }
        if (kind == CourseFilterKind::NamedFolder && (e.isGeneralCourse || e.courseName != folderName)) {
            continue;
        }
        out.push_back(e);
    }
    return out;
}

QStringList LibraryModel::sessionPathsForCourse(const QString &courseFilter) const
{
    const QVector<LibreConnect::LibraryEntry> entries = entriesForCourse(courseFilter);
    QStringList paths;
    paths.reserve(entries.size());
    for (const LibreConnect::LibraryEntry &e : entries) {
        paths.append(e.filePath);
    }
    return paths;
}

QString LibraryModel::adjacentSessionPath(int delta) const
{
    if (m_filtered.isEmpty() || m_currentFilePath.isEmpty()) {
        return {};
    }
    const QString cur = QDir::cleanPath(m_currentFilePath);
    for (int i = 0; i < m_filtered.size(); ++i) {
        if (QDir::cleanPath(m_filtered.at(i).filePath) == cur) {
            const int target = i + delta;
            if (target >= 0 && target < m_filtered.size()) {
                return m_filtered.at(target).filePath;
            }
            return {};
        }
    }
    return {};
}

void LibraryModel::rebuildFiltered()
{
    beginResetModel();
    m_filtered.clear();
    const QString q = m_searchQuery.toLower();
    for (const auto &e : m_allEntries) {
        if (m_selectedFilterKind == CourseFilterKind::General && !e.isGeneralCourse) {
            continue;
        }
        if (m_selectedFilterKind == CourseFilterKind::NamedFolder
            && (e.isGeneralCourse || e.courseName != m_selectedFolderName)) {
            continue;
        }
        if (!q.isEmpty()
            && !e.title.toLower().contains(q)
            && !e.courseName.toLower().contains(q)) {
            continue;
        }
        m_filtered.push_back(e);
    }

    std::stable_sort(m_filtered.begin(), m_filtered.end(), [this](const auto &a, const auto &b) {
        switch (m_sortMode) {
        case SortName: {
            const int cmp = QString::localeAwareCompare(a.title, b.title);
            if (cmp != 0) {
                return cmp < 0;
            }
            return a.modifiedMs > b.modifiedMs;
        }
        case SortUnwatchedFirst: {
            const bool aWatched = a.resumeProgress >= kWatchedProgressThreshold;
            const bool bWatched = b.resumeProgress >= kWatchedProgressThreshold;
            if (aWatched != bWatched) {
                return !aWatched;
            }
            if (a.modifiedMs != b.modifiedMs) {
                return a.modifiedMs > b.modifiedMs;
            }
            return QString::localeAwareCompare(a.title, b.title) < 0;
        }
        case SortNewest:
        default:
            if (a.modifiedMs != b.modifiedMs) {
                return a.modifiedMs > b.modifiedMs;
            }
            return QString::localeAwareCompare(a.title, b.title) < 0;
        }
    });

    endResetModel();
    emit navigationChanged();
}
