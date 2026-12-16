#include "LibraryModel.h"
#include "AppSettings.h"
#include "FormatUtils.h"

#include <QCalendar>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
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
    , m_selectedCourse(allCoursesLabel())
{
    QSettings s;
    m_sortMode = std::clamp(
        s.value(QStringLiteral("library/sortMode"), static_cast<int>(SortNewest)).toInt(),
        static_cast<int>(SortNewest),
        static_cast<int>(SortUnwatchedFirst));
}

QString LibraryModel::allCoursesLabel()
{
    return tr("همه");
}

QString LibraryModel::generalCourseLabel()
{
    return tr("عمومی");
}

bool LibraryModel::isReservedCourseLabel(const QString &name)
{
    const QString clean = name.trimmed();
    return clean == allCoursesLabel()
        || clean == tr("همهٔ دروس")
        || clean == generalCourseLabel();
}

QString LibraryModel::formatModifiedDate(const QDateTime &dt)
{
    if (!dt.isValid()) {
        return {};
    }
    const QDate localDate = dt.toLocalTime().date();
    const QCalendar jalali(QCalendar::System::Jalali);
    const QLocale faLocale(QLocale::Persian, QLocale::Iran);
    const QString formatted = faLocale.toString(localDate, QStringLiteral("yyyy/MM/dd"), jalali);
    return QStringLiteral("\u2066%1\u2069").arg(formatted);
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

void LibraryModel::setSelectedCourse(const QString &course)
{
    const QString trimmed = course.trimmed();
    const QString target = (trimmed.isEmpty() || trimmed == tr("همهٔ دروس"))
                               ? allCoursesLabel()
                               : trimmed;
    if (m_selectedCourse == target) {
        return;
    }
    m_selectedCourse = target;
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

void LibraryModel::refresh()
{
    m_allEntries.clear();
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

    auto addZipFile = [this](const QString &course, const QFileInfo &fi) -> bool {
        if (fi.size() <= LibreConnect::FormatUtils::kMinValidZipBytes) {
            return false;
        }
        LibreConnect::LibraryEntry e;
        e.courseName = course;
        e.fileName = fi.fileName();
        e.title = fi.completeBaseName();
        e.filePath = QDir::cleanPath(fi.absoluteFilePath());
        e.sizeText = LibreConnect::FormatUtils::formatBytes(fi.size());
        const QDateTime mtime = fi.lastModified();
        e.modifiedMs = mtime.isValid() ? mtime.toMSecsSinceEpoch() : 0;
        e.modifiedDateText = formatModifiedDate(mtime);
        e.resumeProgress = readResumeProgress(e.filePath);
        m_allEntries.push_back(std::move(e));
        return true;
    };

    auto makeChip = [](const QString &name, int count, bool isAll, bool isGeneral) {
        QVariantMap m;
        m.insert(QStringLiteral("name"), name);
        m.insert(QStringLiteral("count"), count);
        m.insert(QStringLiteral("isAll"), isAll);
        m.insert(QStringLiteral("isGeneral"), isGeneral);
        return m;
    };

    // 1. Direct .zip files in downloadsDir
    const QFileInfoList rootZips = baseDir.entryInfoList(
        {QStringLiteral("*.zip")}, QDir::Files | QDir::Readable, QDir::Name);
    int rootValidCount = 0;
    const QString generalCourse = generalCourseLabel();
    for (const QFileInfo &fi : rootZips) {
        if (addZipFile(generalCourse, fi)) {
            ++rootValidCount;
        }
    }
    if (rootValidCount > 0) {
        m_courseNames.append(generalCourse);
        m_courseChips.append(makeChip(generalCourse, rootValidCount, false, true));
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
        int subValidCount = 0;
        for (const QFileInfo &fi : zips) {
            if (addZipFile(cName, fi)) {
                ++subValidCount;
            }
        }
        if (!m_courseNames.contains(cName)) {
            m_courseNames.append(cName);
            m_courseChips.append(makeChip(cName, subValidCount, false, false));
        }
    }

    if (!m_courseNames.isEmpty()) {
        m_courseNames.prepend(allCoursesLabel());
        m_courseChips.prepend(makeChip(allCoursesLabel(), totalCount(), true, false));
    }

    if (m_selectedCourse != allCoursesLabel() && !m_courseNames.contains(m_selectedCourse)) {
        m_selectedCourse = allCoursesLabel();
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
        return makeResult(false, tr("مسیر پوشهٔ کتابخانه مشخص نشده است."));
    }

    QString cleanName;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(courseName, false, &cleanName, &err)) {
        return makeResult(false, err);
    }
    if (isReservedCourseLabel(cleanName)) {
        return makeResult(false, tr("این نام برای بخش‌های سیستمی رزرو شده است."));
    }

    QDir baseDir(m_downloadsDir);
    if (!baseDir.exists() && !QDir().mkpath(m_downloadsDir)) {
        return makeResult(false, tr("ساخت پوشهٔ کتابخانه ناموفق بود."));
    }

    const QString targetPath = QDir::cleanPath(baseDir.filePath(cleanName));
    if (!isInsideDownloadsDir(targetPath)) {
        return makeResult(false, tr("مسیر پوشه معتبر نیست."));
    }
    if (QFileInfo::exists(targetPath)) {
        return makeResult(false, tr("پوشه‌ای با نام «%1» از قبل وجود دارد.").arg(cleanName));
    }

    if (!baseDir.mkdir(cleanName)) {
        return makeResult(false, tr("ساخت پوشهٔ «%1» ناموفق بود.").arg(cleanName));
    }

    refresh();
    return makeResult(true);
}

QVariantMap LibraryModel::renameCourseFolder(const QString &oldName, const QString &newName)
{
    if (m_downloadsDir.isEmpty()) {
        return makeResult(false, tr("مسیر پوشهٔ کتابخانه مشخص نشده است."));
    }

    const QString cleanOldName = oldName.trimmed();
    if (cleanOldName.isEmpty() || isReservedCourseLabel(cleanOldName)) {
        return makeResult(false, tr("امکان تغییر نام این دسته وجود ندارد."));
    }

    QString cleanNewName;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(newName, false, &cleanNewName, &err)) {
        return makeResult(false, err);
    }
    if (isReservedCourseLabel(cleanNewName)) {
        return makeResult(false, tr("این نام برای بخش‌های سیستمی رزرو شده است."));
    }
    if (cleanOldName == cleanNewName) {
        return makeResult(true);
    }

    QDir baseDir(m_downloadsDir);
    const QString oldDirPath = QDir::cleanPath(baseDir.filePath(cleanOldName));
    const QString newDirPath = QDir::cleanPath(baseDir.filePath(cleanNewName));
    if (!isInsideDownloadsDir(oldDirPath) || !isInsideDownloadsDir(newDirPath)) {
        return makeResult(false, tr("مسیر پوشه معتبر نیست."));
    }

    const QFileInfo oldInfo(oldDirPath);
    if (!oldInfo.exists() || !oldInfo.isDir()) {
        return makeResult(false, tr("پوشهٔ مبدأ پیدا نشد."));
    }
    if (cleanOldName.compare(cleanNewName, Qt::CaseInsensitive) != 0 && QFileInfo::exists(newDirPath)) {
        return makeResult(false, tr("پوشه‌ای با نام «%1» از قبل وجود دارد.").arg(cleanNewName));
    }
#ifndef Q_OS_WIN
    if (QFileInfo::exists(newDirPath)) {
        return makeResult(false, tr("پوشه‌ای با نام «%1» از قبل وجود دارد.").arg(cleanNewName));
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
            tr("تغییر نام پوشه ناموفق بود — ممکن است فایلی از این پوشه در حال استفاده یا قفل باشد."));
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

    if (m_selectedCourse == cleanOldName) {
        m_selectedCourse = cleanNewName;
        emit filterChanged();
    }

    refresh();
    return makeResult(true);
}

QVariantMap LibraryModel::deleteCourseFolder(const QString &courseName)
{
    if (m_downloadsDir.isEmpty()) {
        return makeResult(false, tr("مسیر پوشهٔ کتابخانه مشخص نشده است."));
    }

    const QString cleanName = courseName.trimmed();
    if (cleanName.isEmpty() || isReservedCourseLabel(cleanName)) {
        return makeResult(false, tr("امکان حذف این دسته وجود ندارد."));
    }

    QString validated;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(cleanName, false, &validated, &err)) {
        return makeResult(false, err);
    }

    QDir baseDir(m_downloadsDir);
    const QString targetPath = QDir::cleanPath(baseDir.filePath(validated));
    if (!isInsideDownloadsDir(targetPath)) {
        return makeResult(false, tr("مسیر پوشه معتبر نیست."));
    }

    const QFileInfo targetInfo(targetPath);
    if (!targetInfo.exists() || !targetInfo.isDir()) {
        return makeResult(false, tr("پوشهٔ مورد نظر پیدا نشد."));
    }

    const QDir targetDir(targetPath);
    const QFileInfoList contents = targetDir.entryInfoList(
        QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    if (!contents.isEmpty()) {
        return makeResult(
            false,
            tr("این پوشه خالی نیست. لطفاً ابتدا جلسات یا فایل‌های داخل آن را منتقل یا حذف کنید."));
    }

    if (!baseDir.rmdir(validated)) {
        return makeResult(false, tr("حذف پوشهٔ «%1» ناموفق بود.").arg(validated));
    }

    if (m_selectedCourse == validated) {
        m_selectedCourse = allCoursesLabel();
        emit filterChanged();
    }

    refresh();
    return makeResult(true);
}

QVariantMap LibraryModel::renameSession(const QString &filePath, const QString &newBaseName)
{
    const QString cleanOldPath = QDir::cleanPath(filePath.trimmed());
    if (cleanOldPath.isEmpty() || !isInsideDownloadsDir(cleanOldPath)) {
        return makeResult(false, tr("مسیر فایل جلسه معتبر نیست."));
    }

    const QFileInfo oldInfo(cleanOldPath);
    if (!oldInfo.exists() || !oldInfo.isFile()) {
        return makeResult(false, tr("فایل جلسه پیدا نشد."));
    }

    QString cleanBase;
    QString err;
    if (!LibreConnect::FormatUtils::validateLibraryEntryName(newBaseName, true, &cleanBase, &err)) {
        return makeResult(false, err);
    }

    const QString newFileName = cleanBase + QStringLiteral(".zip");
    const QString newPath = QDir::cleanPath(oldInfo.dir().filePath(newFileName));
    if (!isInsideDownloadsDir(newPath)) {
        return makeResult(false, tr("مسیر مقصد معتبر نیست."));
    }
    if (cleanOldPath == newPath) {
        return makeResult(true, QString(), newPath);
    }
    if (QFileInfo::exists(newPath)) {
        return makeResult(false, tr("فایلی با نام «%1» از قبل در این پوشه وجود دارد.").arg(newFileName));
    }

    QFile f(cleanOldPath);
    if (!f.rename(newPath)) {
        return makeResult(
            false,
            tr("تغییر نام جلسه ناموفق بود (ممکن است فایل روی سیستم قفل یا در حال استفاده باشد): %1")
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
        return makeResult(false, tr("مسیر پوشهٔ کتابخانه مشخص نشده است."));
    }

    const QString cleanOldPath = QDir::cleanPath(filePath.trimmed());
    if (cleanOldPath.isEmpty() || !isInsideDownloadsDir(cleanOldPath)) {
        return makeResult(false, tr("مسیر فایل جلسه معتبر نیست."));
    }

    const QFileInfo oldInfo(cleanOldPath);
    if (!oldInfo.exists() || !oldInfo.isFile()) {
        return makeResult(false, tr("فایل جلسه پیدا نشد."));
    }

    const QString trimmedCourse = targetCourse.trimmed();
    QString destDirPath;
    if (trimmedCourse.isEmpty() || trimmedCourse == generalCourseLabel()) {
        destDirPath = QDir::cleanPath(m_downloadsDir);
    } else {
        QString cleanCourse;
        QString err;
        if (!LibreConnect::FormatUtils::validateLibraryEntryName(trimmedCourse, false, &cleanCourse, &err)) {
            return makeResult(false, err);
        }
        if (isReservedCourseLabel(cleanCourse)) {
            return makeResult(false, tr("نام پوشهٔ مقصد معتبر نیست."));
        }
        destDirPath = QDir::cleanPath(QDir(m_downloadsDir).filePath(cleanCourse));
        if (!isInsideDownloadsDir(destDirPath)) {
            return makeResult(false, tr("مسیر پوشهٔ مقصد معتبر نیست."));
        }
        if (!QDir().mkpath(destDirPath)) {
            return makeResult(false, tr("ساخت پوشهٔ مقصد ناموفق بود."));
        }
    }

    const QString newPath = QDir::cleanPath(QDir(destDirPath).filePath(oldInfo.fileName()));
    if (cleanOldPath == newPath) {
        return makeResult(true, QString(), newPath);
    }
    if (QFileInfo::exists(newPath)) {
        return makeResult(false, tr("فایلی با نام «%1» از قبل در پوشهٔ مقصد وجود دارد.").arg(oldInfo.fileName()));
    }

    QFile f(cleanOldPath);
    if (!f.rename(newPath)) {
        return makeResult(
            false,
            tr("انتقال جلسه ناموفق بود (ممکن است فایل روی سیستم قفل یا در حال استفاده باشد): %1")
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
        return makeResult(false, tr("مسیر فایل جلسه معتبر نیست."));
    }

    const QFileInfo fi(cleanPath);
    if (!fi.exists() || !fi.isFile()) {
        return makeResult(false, tr("فایل جلسه پیدا نشد."));
    }

    QFile f(cleanPath);
    if (!f.moveToTrash()) {
        return makeResult(
            false,
            tr("انتقال فایل به سطل زباله ناموفق بود: %1").arg(f.errorString()));
    }

    refresh();
    return makeResult(true);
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
    const bool filterByCourse = !m_selectedCourse.isEmpty() && m_selectedCourse != allCoursesLabel();
    for (const auto &e : m_allEntries) {
        if (filterByCourse && e.courseName != m_selectedCourse) {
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
