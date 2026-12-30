#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

#include "ChatModel.h"
#include "TimelineModels.h"
#include "WhiteboardEngine.h"

class TimelineEngine : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString loadingStage READ loadingStage NOTIFY loadingChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString archiveName READ archiveName NOTIFY loadedChanged)
    Q_PROPERTY(QString archivePath READ archivePath NOTIFY loadedChanged)
    Q_PROPERTY(bool hasScreenshare READ hasScreenshare NOTIFY loadedChanged)
    Q_PROPERTY(bool hasWebcam READ hasWebcam NOTIFY loadedChanged)
    Q_PROPERTY(int audioSegmentCount READ audioSegmentCount NOTIFY loadedChanged)
    Q_PROPERTY(int videoSegmentCount READ videoSegmentCount NOTIFY loadedChanged)
    Q_PROPERTY(int webcamSegmentCount READ webcamSegmentCount NOTIFY loadedChanged)
    Q_PROPERTY(int whiteboardEventCount READ whiteboardEventCount NOTIFY loadedChanged)
    Q_PROPERTY(int pdfEventCount READ pdfEventCount NOTIFY loadedChanged)
    Q_PROPERTY(double totalDuration READ totalDuration NOTIFY loadedChanged)
    Q_PROPERTY(QVariantList audioTimelineMarkers READ audioTimelineMarkers NOTIFY loadedChanged)
    Q_PROPERTY(QVariantList videoTimelineMarkers READ videoTimelineMarkers NOTIFY loadedChanged)
    Q_PROPERTY(QVariantList webcamTimelineMarkers READ webcamTimelineMarkers NOTIFY loadedChanged)
    Q_PROPERTY(ChatModel *chatModel READ chatModel CONSTANT)
    Q_PROPERTY(WhiteboardEngine *whiteboardEngine READ whiteboardEngine CONSTANT)

public:
    explicit TimelineEngine(QObject *parent = nullptr);
    ~TimelineEngine() override;

    bool loading() const { return m_loading; }
    QString loadingStage() const { return m_loadingStage; }
    bool loaded() const { return m_loaded; }
    QString statusMessage() const { return m_statusMessage; }
    QString errorMessage() const { return m_errorMessage; }
    QString archiveName() const { return m_archiveName; }
    QString archivePath() const { return m_archivePath; }
    bool hasScreenshare() const { return !m_videoSegments.isEmpty(); }
    bool hasWebcam() const { return !m_webcamSegments.isEmpty(); }
    int audioSegmentCount() const { return static_cast<int>(m_audioSegments.size()); }
    int videoSegmentCount() const { return static_cast<int>(m_videoSegments.size()); }
    int webcamSegmentCount() const { return static_cast<int>(m_webcamSegments.size()); }
    int whiteboardEventCount() const { return m_whiteboardEvents; }
    int pdfEventCount() const { return m_pdfEvents; }
    double totalDuration() const { return m_totalDuration; }
    QVariantList audioTimelineMarkers() const { return m_audioMarkers; }
    QVariantList videoTimelineMarkers() const { return m_videoMarkers; }
    QVariantList webcamTimelineMarkers() const { return m_webcamMarkers; }
    ChatModel *chatModel() { return &m_chatModel; }
    WhiteboardEngine *whiteboardEngine() { return &m_whiteboardEngine; }

    const QVector<LibreConnect::MediaSegment> &audioSegments() const { return m_audioSegments; }
    const QVector<LibreConnect::MediaSegment> &videoSegments() const { return m_videoSegments; }
    const QVector<LibreConnect::MediaSegment> &webcamSegments() const { return m_webcamSegments; }
    std::shared_ptr<QTemporaryDir> tempDirHandle() const { return m_tempDir; }

    Q_INVOKABLE void openZip(const QString &zipPathOrUrl);
    Q_INVOKABLE void updateArchivePathIfMatching(const QString &oldPath, const QString &newPath);

    static bool extractZip(const QString &zipPath, const QString &destDir, QString &errorOut);
    static QDateTime parseStartTimeFromXml(const QString &xmlPath);
    static QHash<QString, double> parseMainstreamOffsets(const QString &xmlPath);
    static double probeDuration(const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut);
    static double probeFlvNative(const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut);
    static QVector<LibreConnect::ChatEntry> parseChatXml(const QString &xmlPath, const QDateTime &t0);
    static QVector<LibreConnect::ChatEntry> parseChatFromDirectory(const QString &extractedDir, const QDateTime &t0);

signals:
    void loadingChanged();
    void loadedChanged();
    void statusMessageChanged();
    void errorMessageChanged();
    void timelineReady();

private:
    static QVariantList buildMarkers(const QVector<LibreConnect::MediaSegment> &segments, double totalDuration);

    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<QTemporaryDir> m_tempDir;
    ChatModel m_chatModel;
    WhiteboardEngine m_whiteboardEngine;

    quint64 m_loadGeneration = 0;
    bool m_loading = false;
    QString m_loadingStage;
    bool m_loaded = false;
    QString m_statusMessage;
    QString m_errorMessage;
    QString m_archiveName;
    QString m_archivePath;
    double m_totalDuration = 0.0;
    int m_whiteboardEvents = 0;
    int m_pdfEvents = 0;

    QVector<LibreConnect::MediaSegment> m_audioSegments;
    QVector<LibreConnect::MediaSegment> m_videoSegments;
    QVector<LibreConnect::MediaSegment> m_webcamSegments;
    QVariantList m_audioMarkers;
    QVariantList m_videoMarkers;
    QVariantList m_webcamMarkers;
};
