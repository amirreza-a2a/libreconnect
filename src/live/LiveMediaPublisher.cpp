#include "LiveMediaPublisher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <algorithm>

namespace LibreConnect {

namespace {

constexpr qsizetype kMaxStderrBytes = 4096;

void appendTail(QByteArray &tail, const QByteArray &chunk)
{
    if (chunk.isEmpty()) {
        return;
    }
    if (chunk.size() >= kMaxStderrBytes) {
        tail = chunk.right(kMaxStderrBytes);
        return;
    }
    tail.append(chunk);
    if (tail.size() > kMaxStderrBytes) {
        tail.remove(0, tail.size() - kMaxStderrBytes);
    }
}

int parseVideoNodeNumber(const QString &name)
{
    if (!name.startsWith(QLatin1String("video"))) {
        return 999999;
    }
    bool ok = false;
    const int idx = name.mid(5).toInt(&ok);
    return ok ? idx : 999999;
}

} // namespace

LiveMediaPublisher::LiveMediaPublisher(QObject *parent)
    : QObject(parent)
{
    connect(&m_audioTagReader, &LiveFlvTagReader::tagParsed, this,
            [this](quint8 tagType, quint32 timestampMs, const QByteArray &payload) {
                if (tagType != 0x08 || payload.isEmpty()) {
                    return;
                }
                qint64 rawTs = m_audioProcessOffsetMs + static_cast<qint64>(timestampMs);
                if (m_hasAudioTimestamp && rawTs < m_lastAudioTimestampMs) {
                    rawTs = m_lastAudioTimestampMs;
                }
                m_hasAudioTimestamp = true;
                m_lastAudioTimestampMs = rawTs;
                const quint32 clamped = static_cast<quint32>(qBound<qint64>(0, rawTs, 0xFFFFFFFFLL));
                emit audioTagReady(clamped, payload);
            });

    connect(&m_videoTagReader, &LiveFlvTagReader::tagParsed, this,
            [this](quint8 tagType, quint32 timestampMs, const QByteArray &payload) {
                if (tagType != 0x09 || payload.isEmpty()) {
                    return;
                }
                ++m_videoTagsThisRun;
                qint64 rawTs = m_videoProcessOffsetMs + static_cast<qint64>(timestampMs);
                if (m_hasVideoTimestamp && rawTs < m_lastVideoTimestampMs) {
                    rawTs = m_lastVideoTimestampMs;
                }
                m_hasVideoTimestamp = true;
                m_lastVideoTimestampMs = rawTs;
                const quint32 clamped = static_cast<quint32>(qBound<qint64>(0, rawTs, 0xFFFFFFFFLL));
                emit videoTagReady(clamped, payload);
            });
}

LiveMediaPublisher::~LiveMediaPublisher()
{
    stopAll(true);
}

bool LiveMediaPublisher::isDummyPublishEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_DUMMY_PUBLISH") > 0;
}

bool LiveMediaPublisher::effectiveDummyMode() const
{
    if (m_dummyModeOverride >= 0) {
        return m_dummyModeOverride > 0;
    }
    return isDummyPublishEnabled();
}

QString LiveMediaPublisher::resolveFfmpegPath() const
{
    if (!m_ffmpegOverride.isEmpty()) {
        return m_ffmpegOverride;
    }
    return FfmpegLocator::findFfmpegExecutable();
}

CaptureCapabilities LiveMediaPublisher::probeCapabilities(const QString &ffmpegExe)
{
    CaptureCapabilities caps;
    if (ffmpegExe.isEmpty()) {
        return caps;
    }

    const QString devicesOut = FfmpegLocator::queryDevicesOutput(ffmpegExe, true);
    caps.hasPulse = FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("pulse"));
    caps.hasAlsa = FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("alsa"));
    caps.hasV4l2 = FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("v4l2"))
        || FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("video4linux2"));
    caps.hasDshow = FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("dshow"));

    const QString encodersOut = FfmpegLocator::queryEncodersOutput(ffmpegExe, true);
    caps.hasNellymoser = FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("nellymoser"));
    caps.hasAac = FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("aac"));
    caps.hasLibx264 = FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("libx264"));
    caps.hasLibopenh264 = FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("libopenh264"));
    caps.hasFlvVideo = FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("flv"));
    return caps;
}

QList<MediaDeviceInfo> LiveMediaPublisher::enumerateAudioDevices(const QString &ffmpegExeArg, bool refresh)
{
    const QString ffmpegExe = ffmpegExeArg.isEmpty() ? FfmpegLocator::findFfmpegExecutable() : ffmpegExeArg;
    QList<MediaDeviceInfo> out;

    if (isDummyPublishEnabled()) {
        MediaDeviceInfo dummy;
        dummy.id = QStringLiteral("lavfi:sine");
        dummy.label = tr("Test microphone (FFmpeg lavfi)");
        dummy.format = QStringLiteral("lavfi");
        dummy.isDefault = true;
        out.append(dummy);
        return out;
    }

    if (ffmpegExe.isEmpty()) {
        return out;
    }

#ifdef Q_OS_WIN
    const QString dshowOut = FfmpegLocator::queryDshowDevicesOutput(ffmpegExe, !refresh);
    out = FfmpegLocator::parseDshowDevicesOutput(dshowOut, false);
#else
    const CaptureCapabilities caps = probeCapabilities(ffmpegExe);
    if (caps.hasPulse) {
        const QString pulseOut = FfmpegLocator::querySourcesOutput(ffmpegExe, QStringLiteral("pulse"), !refresh);
        out = FfmpegLocator::parseSourcesOutput(pulseOut, QStringLiteral("pulse"));
        if (out.isEmpty()) {
            MediaDeviceInfo def;
            def.id = QStringLiteral("default");
            def.label = tr("System default (PulseAudio / PipeWire)");
            def.format = QStringLiteral("pulse");
            def.isDefault = true;
            out.append(def);
        }
    }
    if (out.isEmpty() && caps.hasAlsa) {
        MediaDeviceInfo def;
        def.id = QStringLiteral("default");
        def.label = tr("System default (ALSA)");
        def.format = QStringLiteral("alsa");
        def.isDefault = true;
        out.append(def);

        QFile pcmFile(QStringLiteral("/proc/asound/pcm"));
        if (pcmFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            out.append(FfmpegLocator::parseAlsaPcmOutput(QString::fromUtf8(pcmFile.readAll())));
        } else {
            const QString alsaOut = FfmpegLocator::querySourcesOutput(ffmpegExe, QStringLiteral("alsa"), !refresh);
            const auto parsed = FfmpegLocator::parseSourcesOutput(alsaOut, QStringLiteral("alsa"));
            for (const auto &dev : parsed) {
                if (dev.id != QLatin1String("default")) {
                    out.append(dev);
                }
            }
        }
    }
#endif
    return out;
}

QList<MediaDeviceInfo> LiveMediaPublisher::enumerateVideoDevices(const QString &ffmpegExeArg, bool refresh)
{
    const QString ffmpegExe = ffmpegExeArg.isEmpty() ? FfmpegLocator::findFfmpegExecutable() : ffmpegExeArg;
    QList<MediaDeviceInfo> out;

    if (isDummyPublishEnabled()) {
        MediaDeviceInfo dummy;
        dummy.id = QStringLiteral("lavfi:testsrc2");
        dummy.label = tr("Test webcam (FFmpeg lavfi)");
        dummy.format = QStringLiteral("lavfi");
        dummy.isDefault = true;
        out.append(dummy);
        return out;
    }

    if (ffmpegExe.isEmpty()) {
        return out;
    }

#ifdef Q_OS_WIN
    const QString dshowOut = FfmpegLocator::queryDshowDevicesOutput(ffmpegExe, !refresh);
    out = FfmpegLocator::parseDshowDevicesOutput(dshowOut, true);
#else
    QDir v4lDir(QStringLiteral("/sys/class/video4linux"));
    if (!v4lDir.exists()) {
        return out;
    }
    QStringList entries = v4lDir.entryList(QStringList{QStringLiteral("video*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    std::sort(entries.begin(), entries.end(), [](const QString &a, const QString &b) {
        return parseVideoNodeNumber(a) < parseVideoNodeNumber(b);
    });

    for (const QString &nodeName : entries) {
        const QString devPath = QStringLiteral("/dev/") + nodeName;
        if (!QFileInfo::exists(devPath)) {
            continue;
        }
        const QString fmtOut = FfmpegLocator::queryV4l2FormatsOutput(ffmpegExe, devPath, !refresh);
        bool supportsMjpeg = false;
        if (!FfmpegLocator::v4l2OutputHasCaptureFormats(fmtOut, &supportsMjpeg)) {
            continue; // Skip metadata-only / non-capture V4L2 nodes (e.g. UVC metadata nodes)
        }

        QString friendly;
        QFile nameFile(v4lDir.filePath(nodeName + QStringLiteral("/name")));
        if (nameFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            friendly = QString::fromUtf8(nameFile.readAll()).trimmed();
        }
        MediaDeviceInfo info;
        info.id = devPath;
        info.label = friendly.isEmpty() ? devPath : QStringLiteral("%1 (%2)").arg(friendly, nodeName);
        info.format = QStringLiteral("v4l2");
        info.isDefault = out.isEmpty();
        info.supportsMjpeg = supportsMjpeg;
        out.append(info);
    }
#endif
    return out;
}

QString LiveMediaPublisher::selectAudioEncoder(const CaptureCapabilities &caps, bool preferNellymoser)
{
    if (preferNellymoser && caps.hasNellymoser) {
        return QStringLiteral("nellymoser");
    }
    if (caps.hasAac) {
        return QStringLiteral("aac");
    }
    if (caps.hasNellymoser) {
        return QStringLiteral("nellymoser");
    }
    return QStringLiteral("aac");
}

QString LiveMediaPublisher::selectVideoEncoder(const CaptureCapabilities &caps)
{
    if (caps.hasLibx264) {
        return QStringLiteral("libx264");
    }
    if (caps.hasLibopenh264) {
        return QStringLiteral("libopenh264");
    }
    if (caps.hasFlvVideo) {
        return QStringLiteral("flv");
    }
    return QStringLiteral("flv");
}

QStringList LiveMediaPublisher::buildAudioArgs(const AudioCaptureSpec &spec, const CaptureCapabilities &caps)
{
    QStringList args{
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-fflags"), QStringLiteral("+nobuffer")
    };

    if (spec.dummyLavfi) {
        args << QStringLiteral("-f") << QStringLiteral("lavfi")
             << QStringLiteral("-re")
             << QStringLiteral("-i") << QStringLiteral("sine=frequency=440:sample_rate=44100");
    } else if (caps.platform == CapturePlatform::Windows || spec.inputFormat == QLatin1String("dshow")) {
        const QString dev = spec.deviceId.isEmpty() ? QStringLiteral("default") : spec.deviceId;
        args << QStringLiteral("-f") << QStringLiteral("dshow")
             << QStringLiteral("-i") << QStringLiteral("audio=%1").arg(dev);
    } else {
        QString fmt = spec.inputFormat;
        if (fmt.isEmpty()) {
            fmt = caps.hasPulse ? QStringLiteral("pulse") : QStringLiteral("alsa");
        }
        const QString dev = spec.deviceId.isEmpty() ? QStringLiteral("default") : spec.deviceId;
        args << QStringLiteral("-f") << fmt
             << QStringLiteral("-i") << dev;
    }

    const QString encoder = selectAudioEncoder(caps, spec.preferNellymoser);
    args << QStringLiteral("-vn");
    if (encoder == QLatin1String("nellymoser")) {
        args << QStringLiteral("-c:a") << QStringLiteral("nellymoser")
             << QStringLiteral("-ar") << QStringLiteral("22050")
             << QStringLiteral("-ac") << QStringLiteral("1");
    } else {
        args << QStringLiteral("-c:a") << QStringLiteral("aac")
             << QStringLiteral("-ar") << QStringLiteral("44100")
             << QStringLiteral("-ac") << QStringLiteral("1")
             << QStringLiteral("-b:a") << QStringLiteral("64k");
    }

    args << QStringLiteral("-flush_packets") << QStringLiteral("1")
         << QStringLiteral("-f") << QStringLiteral("flv")
         << QStringLiteral("pipe:1");
    return args;
}

QStringList LiveMediaPublisher::buildVideoArgs(const VideoCaptureSpec &spec, const CaptureCapabilities &caps)
{
    QStringList args{
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-fflags"), QStringLiteral("+nobuffer"),
        QStringLiteral("-flags"), QStringLiteral("low_delay")
    };

    if (spec.dummyLavfi) {
        args << QStringLiteral("-f") << QStringLiteral("lavfi")
             << QStringLiteral("-re")
             << QStringLiteral("-i") << QStringLiteral("testsrc2=size=640x480:rate=15");
    } else if (caps.platform == CapturePlatform::Windows || spec.inputFormat == QLatin1String("dshow")) {
        const QString dev = spec.deviceId.isEmpty() ? QStringLiteral("default") : spec.deviceId;
        args << QStringLiteral("-f") << QStringLiteral("dshow")
             << QStringLiteral("-video_size") << QStringLiteral("640x480")
             << QStringLiteral("-framerate") << QStringLiteral("15")
             << QStringLiteral("-i") << QStringLiteral("video=%1").arg(dev);
    } else {
        const QString dev = spec.deviceId.isEmpty() ? QStringLiteral("/dev/video0") : spec.deviceId;
        args << QStringLiteral("-f") << QStringLiteral("video4linux2");
        if (spec.supportsMjpeg) {
            args << QStringLiteral("-input_format") << QStringLiteral("mjpeg");
        }
        args << QStringLiteral("-video_size") << QStringLiteral("640x480")
             << QStringLiteral("-framerate") << QStringLiteral("15")
             << QStringLiteral("-i") << dev;
    }

    const QString encoder = selectVideoEncoder(caps);
    args << QStringLiteral("-an");
    if (encoder == QLatin1String("libx264")) {
        args << QStringLiteral("-c:v") << QStringLiteral("libx264")
             << QStringLiteral("-preset") << QStringLiteral("ultrafast")
             << QStringLiteral("-tune") << QStringLiteral("zerolatency")
             << QStringLiteral("-profile:v") << QStringLiteral("baseline")
             << QStringLiteral("-level") << QStringLiteral("3.1")
             << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
             << QStringLiteral("-g") << QStringLiteral("30")
             << QStringLiteral("-b:v") << QStringLiteral("450k")
             << QStringLiteral("-maxrate") << QStringLiteral("600k")
             << QStringLiteral("-bufsize") << QStringLiteral("900k");
    } else if (encoder == QLatin1String("libopenh264")) {
        args << QStringLiteral("-c:v") << QStringLiteral("libopenh264")
             << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
             << QStringLiteral("-g") << QStringLiteral("30")
             << QStringLiteral("-b:v") << QStringLiteral("450k");
    } else {
        args << QStringLiteral("-c:v") << QStringLiteral("flv")
             << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
             << QStringLiteral("-g") << QStringLiteral("30")
             << QStringLiteral("-b:v") << QStringLiteral("450k");
    }

    args << QStringLiteral("-flush_packets") << QStringLiteral("1")
         << QStringLiteral("-f") << QStringLiteral("flv")
         << QStringLiteral("pipe:1");
    return args;
}

bool LiveMediaPublisher::isAudioRunning() const
{
    return m_audioProcess && m_audioProcess->process().state() != QProcess::NotRunning;
}

bool LiveMediaPublisher::isVideoRunning() const
{
    return m_videoProcess && m_videoProcess->process().state() != QProcess::NotRunning;
}

bool LiveMediaPublisher::startAudio(const QString &deviceId,
                                    const QString &inputFormat,
                                    bool preferNellymoser)
{
    stopAudio();

    if (m_skipProcessSpawnForTest) {
        emit stateChanged();
        return true;
    }

    const QString ffmpegExe = resolveFfmpegPath();
    if (ffmpegExe.isEmpty()) {
        emit audioError(tr("ffmpeg was not found for microphone capture."));
        return false;
    }

    if (!m_publishEpoch.isValid()) {
        m_publishEpoch.start();
    }
    const qint64 elapsed = m_publishEpoch.elapsed();
    m_audioProcessOffsetMs = m_hasAudioTimestamp
        ? qMax(elapsed, m_lastAudioTimestampMs + 20)
        : elapsed;

    m_audioTagReader.reset();
    m_audioStderrTail.clear();

    const CaptureCapabilities caps = probeCapabilities(ffmpegExe);
    AudioCaptureSpec spec;
    spec.deviceId = deviceId;
    spec.inputFormat = inputFormat;
    spec.preferNellymoser = preferNellymoser;
    spec.dummyLavfi = effectiveDummyMode() || inputFormat == QLatin1String("lavfi")
        || deviceId.startsWith(QLatin1String("lavfi:"));

    if (!spec.dummyLavfi && spec.deviceId.isEmpty()
        && (caps.platform == CapturePlatform::Windows || spec.inputFormat == QLatin1String("dshow"))) {
        const auto devs = enumerateAudioDevices(ffmpegExe, false);
        if (!devs.isEmpty()) {
            spec.deviceId = devs.constFirst().id;
        }
    }

    auto scoped = std::make_unique<ScopedFfmpegProcess>();
    QProcess &proc = scoped->process();
    QProcess *rawProc = &proc;

    connect(&proc, &QProcess::readyReadStandardOutput, this, [this, rawProc]() {
        if (!m_audioProcess || &m_audioProcess->process() != rawProc) {
            return;
        }
        const QByteArray data = rawProc->readAllStandardOutput();
        if (!data.isEmpty()) {
            m_audioTagReader.feed(data);
            if (m_audioTagReader.hasError()) {
                stopAudio();
                emit audioError(tr("Microphone FLV output stream is invalid."));
            }
        }
    });
    connect(&proc, &QProcess::readyReadStandardError, this, [this, rawProc]() {
        if (!m_audioProcess || &m_audioProcess->process() != rawProc) {
            return;
        }
        appendTail(m_audioStderrTail, rawProc->readAllStandardError());
    });
    connect(&proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, rawProc](int exitCode, QProcess::ExitStatus exitStatus) {
                if (!m_audioProcess || &m_audioProcess->process() != rawProc) {
                    return;
                }
                const QString errTail = QString::fromUtf8(m_audioStderrTail).trimmed();
                rawProc->disconnect(this);
                auto finishedProc = std::shared_ptr<ScopedFfmpegProcess>(std::move(m_audioProcess));
                QTimer::singleShot(0, this, [finishedProc]() {});
                emit stateChanged();
                if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                    emit audioError(errTail.isEmpty()
                                        ? tr("Microphone capture stopped (code %1)").arg(exitCode)
                                        : errTail);
                }
            });

    proc.start(ffmpegExe, buildAudioArgs(spec, caps));
    if (!proc.waitForStarted(2000)) {
        const QString errStr = proc.errorString();
        proc.disconnect(this);
        emit audioError(tr("Failed to start ffmpeg for microphone: %1").arg(errStr));
        return false;
    }

    m_audioProcess = std::move(scoped);
    emit stateChanged();
    return true;
}

void LiveMediaPublisher::stopAudio()
{
    if (m_audioProcess) {
        m_audioProcess->process().disconnect(this);
        m_audioProcess->terminateNow(800);
        m_audioProcess.reset();
        m_audioTagReader.reset();
        emit stateChanged();
    } else {
        m_audioTagReader.reset();
    }
}

bool LiveMediaPublisher::startVideo(const QString &deviceId,
                                    const QString &inputFormat,
                                    bool supportsMjpeg)
{
    stopVideo();

    if (m_skipProcessSpawnForTest) {
        emit stateChanged();
        return true;
    }

    const QString ffmpegExe = resolveFfmpegPath();
    if (ffmpegExe.isEmpty()) {
        emit videoError(tr("ffmpeg was not found for webcam capture."));
        return false;
    }

    const CaptureCapabilities caps = probeCapabilities(ffmpegExe);
    VideoCaptureSpec spec;
    spec.deviceId = deviceId;
    spec.inputFormat = inputFormat;
    spec.supportsMjpeg = supportsMjpeg;
    spec.dummyLavfi = effectiveDummyMode() || inputFormat == QLatin1String("lavfi")
        || deviceId.startsWith(QLatin1String("lavfi:"));

    if (!spec.dummyLavfi && spec.deviceId.isEmpty()
        && (caps.platform == CapturePlatform::Windows || spec.inputFormat == QLatin1String("dshow"))) {
        const auto devs = enumerateVideoDevices(ffmpegExe, false);
        if (!devs.isEmpty()) {
            spec.deviceId = devs.constFirst().id;
        }
    }

    m_videoMjpegFallbackUsed = false;
    return startVideoInternal(spec, caps);
}

bool LiveMediaPublisher::startVideoInternal(const VideoCaptureSpec &spec, const CaptureCapabilities &caps)
{
    const QString ffmpegExe = resolveFfmpegPath();
    if (ffmpegExe.isEmpty()) {
        return false;
    }

    if (!m_publishEpoch.isValid()) {
        m_publishEpoch.start();
    }
    const qint64 elapsed = m_publishEpoch.elapsed();
    m_videoProcessOffsetMs = m_hasVideoTimestamp
        ? qMax(elapsed, m_lastVideoTimestampMs + 33)
        : elapsed;

    m_lastVideoSpec = spec;
    m_lastVideoCaps = caps;
    m_videoTagsThisRun = 0;
    m_videoTagReader.reset();
    m_videoStderrTail.clear();

    auto scoped = std::make_unique<ScopedFfmpegProcess>();
    QProcess &proc = scoped->process();
    QProcess *rawProc = &proc;

    connect(&proc, &QProcess::readyReadStandardOutput, this, [this, rawProc]() {
        if (!m_videoProcess || &m_videoProcess->process() != rawProc) {
            return;
        }
        const QByteArray data = rawProc->readAllStandardOutput();
        if (!data.isEmpty()) {
            m_videoTagReader.feed(data);
            if (m_videoTagReader.hasError()) {
                stopVideo();
                emit videoError(tr("Webcam FLV output stream is invalid."));
            }
        }
    });
    connect(&proc, &QProcess::readyReadStandardError, this, [this, rawProc]() {
        if (!m_videoProcess || &m_videoProcess->process() != rawProc) {
            return;
        }
        appendTail(m_videoStderrTail, rawProc->readAllStandardError());
    });
    connect(&proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, rawProc](int exitCode, QProcess::ExitStatus exitStatus) {
                if (!m_videoProcess || &m_videoProcess->process() != rawProc) {
                    return;
                }
                const QString errTail = QString::fromUtf8(m_videoStderrTail).trimmed();
                const bool shouldRetryWithoutMjpeg = !m_videoMjpegFallbackUsed
                    && m_lastVideoSpec.supportsMjpeg
                    && !m_lastVideoSpec.dummyLavfi
                    && m_lastVideoCaps.platform == CapturePlatform::Linux
                    && m_videoTagsThisRun == 0
                    && (exitStatus != QProcess::NormalExit || exitCode != 0);

                rawProc->disconnect(this);
                auto finishedProc = std::shared_ptr<ScopedFfmpegProcess>(std::move(m_videoProcess));
                QTimer::singleShot(0, this, [finishedProc]() {});

                if (shouldRetryWithoutMjpeg) {
                    m_videoMjpegFallbackUsed = true;
                    VideoCaptureSpec fallbackSpec = m_lastVideoSpec;
                    fallbackSpec.supportsMjpeg = false;
                    if (startVideoInternal(fallbackSpec, m_lastVideoCaps)) {
                        return;
                    }
                }

                emit stateChanged();
                if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                    emit videoError(errTail.isEmpty()
                                        ? tr("Webcam capture stopped (code %1)").arg(exitCode)
                                        : errTail);
                }
            });

    proc.start(ffmpegExe, buildVideoArgs(spec, caps));
    if (!proc.waitForStarted(2000)) {
        const QString errStr = proc.errorString();
        proc.disconnect(this);
        emit videoError(tr("Failed to start ffmpeg for webcam: %1").arg(errStr));
        return false;
    }

    m_videoProcess = std::move(scoped);
    emit stateChanged();
    return true;
}

void LiveMediaPublisher::stopVideo()
{
    if (m_videoProcess) {
        m_videoProcess->process().disconnect(this);
        m_videoProcess->terminateNow(800);
        m_videoProcess.reset();
        m_videoTagReader.reset();
        emit stateChanged();
    } else {
        m_videoTagReader.reset();
    }
}

void LiveMediaPublisher::stopAll(bool resetEpoch)
{
    stopAudio();
    stopVideo();
    if (resetEpoch) {
        m_publishEpoch.invalidate();
        m_audioProcessOffsetMs = 0;
        m_videoProcessOffsetMs = 0;
        m_lastAudioTimestampMs = 0;
        m_lastVideoTimestampMs = 0;
        m_hasAudioTimestamp = false;
        m_hasVideoTimestamp = false;
    }
}

} // namespace LibreConnect
