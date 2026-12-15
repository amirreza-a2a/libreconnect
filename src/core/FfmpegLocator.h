#pragma once

#include <QList>
#include <QProcess>
#include <QString>
#include <QStringList>

namespace LibreConnect {

struct MediaDeviceInfo
{
    QString id;
    QString label;
    QString format; // e.g. "pulse", "alsa", "v4l2", "dshow"
    bool isDefault = false;
    bool supportsMjpeg = false;

    bool operator==(const MediaDeviceInfo &other) const = default;
};

class ScopedFfmpegProcess
{
public:
    ScopedFfmpegProcess() = default;
    ~ScopedFfmpegProcess() { terminateNow(); }

    ScopedFfmpegProcess(const ScopedFfmpegProcess &) = delete;
    ScopedFfmpegProcess &operator=(const ScopedFfmpegProcess &) = delete;

    QProcess &process() { return m_process; }
    const QProcess &process() const { return m_process; }
    void terminateNow(int waitMs = 1000);

private:
    QProcess m_process;
};

class FfmpegLocator
{
public:
    static QString findFfmpegExecutable();

    static QString queryDevicesOutput(const QString &ffmpegExe, bool useCache = true);
    static QString queryEncodersOutput(const QString &ffmpegExe, bool useCache = true);
    static QString querySourcesOutput(const QString &ffmpegExe, const QString &inputFormat, bool useCache = true);
    static QString queryDshowDevicesOutput(const QString &ffmpegExe, bool useCache = true);
    static QString queryV4l2FormatsOutput(const QString &ffmpegExe, const QString &deviceNode, bool useCache = true);

    static bool hasInputDeviceInOutput(const QString &devicesOutput, const QString &deviceName);
    static bool hasEncoderInOutput(const QString &encodersOutput, const QString &encoderName);
    static bool hasInputDevice(const QString &ffmpegExe, const QString &deviceName);
    static bool hasEncoder(const QString &ffmpegExe, const QString &encoderName);

    static QList<MediaDeviceInfo> parseSourcesOutput(const QString &output, const QString &format);
    static QList<MediaDeviceInfo> parseDshowDevicesOutput(const QString &output, bool video);
    static QList<MediaDeviceInfo> parseAlsaPcmOutput(const QString &procAsoundPcm);
    static bool v4l2OutputHasCaptureFormats(const QString &output, bool *supportsMjpegOut = nullptr);

    static void clearCacheForTest();
};

} // namespace LibreConnect
