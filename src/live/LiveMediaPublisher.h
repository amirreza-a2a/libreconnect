#pragma once

#include "FfmpegLocator.h"
#include "LiveFlvTagReader.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

namespace LibreConnect {

enum class CapturePlatform
{
    Linux,
    Windows
};

struct CaptureCapabilities
{
    CapturePlatform platform =
#ifdef Q_OS_WIN
        CapturePlatform::Windows;
#else
        CapturePlatform::Linux;
#endif
    bool hasPulse = false;
    bool hasAlsa = false;
    bool hasV4l2 = false;
    bool hasDshow = false;
    bool hasNellymoser = false;
    bool hasAac = false;
    bool hasLibx264 = false;
    bool hasLibopenh264 = false;
    bool hasFlvVideo = false;
};

struct AudioCaptureSpec
{
    QString deviceId;
    QString inputFormat; // optional override: "pulse", "alsa", "dshow"
    bool preferNellymoser = true;
    bool dummyLavfi = false;
};

struct VideoCaptureSpec
{
    QString deviceId;
    QString inputFormat; // optional override: "v4l2", "dshow"
    bool supportsMjpeg = true;
    bool dummyLavfi = false;
};

class LiveMediaPublisher : public QObject
{
    Q_OBJECT

public:
    explicit LiveMediaPublisher(QObject *parent = nullptr);
    ~LiveMediaPublisher() override;

    static bool isDummyPublishEnabled();
    static CaptureCapabilities probeCapabilities(const QString &ffmpegExe);
    static QList<MediaDeviceInfo> enumerateAudioDevices(const QString &ffmpegExe = QString(), bool refresh = false);
    static QList<MediaDeviceInfo> enumerateVideoDevices(const QString &ffmpegExe = QString(), bool refresh = false);

    static QString selectAudioEncoder(const CaptureCapabilities &caps, bool preferNellymoser = true);
    static QString selectVideoEncoder(const CaptureCapabilities &caps);
    static QStringList buildAudioArgs(const AudioCaptureSpec &spec, const CaptureCapabilities &caps);
    static QStringList buildVideoArgs(const VideoCaptureSpec &spec, const CaptureCapabilities &caps);

    bool startAudio(const QString &deviceId = QString(),
                    const QString &inputFormat = QString(),
                    bool preferNellymoser = true);
    void stopAudio();

    bool startVideo(const QString &deviceId = QString(),
                    const QString &inputFormat = QString(),
                    bool supportsMjpeg = true);
    void stopVideo();

    void stopAll(bool resetEpoch = true);

    bool isAudioRunning() const;
    bool isVideoRunning() const;

    void setDummyModeForTest(bool enabled) { m_dummyModeOverride = enabled ? 1 : 0; }
    void setSkipProcessSpawnForTest(bool skip) { m_skipProcessSpawnForTest = skip; }
    void setFfmpegPathForTest(const QString &path) { m_ffmpegOverride = path; }

signals:
    void audioTagReady(quint32 timestampMs, const QByteArray &payload);
    void videoTagReady(quint32 timestampMs, const QByteArray &payload);
    void audioError(const QString &message);
    void videoError(const QString &message);
    void stateChanged();

private:
    QString resolveFfmpegPath() const;
    bool effectiveDummyMode() const;
    bool startVideoInternal(const VideoCaptureSpec &spec, const CaptureCapabilities &caps);

    std::unique_ptr<ScopedFfmpegProcess> m_audioProcess;
    std::unique_ptr<ScopedFfmpegProcess> m_videoProcess;
    LiveFlvTagReader m_audioTagReader;
    LiveFlvTagReader m_videoTagReader;
    QByteArray m_audioStderrTail;
    QByteArray m_videoStderrTail;

    QElapsedTimer m_publishEpoch;
    qint64 m_audioProcessOffsetMs = 0;
    qint64 m_videoProcessOffsetMs = 0;
    qint64 m_lastAudioTimestampMs = 0;
    qint64 m_lastVideoTimestampMs = 0;
    bool m_hasAudioTimestamp = false;
    bool m_hasVideoTimestamp = false;

    VideoCaptureSpec m_lastVideoSpec;
    CaptureCapabilities m_lastVideoCaps;
    qint64 m_videoTagsThisRun = 0;
    bool m_videoMjpegFallbackUsed = false;

    int m_dummyModeOverride = -1; // -1 = follow env, 0 = false, 1 = true
    bool m_skipProcessSpawnForTest = false;
    QString m_ffmpegOverride;
};

} // namespace LibreConnect
