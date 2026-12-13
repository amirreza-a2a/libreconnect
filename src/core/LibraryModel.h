#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtQml/qqmlregistration.h>

namespace LibreConnect {

struct LibraryEntry {
    QString courseName;
    QString title;
    QString fileName;
    QString filePath;
    QString sizeText;
    double resumeProgress = 0.0;
};

} // namespace LibreConnect

class LibraryModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString downloadsDir READ downloadsDir WRITE setDownloadsDir NOTIFY downloadsDirChanged)
    Q_PROPERTY(QString currentFilePath READ currentFilePath WRITE setCurrentFilePath NOTIFY currentFilePathChanged)
    Q_PROPERTY(QString selectedCourse READ selectedCourse WRITE setSelectedCourse NOTIFY filterChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(QStringList courseNames READ courseNames NOTIFY libraryChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY libraryChanged)
    Q_PROPERTY(bool hasPreviousSession READ hasPreviousSession NOTIFY navigationChanged)
    Q_PROPERTY(bool hasNextSession READ hasNextSession NOTIFY navigationChanged)

public:
    enum Roles {
        CourseNameRole = Qt::UserRole + 1,
        TitleRole,
        FileNameRole,
        FilePathRole,
        SizeTextRole,
        ResumeProgressRole,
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

    QString selectedCourse() const { return m_selectedCourse; }
    void setSelectedCourse(const QString &course);

    QString searchQuery() const { return m_searchQuery; }
    void setSearchQuery(const QString &query);

    QStringList courseNames() const { return m_courseNames; }
    int totalCount() const { return m_allEntries.size(); }
    bool hasPreviousSession() const { return !adjacentSessionPath(-1).isEmpty(); }
    bool hasNextSession() const { return !adjacentSessionPath(1).isEmpty(); }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshProgress();
    Q_INVOKABLE QString adjacentSessionPath(int delta) const;
    Q_INVOKABLE void openDownloadsFolder() const;

signals:
    void downloadsDirChanged();
    void currentFilePathChanged();
    void filterChanged();
    void libraryChanged();
    void navigationChanged();

private:
    static QString allCoursesLabel();
    void rebuildFiltered();
    static double readResumeProgress(const QString &filePath);
    static QString formatBytes(qint64 bytes);

    QString m_downloadsDir;
    QString m_currentFilePath;
    QString m_selectedCourse;
    QString m_searchQuery;
    QStringList m_courseNames;
    QVector<LibreConnect::LibraryEntry> m_allEntries;
    QVector<LibreConnect::LibraryEntry> m_filtered;
};
