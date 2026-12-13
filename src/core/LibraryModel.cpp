#include "LibraryModel.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QUrl>

#include <algorithm>

LibraryModel::LibraryModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_selectedCourse(allCoursesLabel())
{
}

QString LibraryModel::allCoursesLabel()
{
    return tr("همهٔ دروس");
}

int LibraryModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_filtered.size();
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
    case ResumeProgressRole: return e.resumeProgress;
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
        {ResumeProgressRole, "resumeProgress"},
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
        emit dataChanged(index(0), index(m_filtered.size() - 1), {IsCurrentRole});
    }
}

void LibraryModel::setSelectedCourse(const QString &course)
{
    const QString target = course.isEmpty() ? allCoursesLabel() : course;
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

double LibraryModel::readResumeProgress(const QString &filePath)
{
    const QString clean = QDir::cleanPath(filePath);
    const QString key = QString::fromLatin1(QCryptographicHash::hash(clean.toUtf8(), QCryptographicHash::Sha1).toHex());
    QSettings s;
    s.beginGroup(QStringLiteral("resumePositions"));
    const double prog = s.value(key + QStringLiteral("_prog"), 0.0).toDouble();
    s.endGroup();
    return std::clamp(prog, 0.0, 1.0);
}

QString LibraryModel::formatBytes(qint64 bytes)
{
    if (bytes < 1024 * 1024) {
        return QStringLiteral("\u2066%1 KB\u2069").arg(QString::number(static_cast<double>(bytes) / 1024.0, 'f', 0));
    }
    return QStringLiteral("\u2066%1 MB\u2069").arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 1));
}

void LibraryModel::openDownloadsFolder() const
{
    if (m_downloadsDir.isEmpty()) {
        return;
    }
    QDir().mkpath(m_downloadsDir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_downloadsDir));
}

void LibraryModel::refresh()
{
    m_allEntries.clear();
    m_courseNames.clear();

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

    auto addZipFile = [this](const QString &course, const QFileInfo &fi) {
        if (fi.size() <= 1024) {
            return;
        }
        LibreConnect::LibraryEntry e;
        e.courseName = course;
        e.fileName = fi.fileName();
        e.title = fi.completeBaseName();
        e.filePath = QDir::cleanPath(fi.absoluteFilePath());
        e.sizeText = formatBytes(fi.size());
        e.resumeProgress = readResumeProgress(e.filePath);
        m_allEntries.push_back(std::move(e));
    };

    // 1. Direct .zip files in downloadsDir
    const QFileInfoList rootZips = baseDir.entryInfoList(
        {QStringLiteral("*.zip")}, QDir::Files | QDir::Readable, QDir::Name);
    if (!rootZips.isEmpty()) {
        const QString generalCourse = tr("عمومی");
        m_courseNames.append(generalCourse);
        for (const QFileInfo &fi : rootZips) {
            addZipFile(generalCourse, fi);
        }
    }

    // 2. Course subfolders (1 level deep inside LibreConnect downloadsDir)
    const QFileInfoList subDirs = baseDir.entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
    for (const QFileInfo &sub : subDirs) {
        const QDir courseDir(sub.absoluteFilePath());
        const QFileInfoList zips = courseDir.entryInfoList(
            {QStringLiteral("*.zip")}, QDir::Files | QDir::Readable, QDir::Name);
        if (zips.isEmpty()) {
            continue;
        }
        const QString cName = sub.fileName();
        if (!m_courseNames.contains(cName)) {
            m_courseNames.append(cName);
        }
        for (const QFileInfo &fi : zips) {
            addZipFile(cName, fi);
        }
    }

    if (!m_courseNames.isEmpty()) {
        m_courseNames.prepend(allCoursesLabel());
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
    for (auto &e : m_filtered) {
        e.resumeProgress = readResumeProgress(e.filePath);
    }
    if (!m_filtered.isEmpty()) {
        emit dataChanged(index(0), index(m_filtered.size() - 1), {ResumeProgressRole});
    }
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
    endResetModel();
    emit navigationChanged();
}
