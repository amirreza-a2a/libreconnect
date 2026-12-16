#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <cstdint>
#include <memory>

class QThread;
class QXmlStreamWriter;

namespace LibreConnect {

class LiveSessionRecorder : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Idle,
        Active,
        Finalizing
    };

    explicit LiveSessionRecorder(QObject *parent = nullptr);
    ~LiveSessionRecorder() override;

    bool start(const QString &downloadsDir, const QString &roomName, QString *errorOut = nullptr);

    void pushAudioTag(const QString &streamKey,
                      quint32 timestampMs,
                      const QByteArray &payload,
                      const QByteArray &initPayload = QByteArray());

    void pushVideoTag(const QString &streamKey,
                      quint32 timestampMs,
                      const QByteArray &payload,
                      const QByteArray &initPayload = QByteArray(),
                      const QByteArray &keyframePayload = QByteArray());

    void pushChatMessage(const QString &sender,
                         const QString &text,
                         const QString &fromPid = QString(),
                         const QString &color = QString(),
                         qint64 whenMs = 0,
                         bool hasWhen = false);

    void closeStream(const QString &streamKey);
    void setRoomName(const QString &roomName);
    void stopAsync();
    void finalizeSyncOnShutdown();

    State state() const noexcept { return m_state; }
    bool isActive() const noexcept { return m_state == State::Active; }
    bool isFinalizing() const noexcept { return m_state == State::Finalizing; }
    qint64 bytesWritten() const noexcept { return m_bytesWritten; }
    bool hasMediaPayload() const noexcept { return m_hasMediaPayload; }
    QString stagingDirPath() const { return m_stagingDirPath; }

    static QString resolveCourseTargetDir(const QString &downloadsDir, const QString &roomName);
    static QString buildUniqueZipPath(const QString &downloadsDir,
                                      const QString &roomName,
                                      const QDateTime &startDt);
    static bool writeStoredZipFromDirectory(const QString &stagingDir,
                                            const QString &destZipPath,
                                            QString *errorOut = nullptr);

signals:
    void finishedSaved(const QString &zipPath);
    void finishedEmpty();
    void finishedError(const QString &errorMessage);

private:
    struct RecordedStream {
        bool isVideo = false;
        QString baseName;
        std::shared_ptr<QFile> flvFile;
        bool hasBaseTimestamp = false;
        quint32 baseTimestampMs = 0;
        quint32 lastTimestampMs = 0;
        qint64 tagsSinceFlush = 0;
    };

    void pushFlvTagInternal(const QString &streamKey,
                            bool isVideo,
                            std::uint8_t tagType,
                            quint32 timestampMs,
                            const QByteArray &payload,
                            const QByteArray &initPayload,
                            const QByteArray &keyframePayload);
    void closeAllOpenFiles();
    void flushOpenFiles();
    void cleanupStagingDir();
    void waitAndDeleteFinalizeThread();

    static QString formatAdobeXmlDate(const QDateTime &dt);
    static bool writeStreamMetadataXml(const QString &xmlPath, const QDateTime &startDt);

    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    State m_state = State::Idle;

    QString m_downloadsDir;
    QString m_roomName;
    QString m_stagingDirPath;
    QDateTime m_recordingStartDt;
    QElapsedTimer m_elapsedTimer;

    QHash<QString, RecordedStream> m_streams;
    int m_nextAudioIndex = 0;
    int m_nextVideoIndex = 0;
    qint64 m_bytesWritten = 0;
    bool m_hasMediaPayload = false;

    QFile m_chatFile;
    std::unique_ptr<QXmlStreamWriter> m_chatWriter;
    int m_chatMessageCount = 0;

    QTimer m_flushTimer;
    QThread *m_finalizeThread = nullptr;
};

} // namespace LibreConnect
