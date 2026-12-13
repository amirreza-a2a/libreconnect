#include "TimelineEngine.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>
#include <QVariantMap>
#include <QXmlStreamReader>

#include <algorithm>
#include <memory>

namespace {

struct AsyncZipResult {
    bool ok = false;
    QString errorMessage;
    QString archiveName;
    QString archivePath;
    QString sourceZipDir;
    std::shared_ptr<QTemporaryDir> tempDir;
    QVector<LibreConnect::MediaSegment> audios;
    QVector<LibreConnect::MediaSegment> videos;
    QVector<LibreConnect::ChatEntry> chats;
    LibreConnect::ParsedWhiteboardData wbData;
    int pdfEvents = 0;
    int wbEvents = 0;
    double totalDuration = 1.0;
    double elapsedSec = 0.0;
};

} // namespace

TimelineEngine::TimelineEngine(QObject *parent)
    : QObject(parent)
{
}

void TimelineEngine::openZip(const QString &zipPathOrUrl)
{
    QString localPath = zipPathOrUrl.trimmed();
    if (localPath.startsWith(QStringLiteral("file://"))) {
        localPath = QUrl(localPath).toLocalFile();
    }

    QFileInfo info(localPath);
    if (!info.exists() || !info.isFile()) {
        m_errorMessage = tr("فایل زیپ پیدا نشد: %1").arg(localPath);
        emit errorMessageChanged();
        return;
    }

    const quint64 gen = ++m_loadGeneration;
    const QString archiveName = info.fileName();
    const QString archivePath = QDir::cleanPath(info.absoluteFilePath());
    const QString sourceZipDir = info.absolutePath();

    m_loading = true;
    m_loadingStage = tr("مرحله ۱ از ۴: در حال استخراج فایل زیپ (%1)...").arg(archiveName);
    m_errorMessage.clear();
    m_statusMessage = m_loadingStage;
    emit loadingChanged();
    emit errorMessageChanged();
    emit statusMessageChanged();

    auto updateStage = [this, gen](const QString &stageText) {
        QMetaObject::invokeMethod(
            this,
            [this, gen, stageText]() {
                if (m_loadGeneration != gen) return;
                m_loadingStage = stageText;
                m_statusMessage = stageText;
                emit loadingChanged();
                emit statusMessageChanged();
            },
            Qt::QueuedConnection);
    };

    QThread *worker = QThread::create([this, gen, localPath, archiveName, archivePath, sourceZipDir, updateStage]() {
        auto result = std::make_shared<AsyncZipResult>();
        result->archiveName = archiveName;
        result->archivePath = archivePath;
        result->sourceZipDir = sourceZipDir;

        QElapsedTimer timer;
        timer.start();

        result->tempDir = std::make_shared<QTemporaryDir>();
        if (!result->tempDir->isValid()) {
            result->errorMessage = tr("ساخت پوشهٔ موقت با خطا مواجه شد.");
        } else {
            QString extractErr;
            if (!extractZip(localPath, result->tempDir->path(), extractErr)) {
                result->errorMessage = extractErr;
            } else {
                updateStage(tr("مرحله ۲ از ۴: در حال بررسی ترک‌های صوتی و ویدیویی..."));

                QDir dir(result->tempDir->path());
                const QStringList flvFiles = dir.entryList({QStringLiteral("*.flv")}, QDir::Files, QDir::Name);
                const QStringList xmlFiles = dir.entryList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name);

                QDateTime globalT0;
                auto updateT0 = [&globalT0](const QDateTime &dt) {
                    if (dt.isValid() && (!globalT0.isValid() || dt < globalT0)) {
                        globalT0 = dt;
                    }
                };

                for (const QString &flv : flvFiles) {
                    const bool isCamAudio = flv.startsWith(QStringLiteral("cameraVoip"));
                    const bool isScreen = flv.startsWith(QStringLiteral("screenshare"));
                    if (!isCamAudio && !isScreen) {
                        continue;
                    }

                    const QString flvFull = dir.filePath(flv);
                    const QString xmlFull = dir.filePath(QFileInfo(flv).completeBaseName() + QStringLiteral(".xml"));

                    bool hasAudio = false;
                    bool hasVideo = false;
                    const double dur = probeDuration(flvFull, hasAudio, hasVideo);
                    if (dur <= 0.1) {
                        continue;
                    }

                    const QDateTime startDt = parseStartTimeFromXml(xmlFull);
                    updateT0(startDt);

                    LibreConnect::MediaSegment seg;
                    seg.filePath = flvFull;
                    seg.fileName = flv;
                    seg.startDateTime = startDt;
                    seg.durationSec = dur;

                    if (isScreen && hasVideo) {
                        seg.isVideo = true;
                        result->videos.push_back(seg);
                    } else if (isCamAudio && hasAudio) {
                        seg.isVideo = false;
                        result->audios.push_back(seg);
                    }
                }

                // Use only the active (largest) ftchat and ftcontent streams for globalT0
                const QStringList activeChatXmls = dir.entryList({QStringLiteral("ftchat*.xml")}, QDir::Files, QDir::Size);
                if (!activeChatXmls.isEmpty()) {
                    updateT0(parseStartTimeFromXml(dir.filePath(activeChatXmls.first())));
                }
                const QStringList activeContentXmls = dir.entryList({QStringLiteral("ftcontent*.xml")}, QDir::Files, QDir::Size);
                if (!activeContentXmls.isEmpty()) {
                    updateT0(parseStartTimeFromXml(dir.filePath(activeContentXmls.first())));
                }

                if (result->audios.isEmpty() && result->videos.isEmpty()) {
                    result->errorMessage = tr("هیچ فایل صوتی یا ویدیویی معتبری در این زیپ پیدا نشد.");
                } else {
                    auto assignWallClockOffsets = [&globalT0](QVector<LibreConnect::MediaSegment> &segs) {
                        std::sort(segs.begin(), segs.end(), [](const auto &a, const auto &b) {
                            return a.startDateTime < b.startDateTime;
                        });
                        double maxEnd = 0.0;
                        for (auto &seg : segs) {
                            if (globalT0.isValid() && seg.startDateTime.isValid()) {
                                seg.recordingOffsetSec = std::max(0.0, static_cast<double>(globalT0.msecsTo(seg.startDateTime)) / 1000.0);
                            } else {
                                seg.recordingOffsetSec = maxEnd;
                            }
                            maxEnd = std::max(maxEnd, seg.endSec());
                        }
                        return maxEnd;
                    };

                    const double maxAudioEnd = assignWallClockOffsets(result->audios);
                    const double maxVideoEnd = assignWallClockOffsets(result->videos);

                    updateStage(tr("مرحله ۳ از ۴: در حال پردازش چت‌های کلاس..."));
                    for (const QString &xml : xmlFiles) {
                        if (xml.startsWith(QStringLiteral("ftchat"))) {
                            result->chats.append(parseChatXml(dir.filePath(xml), globalT0));
                        }
                    }
                    std::sort(result->chats.begin(), result->chats.end(), [](const auto &a, const auto &b) {
                        return a.recordingTimeSec < b.recordingTimeSec;
                    });

                    double maxChatTime = 0.0;
                    if (!result->chats.isEmpty()) {
                        maxChatTime = result->chats.constLast().recordingTimeSec;
                    }

                    updateStage(tr("مرحله ۴ از ۴: در حال تحلیل وایت‌برد و صفحات PDF..."));
                    for (const QString &xml : xmlFiles) {
                        if (xml.startsWith(QStringLiteral("ftcontent"))) {
                            inspectContentXml(dir.filePath(xml), result->pdfEvents, result->wbEvents);
                        }
                    }
                    result->wbData = WhiteboardEngine::parseFromDirectory(result->tempDir->path(), globalT0);
                    result->totalDuration = std::max({maxAudioEnd, maxVideoEnd, maxChatTime, 1.0});
                    result->elapsedSec = static_cast<double>(timer.elapsed()) / 1000.0;
                    result->ok = true;
                }
            }
        }

        QMetaObject::invokeMethod(
            this,
            [this, gen, result]() {
                if (m_loadGeneration != gen) {
                    return;
                }

                if (!result->ok) {
                    m_loading = false;
                    m_loadingStage.clear();
                    m_errorMessage = result->errorMessage;
                    emit loadingChanged();
                    emit errorMessageChanged();
                    return;
                }

                m_tempDir = result->tempDir;
                m_pdfEvents = result->pdfEvents;
                m_whiteboardEvents = result->wbEvents;
                m_totalDuration = result->totalDuration;
                m_audioSegments = std::move(result->audios);
                m_videoSegments = std::move(result->videos);
                m_audioMarkers = buildMarkers(m_audioSegments, m_totalDuration);
                m_videoMarkers = buildMarkers(m_videoSegments, m_totalDuration);

                m_whiteboardEngine.applyParsedData(std::move(result->wbData), result->sourceZipDir);
                m_chatModel.setMessages(std::move(result->chats));
                m_archiveName = result->archiveName;
                m_archivePath = result->archivePath;
                m_loaded = true;
                m_loading = false;
                m_loadingStage.clear();

                m_statusMessage = tr("آماده در %1 ثانیه — %2 ترک صوتی هم‌زمان، %3 ترک ویدیو، %4 پیام چت")
                                      .arg(QString::number(result->elapsedSec, 'f', 2))
                                      .arg(m_audioSegments.size())
                                      .arg(m_videoSegments.size())
                                      .arg(m_chatModel.totalCount());

                emit loadingChanged();
                emit loadedChanged();
                emit statusMessageChanged();
                emit timelineReady();
            },
            Qt::QueuedConnection);
    });

    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

bool TimelineEngine::extractZip(const QString &zipPath, const QString &destDir, QString &errorOut)
{
    QProcess proc;
#ifdef Q_OS_WIN
    // Windows 10/11 ships with native bsdtar (tar.exe), which is much faster than PowerShell Expand-Archive
    proc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), zipPath, QStringLiteral("-C"), destDir});
    if (proc.waitForFinished(120000) && proc.exitCode() == 0) {
        return true;
    }
    QString escapedZip = zipPath;
    QString escapedDest = destDir;
    escapedZip.replace(QLatin1Char('\''), QStringLiteral("''"));
    escapedDest.replace(QLatin1Char('\''), QStringLiteral("''"));
    proc.start(QStringLiteral("powershell"),
               {QStringLiteral("-NoProfile"),
                QStringLiteral("-Command"),
                QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force")
                    .arg(escapedZip, escapedDest)});
#else
    proc.start(QStringLiteral("unzip"), {QStringLiteral("-oq"), zipPath, QStringLiteral("-d"), destDir});
#endif
    if (!proc.waitForFinished(120000) || proc.exitCode() != 0) {
        errorOut = tr("استخراج فایل زیپ ناموفق بود: %1").arg(QString::fromUtf8(proc.readAllStandardError()));
        return false;
    }
    return true;
}

QDateTime TimelineEngine::parseStartTimeFromXml(const QString &xmlPath)
{
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    const QString head = QString::fromUtf8(file.read(4096));
    static const QRegularExpression re(
        QStringLiteral(R"(([A-Z][a-z]{2}\s+[A-Z][a-z]{2}\s+\d{1,2}\s+\d{2}:\d{2}:\d{2}\s+\d{4}))"));
    const auto match = re.match(head);
    if (!match.hasMatch()) {
        return {};
    }
    const QLocale cLocale(QLocale::C);
    const QString raw = match.captured(1).simplified();
    QDateTime dt = cLocale.toDateTime(raw, QStringLiteral("ddd MMM d HH:mm:ss yyyy"));
    if (!dt.isValid()) {
        dt = cLocale.toDateTime(raw, QStringLiteral("ddd MMM dd HH:mm:ss yyyy"));
    }
    return dt;
}

double TimelineEngine::probeDuration(const QString &flvPath, bool &hasAudioOut, bool &hasVideoOut)
{
    hasAudioOut = false;
    hasVideoOut = false;

    QString ffprobeExe = QStringLiteral("ffprobe");
#ifdef Q_OS_WIN
    const QString bundledProbe = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("ffprobe.exe"));
    ffprobeExe = QFileInfo::exists(bundledProbe) ? bundledProbe : QStringLiteral("ffprobe.exe");
#endif
    QProcess proc;
    proc.start(ffprobeExe,
               {QStringLiteral("-v"),
                QStringLiteral("error"),
                QStringLiteral("-show_entries"),
                QStringLiteral("format=duration:stream=codec_type"),
                QStringLiteral("-of"),
                QStringLiteral("default=noprint_wrappers=1"),
                flvPath});
    if (!proc.waitForFinished(15000) || proc.exitCode() != 0) {
        return 0.0;
    }

    double duration = 0.0;
    const QString output = QString::fromUtf8(proc.readAllStandardOutput());
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        if (line.startsWith(QStringLiteral("codec_type=audio"))) {
            hasAudioOut = true;
        } else if (line.startsWith(QStringLiteral("codec_type=video"))) {
            hasVideoOut = true;
        } else if (line.startsWith(QStringLiteral("duration="))) {
            bool ok = false;
            const double val = line.mid(9).trimmed().toDouble(&ok);
            if (ok && val > 0.0) {
                duration = val;
            }
        }
    }
    return duration;
}

QVector<LibreConnect::ChatEntry> TimelineEngine::parseChatXml(const QString &xmlPath, const QDateTime &t0)
{
    QVector<LibreConnect::ChatEntry> entries;
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return entries;
    }

    const QDateTime chatStart = parseStartTimeFromXml(xmlPath);
    const double baseOffsetSec = (t0.isValid() && chatStart.isValid())
                                     ? static_cast<double>(t0.msecsTo(chatStart)) / 1000.0
                                     : 0.0;

    QXmlStreamReader xml(&file);
    double currentMsgSec = 0.0;
    bool isChatMessage = false;
    bool inChatObject = false;
    QString fromName;
    QString fromPid;
    QString text;
    QString color;

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            if (name == QLatin1String("Message")) {
                const auto timeAttr = xml.attributes().value(QLatin1String("time"));
                currentMsgSec = baseOffsetSec + (timeAttr.toDouble() / 1000.0);
                isChatMessage = false;
            } else if (name == QLatin1String("String")) {
                const QString val = xml.readElementText();
                if (val == QLatin1String("sendMessage6") || val == QLatin1String("setHistory6")) {
                    isChatMessage = true;
                }
            } else if (isChatMessage && name == QLatin1String("Object")) {
                inChatObject = true;
                fromName.clear();
                fromPid.clear();
                text.clear();
                color.clear();
            } else if (inChatObject) {
                if (name == QLatin1String("fromName")) {
                    fromName = xml.readElementText().trimmed();
                } else if (name == QLatin1String("fromPID")) {
                    fromPid = xml.readElementText().trimmed();
                } else if (name == QLatin1String("text")) {
                    text = xml.readElementText().trimmed();
                } else if (name == QLatin1String("color")) {
                    color = xml.readElementText().trimmed();
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (inChatObject && name == QLatin1String("Object")) {
                inChatObject = false;
                if (!text.isEmpty()) {
                    LibreConnect::ChatEntry entry;
                    entry.recordingTimeSec = std::max(0.0, currentMsgSec);
                    if (!fromName.isEmpty()) {
                        entry.sender = fromName;
                    } else if (fromPid.size() >= 4) {
                        entry.sender = tr("کاربر #%1").arg(fromPid.right(4));
                    } else {
                        entry.sender = tr("کاربر");
                    }
                    entry.text = text;
                    entry.color = color;
                    entries.push_back(std::move(entry));
                }
            } else if (name == QLatin1String("Message")) {
                isChatMessage = false;
                inChatObject = false;
            }
        }
    }
    return entries;
}

void TimelineEngine::inspectContentXml(const QString &xmlPath, int &pdfEventsOut, int &wbEventsOut)
{
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    QXmlStreamReader xml(&file);
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == QLatin1String("String")) {
            const QString val = xml.readElementText();
            if (val == QLatin1String("setPdfContentSo")) {
                ++pdfEventsOut;
            } else if (val.startsWith(QLatin1String("setWBSo")) || val.startsWith(QLatin1String("set_WB_So"))) {
                ++wbEventsOut;
            }
        }
    }
}

QVariantList TimelineEngine::buildMarkers(const QVector<LibreConnect::MediaSegment> &segments, double totalDuration)
{
    QVariantList list;
    if (totalDuration <= 0.0) {
        return list;
    }
    for (const auto &seg : segments) {
        QVariantMap item;
        item.insert(QStringLiteral("name"), seg.fileName);
        item.insert(QStringLiteral("startRatio"), std::clamp(seg.recordingOffsetSec / totalDuration, 0.0, 1.0));
        item.insert(QStringLiteral("widthRatio"), std::clamp(seg.durationSec / totalDuration, 0.004, 1.0));
        item.insert(QStringLiteral("startSec"), seg.recordingOffsetSec);
        item.insert(QStringLiteral("endSec"), seg.endSec());
        list.append(item);
    }
    return list;
}
