#include "FfmpegLocator.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStandardPaths>

namespace LibreConnect {

namespace {

struct FfmpegProbeCache
{
    QMutex mutex;
    QHash<QString, QString> devicesByExe;
    QHash<QString, QString> encodersByExe;
    QHash<QString, QString> sourcesByExeAndFormat;
    QHash<QString, QString> dshowByExe;
    QHash<QString, QString> v4l2ByExeAndNode;
};

FfmpegProbeCache &probeCache()
{
    static FfmpegProbeCache cache;
    return cache;
}

QString runFfmpegProbe(const QString &ffmpegExe, const QStringList &args, int timeoutMs = 4000)
{
    if (ffmpegExe.isEmpty()) {
        return {};
    }
    ScopedFfmpegProcess scoped;
    QProcess &proc = scoped.process();
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(ffmpegExe, args);
    if (!proc.waitForStarted(2000)) {
        return {};
    }
    if (!proc.waitForFinished(timeoutMs)) {
        scoped.terminateNow(300);
        return {};
    }
    return QString::fromUtf8(proc.readAllStandardOutput());
}

} // namespace

void ScopedFfmpegProcess::terminateNow(int waitMs)
{
    if (m_process.state() == QProcess::NotRunning) {
        return;
    }
    m_process.closeWriteChannel();
    m_process.terminate();
    if (!m_process.waitForFinished(waitMs)) {
        m_process.kill();
        m_process.waitForFinished(waitMs);
    }
}

QString FfmpegLocator::findFfmpegExecutable()
{
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QStringList candidates = {
        appDir + QStringLiteral("/ffmpeg.exe"),
        appDir + QStringLiteral("/bin/ffmpeg.exe")
    };
#else
    const QStringList candidates = {
        appDir + QStringLiteral("/ffmpeg"),
        appDir + QStringLiteral("/bin/ffmpeg")
    };
#endif
    for (const QString &candidate : candidates) {
        const QFileInfo fi(candidate);
        if (fi.exists() && fi.isFile()) {
            return fi.absoluteFilePath();
        }
    }
    return QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
}

QString FfmpegLocator::queryDevicesOutput(const QString &ffmpegExe, bool useCache)
{
    if (ffmpegExe.isEmpty()) {
        return {};
    }
    auto &cache = probeCache();
    if (useCache) {
        QMutexLocker locker(&cache.mutex);
        const auto it = cache.devicesByExe.constFind(ffmpegExe);
        if (it != cache.devicesByExe.cend()) {
            return *it;
        }
    }
    const QString out = runFfmpegProbe(ffmpegExe, {QStringLiteral("-hide_banner"), QStringLiteral("-devices")});
    if (!out.isEmpty()) {
        QMutexLocker locker(&cache.mutex);
        cache.devicesByExe.insert(ffmpegExe, out);
    }
    return out;
}

QString FfmpegLocator::queryEncodersOutput(const QString &ffmpegExe, bool useCache)
{
    if (ffmpegExe.isEmpty()) {
        return {};
    }
    auto &cache = probeCache();
    if (useCache) {
        QMutexLocker locker(&cache.mutex);
        const auto it = cache.encodersByExe.constFind(ffmpegExe);
        if (it != cache.encodersByExe.cend()) {
            return *it;
        }
    }
    const QString out = runFfmpegProbe(ffmpegExe, {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
    if (!out.isEmpty()) {
        QMutexLocker locker(&cache.mutex);
        cache.encodersByExe.insert(ffmpegExe, out);
    }
    return out;
}

QString FfmpegLocator::querySourcesOutput(const QString &ffmpegExe, const QString &inputFormat, bool useCache)
{
    if (ffmpegExe.isEmpty() || inputFormat.isEmpty()) {
        return {};
    }
    const QString key = ffmpegExe + QLatin1Char('|') + inputFormat;
    auto &cache = probeCache();
    if (useCache) {
        QMutexLocker locker(&cache.mutex);
        const auto it = cache.sourcesByExeAndFormat.constFind(key);
        if (it != cache.sourcesByExeAndFormat.cend()) {
            return *it;
        }
    }
    const QString out = runFfmpegProbe(
        ffmpegExe,
        {QStringLiteral("-hide_banner"), QStringLiteral("-sources"), inputFormat});
    {
        QMutexLocker locker(&cache.mutex);
        cache.sourcesByExeAndFormat.insert(key, out);
    }
    return out;
}

QString FfmpegLocator::queryDshowDevicesOutput(const QString &ffmpegExe, bool useCache)
{
    if (ffmpegExe.isEmpty()) {
        return {};
    }
    auto &cache = probeCache();
    if (useCache) {
        QMutexLocker locker(&cache.mutex);
        const auto it = cache.dshowByExe.constFind(ffmpegExe);
        if (it != cache.dshowByExe.cend()) {
            return *it;
        }
    }
    const QString out = runFfmpegProbe(
        ffmpegExe,
        {QStringLiteral("-hide_banner"),
         QStringLiteral("-list_devices"), QStringLiteral("true"),
         QStringLiteral("-f"), QStringLiteral("dshow"),
         QStringLiteral("-i"), QStringLiteral("dummy")});
    {
        QMutexLocker locker(&cache.mutex);
        cache.dshowByExe.insert(ffmpegExe, out);
    }
    return out;
}

QString FfmpegLocator::queryV4l2FormatsOutput(const QString &ffmpegExe, const QString &deviceNode, bool useCache)
{
    if (ffmpegExe.isEmpty() || deviceNode.isEmpty()) {
        return {};
    }
    const QString key = ffmpegExe + QLatin1Char('|') + deviceNode;
    auto &cache = probeCache();
    if (useCache) {
        QMutexLocker locker(&cache.mutex);
        const auto it = cache.v4l2ByExeAndNode.constFind(key);
        if (it != cache.v4l2ByExeAndNode.cend()) {
            return *it;
        }
    }
    const QString out = runFfmpegProbe(
        ffmpegExe,
        {QStringLiteral("-hide_banner"),
         QStringLiteral("-f"), QStringLiteral("v4l2"),
         QStringLiteral("-list_formats"), QStringLiteral("all"),
         QStringLiteral("-i"), deviceNode},
        2500);
    {
        QMutexLocker locker(&cache.mutex);
        cache.v4l2ByExeAndNode.insert(key, out);
    }
    return out;
}

bool FfmpegLocator::hasInputDeviceInOutput(const QString &devicesOutput, const QString &deviceName)
{
    if (devicesOutput.isEmpty() || deviceName.isEmpty()) {
        return false;
    }
    // Format: " D  pulse  ..." or " DE video4linux2,v4l2  ..."
    static const QRegularExpression lineRe(QStringLiteral(R"(^\s*D[E\s]\s+([A-Za-z0-9_,]+)\b)"));
    const QStringList lines = devicesOutput.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QRegularExpressionMatch m = lineRe.match(line);
        if (!m.hasMatch()) {
            continue;
        }
        const QStringList names = m.captured(1).split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString &n : names) {
            if (n.compare(deviceName, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool FfmpegLocator::hasEncoderInOutput(const QString &encodersOutput, const QString &encoderName)
{
    if (encodersOutput.isEmpty() || encoderName.isEmpty()) {
        return false;
    }
    // Format: " V....D libx264 ..." or " A....D nellymoser ..."
    static const QRegularExpression lineRe(QStringLiteral(R"(^\s*[VAS][.F][.S][.X][.B][.D]\s+([A-Za-z0-9_\-]+)\b)"));
    const QStringList lines = encodersOutput.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QRegularExpressionMatch m = lineRe.match(line);
        if (m.hasMatch() && m.captured(1).compare(encoderName, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

bool FfmpegLocator::hasInputDevice(const QString &ffmpegExe, const QString &deviceName)
{
    return hasInputDeviceInOutput(queryDevicesOutput(ffmpegExe, true), deviceName);
}

bool FfmpegLocator::hasEncoder(const QString &ffmpegExe, const QString &encoderName)
{
    return hasEncoderInOutput(queryEncodersOutput(ffmpegExe, true), encoderName);
}

QList<MediaDeviceInfo> FfmpegLocator::parseSourcesOutput(const QString &output, const QString &format)
{
    QList<MediaDeviceInfo> defaults;
    QList<MediaDeviceInfo> regular;
    QList<MediaDeviceInfo> monitors;

    static const QRegularExpression sourceLineRe(
        QStringLiteral(R"(^\s*(\*)?\s*([^\s\[]+)\s*(?:\[([^\]]*)\])?)"));
    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty()
            || line.startsWith(QLatin1String("Auto-detected"), Qt::CaseInsensitive)
            || line.startsWith(QLatin1String("Cannot "), Qt::CaseInsensitive)) {
            continue;
        }
        const QRegularExpressionMatch m = sourceLineRe.match(rawLine);
        if (!m.hasMatch()) {
            continue;
        }
        const bool isDefault = !m.captured(1).isEmpty();
        const QString id = m.captured(2).trimmed();
        if (id.isEmpty()) {
            continue;
        }
        if (format == QLatin1String("alsa")
            && (id == QLatin1String("null") || id == QLatin1String("lavrate")
                || id == QLatin1String("samplerate") || id == QLatin1String("speexrate")
                || id == QLatin1String("upmix") || id == QLatin1String("vdownmix")
                || id.startsWith(QLatin1String("usbstream:")))) {
            continue;
        }
        QString label = m.captured(3).trimmed();
        if (label.isEmpty()) {
            label = id;
        }

        MediaDeviceInfo info;
        info.id = id;
        info.label = label;
        info.format = format;
        info.isDefault = isDefault;

        if (id.endsWith(QLatin1String(".monitor"), Qt::CaseInsensitive)) {
            monitors.append(info);
        } else if (isDefault) {
            defaults.append(info);
        } else {
            regular.append(info);
        }
    }

    QList<MediaDeviceInfo> out;
    out.reserve(defaults.size() + regular.size() + monitors.size());
    out.append(defaults);
    out.append(regular);
    out.append(monitors);
    return out;
}

QList<MediaDeviceInfo> FfmpegLocator::parseDshowDevicesOutput(const QString &output, bool video)
{
    QList<MediaDeviceInfo> out;
    if (output.isEmpty()) {
        return out;
    }

    enum class Section { Unknown, Video, Audio };
    Section currentSection = Section::Unknown;

    static const QRegularExpression devLineRe(
        QStringLiteral(R"(\[dshow[^\]]*\]\s+\"([^\"]+)\"(?:\s+\((video|audio|none)\))?)"));
    static const QRegularExpression altLineRe(
        QStringLiteral(R"(\[dshow[^\]]*\]\s+Alternative name\s+\"([^\"]+)\")"));

    const QStringList lines = output.split(QLatin1Char('\n'));
    bool lastMatchedTarget = false;

    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.contains(QLatin1String("DirectShow video devices"), Qt::CaseInsensitive)) {
            currentSection = Section::Video;
            lastMatchedTarget = false;
            continue;
        }
        if (line.contains(QLatin1String("DirectShow audio devices"), Qt::CaseInsensitive)) {
            currentSection = Section::Audio;
            lastMatchedTarget = false;
            continue;
        }

        const QRegularExpressionMatch altMatch = altLineRe.match(line);
        if (altMatch.hasMatch()) {
            if (lastMatchedTarget && !out.isEmpty()) {
                const QString moniker = altMatch.captured(1).trimmed();
                if (!moniker.isEmpty()) {
                    out.last().id = moniker;
                }
            }
            lastMatchedTarget = false;
            continue;
        }

        const QRegularExpressionMatch devMatch = devLineRe.match(line);
        if (!devMatch.hasMatch()) {
            lastMatchedTarget = false;
            continue;
        }

        const QString friendlyName = devMatch.captured(1).trimmed();
        const QString inlineKind = devMatch.captured(2).trimmed().toLower();
        bool matches = false;
        if (!inlineKind.isEmpty()) {
            matches = video ? (inlineKind == QLatin1String("video"))
                            : (inlineKind == QLatin1String("audio"));
        } else if (currentSection != Section::Unknown) {
            matches = video ? (currentSection == Section::Video)
                            : (currentSection == Section::Audio);
        }

        if (matches && !friendlyName.isEmpty()) {
            MediaDeviceInfo info;
            info.id = friendlyName;
            info.label = friendlyName;
            info.format = QStringLiteral("dshow");
            info.isDefault = out.isEmpty();
            out.append(info);
            lastMatchedTarget = true;
        } else {
            lastMatchedTarget = false;
        }
    }
    return out;
}

QList<MediaDeviceInfo> FfmpegLocator::parseAlsaPcmOutput(const QString &procAsoundPcm)
{
    QList<MediaDeviceInfo> out;
    const QStringList lines = procAsoundPcm.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    static const QRegularExpression pcmRe(QStringLiteral(R"(^(\d+)-(\d+):\s*(.+)$)"));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (!line.contains(QLatin1String("capture"), Qt::CaseInsensitive)) {
            continue;
        }
        const QRegularExpressionMatch m = pcmRe.match(line);
        if (!m.hasMatch()) {
            continue;
        }
        const int card = m.captured(1).toInt();
        const int dev = m.captured(2).toInt();
        const QString desc = m.captured(3).section(QLatin1Char(':'), 0, 0).trimmed();
        MediaDeviceInfo info;
        info.id = QStringLiteral("plughw:%1,%2").arg(card).arg(dev);
        info.label = desc.isEmpty() ? info.id : QStringLiteral("%1 (%2)").arg(desc, info.id);
        info.format = QStringLiteral("alsa");
        info.isDefault = false;
        out.append(info);
    }
    return out;
}

bool FfmpegLocator::v4l2OutputHasCaptureFormats(const QString &output, bool *supportsMjpegOut)
{
    if (supportsMjpegOut) {
        *supportsMjpegOut = false;
    }
    if (output.isEmpty()) {
        return false;
    }
    bool hasFormats = false;
    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.contains(QLatin1String("Compressed:")) || line.contains(QLatin1String("Raw       :"))
            || line.contains(QLatin1String("Raw:"))) {
            hasFormats = true;
            if (supportsMjpegOut && line.contains(QLatin1String("mjpeg"), Qt::CaseInsensitive)) {
                *supportsMjpegOut = true;
            }
        }
    }
    return hasFormats;
}

void FfmpegLocator::clearCacheForTest()
{
    auto &cache = probeCache();
    QMutexLocker locker(&cache.mutex);
    cache.devicesByExe.clear();
    cache.encodersByExe.clear();
    cache.sourcesByExeAndFormat.clear();
    cache.dshowByExe.clear();
    cache.v4l2ByExeAndNode.clear();
}

} // namespace LibreConnect
