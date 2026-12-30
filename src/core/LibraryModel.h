#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QtQml/qqmlregistration.h>

namespace LibreConnect {

struct LibraryEntry {
    QString courseName;
    bool isGeneralCourse = false;
    QString title;
    QString fileName;
    QString filePath;
    QString sizeText;
    QString modifiedDateText;
    qint64 modifiedMs = 0;
    double resumeProgress = 0.0;
};

} // namespace LibreConnect

class LibraryModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString downloadsDir READ downloadsDir WRITE setDownloadsDir NOTIFY downloadsDirChanged)
    Q_PROPERTY(QString currentFilePath READ currentFilePath WRITE setCurrentFilePath NOTIFY currentFilePathChanged)
    Q_PROPERTY(QString uiLanguage READ uiLanguage WRITE setUiLanguage NOTIFY uiLanguageChanged)
    Q_PROPERTY(QString selectedCourse READ selectedCourse WRITE setSelectedCourse NOTIFY filterChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(int sortMode READ sortMode WRITE setSortMode NOTIFY filterChanged)
    Q_PROPERTY(QStringList courseNames READ courseNames NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList courseChips READ courseChips NOTIFY libraryChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY libraryChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(bool hasPreviousSession READ hasPreviousSession NOTIFY navigationChanged)
    Q_PROPERTY(bool hasNextSession READ hasNextSession NOTIFY navigationChanged)

public:
    enum SortMode {
        SortNewest = 0,
        SortName = 1,
        SortUnwatchedFirst = 2
    };
    Q_ENUM(SortMode)

    enum Roles {
        CourseNameRole = Qt::UserRole + 1,
        TitleRole,
        FileNameRole,
        FilePathRole,
        SizeTextRole,
        ModifiedDateTextRole,
        ResumeProgressRole,
        IsWatchedRole,
        IsCurrentRole
    };

    explicit LibraryModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString downloadsDir() const { return m_downloadsDir; }
    void setDownloadsDir(const QString &dir);

    QString currentFilePath() const { return m_currentFilePath; }
    void setCurrentFilePath(const QString &path);

    QString uiLanguage() const { return m_uiLanguage; }
    void setUiLanguage(const QString &lang);

    QString selectedCourse() const;
    void setSelectedCourse(const QString &course);

    QString searchQuery() const { return m_searchQuery; }
    void setSearchQuery(const QString &query);

    int sortMode() const { return m_sortMode; }
    void setSortMode(int mode);

    QStringList courseNames() const { return m_courseNames; }
    QVariantList courseChips() const { return m_courseChips; }
    int totalCount() const { return static_cast<int>(m_allEntries.size()); }
    QString lastError() const { return m_lastError; }
    bool hasPreviousSession() const { return !adjacentSessionPath(-1).isEmpty(); }
    bool hasNextSession() const { return !adjacentSessionPath(1).isEmpty(); }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void retranslate();
    Q_INVOKABLE void refreshProgress();
    const QVector<LibreConnect::LibraryEntry> &allEntries() const { return m_allEntries; }
    QVector<LibreConnect::LibraryEntry> entriesForCourse(const QString &courseFilter) const;
    Q_INVOKABLE QStringList sessionPathsForCourse(const QString &courseFilter) const;
    Q_INVOKABLE QString adjacentSessionPath(int delta) const;
    Q_INVOKABLE void openDownloadsFolder() const;
    Q_INVOKABLE void revealInFileManager(const QString &filePath) const;

    Q_INVOKABLE QVariantMap createCourseFolder(const QString &courseName);
    Q_INVOKABLE QVariantMap renameCourseFolder(const QString &oldName, const QString &newName);
    Q_INVOKABLE QVariantMap deleteCourseFolder(const QString &courseName);

    Q_INVOKABLE QVariantMap renameSession(const QString &filePath, const QString &newBaseName);
    Q_INVOKABLE QVariantMap moveSessionToCourse(const QString &filePath, const QString &targetCourse);
    Q_INVOKABLE QVariantMap trashSession(const QString &filePath);

signals:
    void downloadsDirChanged();
    void currentFilePathChanged();
    void uiLanguageChanged();
    void filterChanged();
    void libraryChanged();
    void navigationChanged();
    void lastErrorChanged();
    void sessionPathMigrated(const QString &oldPath, const QString &newPath);

private:
    enum class CourseFilterKind {
        All,
        General,
        NamedFolder
    };

    static QString allCoursesLabel();
    static QString generalCourseLabel();
    static bool isReservedCourseLabel(const QString &name);
    static bool isAllCoursesAlias(const QString &name);
    static bool isGeneralCourseAlias(const QString &name);
    static QString formatModifiedDate(const QDateTime &dt, bool usePersianLocale);
    static double readResumeProgress(const QString &filePath);

    bool usePersianLocale() const;
    bool isInsideDownloadsDir(const QString &candidatePath) const;
    void setLastError(const QString &error);
    QVariantMap makeResult(bool ok, const QString &error = QString(), const QString &filePath = QString());
    void rebuildCourseMetadata();
    void rebuildFiltered();

    QString m_downloadsDir;
    QString m_currentFilePath;
    QString m_uiLanguage;
    CourseFilterKind m_selectedFilterKind = CourseFilterKind::All;
    QString m_selectedFolderName;
    QString m_searchQuery;
    int m_sortMode = SortNewest;
    QStringList m_folderNames;
    QStringList m_courseNames;
    QVariantList m_courseChips;
    QString m_lastError;
    QVector<LibreConnect::LibraryEntry> m_allEntries;
    QVector<LibreConnect::LibraryEntry> m_filtered;
};
