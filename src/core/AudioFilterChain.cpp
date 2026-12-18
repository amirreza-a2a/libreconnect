#include "AudioFilterChain.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

static void initAudioModelsResource()
{
    Q_INIT_RESOURCE(audio_models);
}

namespace LibreConnect {

namespace {

constexpr qint64 kBdModelSizeBytes = 299693;
constexpr char kBdModelSha256Hex[] =
    "ae3f7411e1e6a884f839a4a145c394408398f09854dbc1216ee02faafc98a17b";
constexpr char kBdResourcePath[] = ":/models/bd.rnnn";

QString escapeAvFilterPass(const QString &input, bool escapeSpaces)
{
    QString out;
    out.reserve(input.size() * 2);
    for (const QChar ch : input) {
        const char16_t u = ch.unicode();
        if (u == u'\\' || u == u'\'' || u == u':' || u == u',' || u == u';' || u == u'[' || u == u']'
            || (escapeSpaces && u == u' ')) {
            out.append(QLatin1Char('\\'));
        }
        out.append(ch);
    }
    return out;
}

bool bytesMatchExpectedModel(const QByteArray &data)
{
    if (data.size() != kBdModelSizeBytes) {
        return false;
    }
    const QByteArray digest = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
    return digest == QByteArray::fromRawData(kBdModelSha256Hex, sizeof(kBdModelSha256Hex) - 1);
}

} // namespace

VoiceEnhanceMode clampVoiceEnhanceMode(int raw)
{
    const int bounded = std::clamp(raw, static_cast<int>(VoiceEnhanceMode::Off), static_cast<int>(VoiceEnhanceMode::Studio));
    return static_cast<VoiceEnhanceMode>(bounded);
}

QString escapeAvFilterPath(const QString &nativePath)
{
    // FFmpeg's filtergraph parser unescapes twice (filtergraph -> filter option value),
    // so normalize to forward slashes across all hosts and escape specials across both passes.
    QString forward = QDir::fromNativeSeparators(nativePath.trimmed());
    forward.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return escapeAvFilterPass(escapeAvFilterPass(forward, false), true);
}

bool isValidRnnoiseModelFile(const QString &path)
{
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    const QFileInfo fi(trimmed);
    if (!fi.exists() || !fi.isFile() || fi.size() != kBdModelSizeBytes) {
        return false;
    }
    QFile f(trimmed);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    return bytesMatchExpectedModel(f.readAll());
}

QString ensureBundledRnnoiseModel(const QString &overrideTargetDir)
{
    QString targetDir = overrideTargetDir.trimmed();
    if (targetDir.isEmpty()) {
        const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (base.isEmpty()) {
            return {};
        }
        targetDir = QDir(base).filePath(QStringLiteral("models"));
    }

    QDir dir(targetDir);
    if (!dir.mkpath(QStringLiteral("."))) {
        return {};
    }

    const QString destPath = dir.filePath(QStringLiteral("bd.rnnn"));
    if (isValidRnnoiseModelFile(destPath)) {
        return destPath;
    }

    initAudioModelsResource();
    QFile res(QString::fromLatin1(kBdResourcePath));
    if (!res.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray payload = res.readAll();
    if (!bytesMatchExpectedModel(payload)) {
        return {};
    }

    QSaveFile out(destPath);
    if (!out.open(QIODevice::WriteOnly) || out.write(payload) != payload.size() || !out.commit()) {
        out.cancelWriting();
        return {};
    }
    return destPath;
}

AudioFilterResult buildVoiceFilterChain(const AudioFilterOptions &opts)
{
    AudioFilterResult result;
    if (opts.mode == VoiceEnhanceMode::Off) {
        return result;
    }

    QStringList filters;
    // Strip sub-100Hz laptop rumble and 50/60Hz mains hum before any denoiser/EQ stage
    filters << QStringLiteral("highpass=f=100");

    if (opts.mode == VoiceEnhanceMode::Clear) {
        filters << QStringLiteral("lowpass=f=7500");
    } else if (opts.mode == VoiceEnhanceMode::Studio) {
        if (!opts.skipDenoiserStage) {
            const QString trimmedSo = opts.deepFilterLadspaPath.trimmed();
            if (opts.allowLadspa && !trimmedSo.isEmpty() && QFileInfo::exists(trimmedSo)) {
                filters << QStringLiteral("aresample=48000")
                        << QStringLiteral("aformat=channel_layouts=mono")
                        << QStringLiteral("ladspa=f=%1:p=deep_filter_mono:c=c0=100")
                               .arg(escapeAvFilterPath(trimmedSo));
                result.activeBackend = StudioBackend::DeepFilterLadspa;
            } else if (opts.allowArnndn && isValidRnnoiseModelFile(opts.rnnModelPath)) {
                filters << QStringLiteral("aresample=48000")
                        << QStringLiteral("arnndn=m=%1:mix=0.82").arg(escapeAvFilterPath(opts.rnnModelPath));
                result.activeBackend = StudioBackend::NeuralArnndn;
            } else {
                filters << QStringLiteral("afftdn=nr=12:nf=-35:tn=1");
                result.activeBackend = StudioBackend::SpectralAfftdn;
            }
        }
        // Apply gentle upper roll-off after neural denoising so speech formants stay crisp
        filters << QStringLiteral("lowpass=f=10000");
    }

    // Shared vocal clarity EQ + capped RMS-targeted speech dynamics + lookahead ceiling
    const QString dynFilter = (result.activeBackend == StudioBackend::DeepFilterLadspa)
        ? QStringLiteral("dynaudnorm=f=100:g=5:m=2.5:r=0.5:p=0.92")
        : QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92");
    filters << QStringLiteral("equalizer=f=300:t=q:w=1.2:g=-3")
            << QStringLiteral("equalizer=f=3000:t=q:w=1.2:g=3.5")
            << QStringLiteral("acompressor=threshold=-20dB:ratio=3:attack=15:release=150")
            << dynFilter
            << QStringLiteral("alimiter=limit=0.95");

    if (opts.forExport) {
        filters << QStringLiteral("loudnorm=I=-16:TP=-1.5:LRA=11");
    }

    result.filterExpression = filters.join(QLatin1Char(','));
    return result;
}

bool isMpvAudioFilterRuntimeError(const QString &prefix, const QString &level, const QString &text)
{
    const QString lvl = level.trimmed().toLower();
    if (lvl != QLatin1String("error") && lvl != QLatin1String("fatal")) {
        return false;
    }
    const QString pfx = prefix.trimmed().toLower();
    const QString msg = text.trimmed().toLower();

    if (pfx == QLatin1String("lavfi") || pfx == QLatin1String("user_filter_wrapper")) {
        return msg.contains(QLatin1String("failed")) || msg.contains(QLatin1String("no such filter"));
    }
    if (pfx == QLatin1String("ffmpeg")) {
        return msg.contains(QLatin1String("arnndn"))
            || msg.contains(QLatin1String("ladspa"))
            || msg.contains(QLatin1String("avfiltergraph"));
    }
    if (pfx == QLatin1String("cplayer")) {
        return msg.contains(QLatin1String("audio filter initialized failed"));
    }
    return false;
}

bool probeFfmpegFilter(const QString &ffmpegExecutable, const QString &filterName)
{
    const QString exe = ffmpegExecutable.trimmed();
    const QString cleanFilter = filterName.trimmed().toLower();
    if (exe.isEmpty() || cleanFilter.isEmpty()) {
        return false;
    }

    static QMutex cacheMutex;
    static QHash<QString, QSet<QString>> filterCache;

    {
        QMutexLocker lock(&cacheMutex);
        const auto it = filterCache.constFind(exe);
        if (it != filterCache.cend()) {
            return it.value().contains(cleanFilter);
        }
    }

    QProcess proc;
    proc.start(exe, {QStringLiteral("-hide_banner"), QStringLiteral("-filters")});
    QSet<QString> parsedFilters;
    bool queriedOk = false;
    if (proc.waitForFinished(4000) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
        queriedOk = true;
        const QString output = QString::fromUtf8(proc.readAllStandardOutput());
        static const QRegularExpression lineRe(QStringLiteral(R"(^\s*[T.S]{1,3}[C.]?\s+([A-Za-z0-9_]+)\s+)"));
        for (const QString &line : output.split(QLatin1Char('\n'))) {
            const QRegularExpressionMatch m = lineRe.match(line);
            if (m.hasMatch()) {
                parsedFilters.insert(m.captured(1).toLower());
            }
        }
    }

    if (queriedOk) {
        QMutexLocker lock(&cacheMutex);
        filterCache.insert(exe, parsedFilters);
    }
    return parsedFilters.contains(cleanFilter);
}

} // namespace LibreConnect
