#include "LiveSessionRecorder.h"
#include "FormatUtils.h"
#include "LiveFlvMuxer.h"

#include <QCoreApplication>
#include <QDate>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QThread>
#include <QTime>
#include <QXmlStreamWriter>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace LibreConnect {

namespace {

constexpr int kFlushEveryNTags = 32;
constexpr int kFlushTimerIntervalMs = 2000;
constexpr qsizetype kZipChunkSize = 64 * 1024;

constexpr std::array<quint32, 256> makeCrc32Table()
{
    std::array<quint32, 256> table{};
    for (quint32 i = 0; i < 256; ++i) {
        quint32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) ? ((c >> 1) ^ 0xEDB88320U) : (c >> 1);
        }
        table[i] = c;
    }
    return table;
}

constexpr auto kCrc32Table = makeCrc32Table();

quint32 updateCrc32(quint32 crc, const char *data, qsizetype len)
{
    quint32 c = crc ^ 0xFFFFFFFFU;
    for (qsizetype i = 0; i < len; ++i) {
        const auto b = static_cast<quint8>(data[i]);
        c = kCrc32Table[(c ^ b) & 0xFFU] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFU;
}

void appendLE16(QByteArray &out, quint16 v)
{
    out.append(static_cast<char>(v & 0xFFU));
    out.append(static_cast<char>((v >> 8) & 0xFFU));
}

void appendLE32(QByteArray &out, quint32 v)
{
    out.append(static_cast<char>(v & 0xFFU));
    out.append(static_cast<char>((v >> 8) & 0xFFU));
    out.append(static_cast<char>((v >> 16) & 0xFFU));
    out.append(static_cast<char>((v >> 24) & 0xFFU));
}

void encodeDosDateTime(const QDateTime &dt, quint16 &dosTimeOut, quint16 &dosDateOut)
{
    const QDateTime local = dt.isValid() ? dt.toLocalTime() : QDateTime::currentDateTime();
    const QDate d = local.date();
    const QTime t = local.time();
    const int year = std::clamp(d.year(), 1980, 2107);
    dosTimeOut = static_cast<quint16>(
        ((t.hour() & 0x1F) << 11) | ((t.minute() & 0x3F) << 5) | ((t.second() / 2) & 0x1F));
    dosDateOut = static_cast<quint16>(
        (((year - 1980) & 0x7F) << 9) | ((d.month() & 0x0F) << 5) | (d.day() & 0x1F));
}

bool isAacSequenceHeader(const QByteArray &payload)
{
    return payload.size() >= 2
        && (static_cast<quint8>(payload.at(0)) & 0xF0U) == 0xA0U
        && static_cast<quint8>(payload.at(1)) == 0x00U;
}

bool isAvcSequenceHeader(const QByteArray &payload)
{
    return payload.size() >= 2
        && (static_cast<quint8>(payload.at(0)) & 0x0FU) == 0x07U
        && static_cast<quint8>(payload.at(1)) == 0x00U;
}

bool isVideoKeyframe(const QByteArray &payload)
{
    return !payload.isEmpty()
        && (static_cast<quint8>(payload.at(0)) & 0xF0U) == 0x10U
        && !isAvcSequenceHeader(payload);
}

QString sanitizeXmlText(const QString &input)
{
    QString out;
    out.reserve(input.size());
    for (const QChar ch : input) {
        const ushort u = ch.unicode();
        if (u == 0x09 || u == 0x0A || u == 0x0D
            || (u >= 0x20 && u != 0xFFFE && u != 0xFFFF)) {
            out.append(ch);
        }
    }
    return out;
}

struct ZipCdEntry {
    QByteArray nameUtf8;
    quint32 crc32 = 0;
    quint32 size32 = 0;
    quint32 localOffset32 = 0;
    quint16 dosTime = 0;
    quint16 dosDate = 0;
};

} // namespace

LiveSessionRecorder::LiveSessionRecorder(QObject *parent)
    : QObject(parent)
{
    m_flushTimer.setInterval(kFlushTimerIntervalMs);
    connect(&m_flushTimer, &QTimer::timeout, this, &LiveSessionRecorder::flushOpenFiles);
}

LiveSessionRecorder::~LiveSessionRecorder()
{
    m_alive->store(false, std::memory_order_release);
    if (m_state == State::Active) {
        finalizeSyncOnShutdown();
    } else {
        waitAndDeleteFinalizeThread();
    }
    cleanupStagingDir();
}

void LiveSessionRecorder::waitAndDeleteFinalizeThread()
{
    if (m_finalizeThread) {
        m_finalizeThread->wait();
        delete m_finalizeThread;
        m_finalizeThread = nullptr;
    }
}

QString LiveSessionRecorder::formatAdobeXmlDate(const QDateTime &dt)
{
    const QDateTime local = dt.isValid() ? dt.toLocalTime() : QDateTime::currentDateTime();
    return QLocale::c().toString(local, QStringLiteral("ddd MMM d HH:mm:ss yyyy"));
}

bool LiveSessionRecorder::writeStreamMetadataXml(const QString &xmlPath, const QDateTime &startDt)
{
    QFile f(xmlPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }
    QXmlStreamWriter w(&f);
    w.setAutoFormatting(true);
    w.writeStartDocument();
    w.writeStartElement(QStringLiteral("root"));
    w.writeStartElement(QStringLiteral("Message"));
    w.writeAttribute(QStringLiteral("time"), QStringLiteral("0"));
    w.writeAttribute(QStringLiteral("type"), QStringLiteral("metadata"));
    w.writeTextElement(QStringLiteral("creationTime"), formatAdobeXmlDate(startDt));
    w.writeEndElement(); // Message
    w.writeEndElement(); // root
    w.writeEndDocument();
    f.flush();
    f.close();
    return !w.hasError();
}

bool LiveSessionRecorder::start(const QString &downloadsDir, const QString &roomName, QString *errorOut)
{
    if (m_state != State::Idle) {
        if (errorOut) {
            *errorOut = tr("A previous recording is still running or saving.");
        }
        return false;
    }

    const QString cleanDir = QDir::cleanPath(downloadsDir.trimmed());
    if (cleanDir.isEmpty()) {
        if (errorOut) {
            *errorOut = tr("Recording output folder is not set.");
        }
        return false;
    }
    if (!QDir().mkpath(cleanDir)) {
        if (errorOut) {
            *errorOut = tr("Failed to create output folder: %1").arg(cleanDir);
        }
        return false;
    }

    waitAndDeleteFinalizeThread();
    cleanupStagingDir();

    QTemporaryDir stagingTemplate(QDir(cleanDir).filePath(QStringLiteral(".lc_rec_XXXXXX")));
    stagingTemplate.setAutoRemove(false);
    if (!stagingTemplate.isValid()) {
        if (errorOut) {
            *errorOut = tr("Failed to create temporary recording folder in %1.").arg(cleanDir);
        }
        return false;
    }

    m_downloadsDir = cleanDir;
    m_roomName = roomName.trimmed();
    m_stagingDirPath = QDir::cleanPath(stagingTemplate.path());
    m_recordingStartDt = QDateTime::currentDateTime();
    m_elapsedTimer.restart();
    m_streams.clear();
    m_nextAudioIndex = 0;
    m_nextVideoIndex = 0;
    m_bytesWritten = 0;
    m_hasMediaPayload = false;
    m_chatMessageCount = 0;

    // Open incremental Adobe Connect-compatible chat XML
    const QString chatXmlPath = QDir(m_stagingDirPath).filePath(QStringLiteral("ftchat_live.xml"));
    m_chatFile.setFileName(chatXmlPath);
    if (m_chatFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        m_chatWriter = std::make_unique<QXmlStreamWriter>(&m_chatFile);
        m_chatWriter->setAutoFormatting(true);
        m_chatWriter->writeStartDocument();
        m_chatWriter->writeStartElement(QStringLiteral("root"));
        m_chatWriter->writeStartElement(QStringLiteral("Message"));
        m_chatWriter->writeAttribute(QStringLiteral("time"), QStringLiteral("0"));
        m_chatWriter->writeAttribute(QStringLiteral("type"), QStringLiteral("metadata"));
        m_chatWriter->writeTextElement(QStringLiteral("creationTime"), formatAdobeXmlDate(m_recordingStartDt));
        m_chatWriter->writeEndElement(); // Message
        m_chatFile.flush();
    } else {
        m_chatWriter.reset();
    }

    m_state = State::Active;
    m_flushTimer.start();
    return true;
}

void LiveSessionRecorder::pushAudioTag(const QString &streamKey,
                                       quint32 timestampMs,
                                       const QByteArray &payload,
                                       const QByteArray &initPayload)
{
    pushFlvTagInternal(streamKey, false, 0x08, timestampMs, payload, initPayload, QByteArray());
}

void LiveSessionRecorder::pushVideoTag(const QString &streamKey,
                                       quint32 timestampMs,
                                       const QByteArray &payload,
                                       const QByteArray &initPayload,
                                       const QByteArray &keyframePayload)
{
    pushFlvTagInternal(streamKey, true, 0x09, timestampMs, payload, initPayload, keyframePayload);
}

void LiveSessionRecorder::pushFlvTagInternal(const QString &streamKey,
                                             bool isVideo,
                                             std::uint8_t tagType,
                                             quint32 timestampMs,
                                             const QByteArray &payload,
                                             const QByteArray &initPayload,
                                             const QByteArray &keyframePayload)
{
    if (m_state != State::Active || streamKey.isEmpty() || payload.isEmpty()) {
        return;
    }

    const QString mapKey = streamKey + (isVideo ? QStringLiteral("#v") : QStringLiteral("#a"));
    auto it = m_streams.find(mapKey);
    if (it == m_streams.end()) {
        const int streamIdx = isVideo ? m_nextVideoIndex : m_nextAudioIndex;
        const QString baseName = isVideo
            ? QStringLiteral("screenshare_%1").arg(streamIdx)
            : QStringLiteral("cameraVoip_%1").arg(streamIdx);

        const QDir stageDir(m_stagingDirPath);
        const QString flvPath = stageDir.filePath(baseName + QStringLiteral(".flv"));
        const QString xmlPath = stageDir.filePath(baseName + QStringLiteral(".xml"));

        auto file = std::make_shared<QFile>(flvPath);
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return;
        }

        const QByteArray header = isVideo
            ? LiveFlvMuxer::flvHeader(false, true)
            : LiveFlvMuxer::flvHeader(true, false);
        if (file->write(header) != header.size()) {
            file->close();
            QFile::remove(flvPath);
            return;
        }

        if (isVideo) {
            ++m_nextVideoIndex;
        } else {
            ++m_nextAudioIndex;
        }

        const QDateTime nowDt = QDateTime::currentDateTime();
        writeStreamMetadataXml(xmlPath, nowDt);

        RecordedStream st;
        st.isVideo = isVideo;
        st.baseName = baseName;
        m_bytesWritten += header.size();

        // If joining a live stream mid-session, prepend cached sequence header (and keyframe for video)
        if (!initPayload.isEmpty()) {
            const bool alreadyInit = isVideo ? isAvcSequenceHeader(payload) : isAacSequenceHeader(payload);
            if (!alreadyInit) {
                const QByteArray initTag = LiveFlvMuxer::encodeFlvTag(tagType, 0, initPayload);
                if (!initTag.isEmpty() && file->write(initTag) == initTag.size()) {
                    m_bytesWritten += initTag.size();
                }
            }
        }
        if (isVideo && !keyframePayload.isEmpty()
            && !isAvcSequenceHeader(payload)
            && !isVideoKeyframe(payload)) {
            const QByteArray kfTag = LiveFlvMuxer::encodeFlvTag(tagType, 0, keyframePayload);
            if (!kfTag.isEmpty() && file->write(kfTag) == kfTag.size()) {
                m_bytesWritten += kfTag.size();
            }
        }

        st.flvFile = std::move(file);
        it = m_streams.insert(mapKey, std::move(st));
    }

    RecordedStream &st = it.value();
    if (!st.flvFile || !st.flvFile->isOpen()) {
        return;
    }

    if (!st.hasBaseTimestamp) {
        st.hasBaseTimestamp = true;
        st.baseTimestampMs = timestampMs;
        st.lastTimestampMs = 0;
    }

    quint32 relTs = (timestampMs >= st.baseTimestampMs) ? (timestampMs - st.baseTimestampMs) : st.lastTimestampMs;
    if (relTs < st.lastTimestampMs) {
        relTs = st.lastTimestampMs;
    }
    st.lastTimestampMs = relTs;

    const QByteArray tagBytes = LiveFlvMuxer::encodeFlvTag(tagType, relTs, payload);
    if (tagBytes.isEmpty()) {
        return;
    }

    const qint64 written = st.flvFile->write(tagBytes);
    if (written > 0) {
        m_bytesWritten += written;
        m_hasMediaPayload = true;
        ++st.tagsSinceFlush;
        if (st.tagsSinceFlush >= kFlushEveryNTags) {
            st.flvFile->flush();
            st.tagsSinceFlush = 0;
        }
    }
}

void LiveSessionRecorder::pushChatMessage(const QString &sender,
                                          const QString &text,
                                          const QString &fromPid,
                                          const QString &color,
                                          qint64 whenMs,
                                          bool hasWhen)
{
    if (m_state != State::Active || !m_chatWriter || !m_chatFile.isOpen()) {
        return;
    }
    const QString cleanText = sanitizeXmlText(text).trimmed();
    if (cleanText.isEmpty()) {
        return;
    }

    qint64 relMs = std::max<qint64>(0, m_elapsedTimer.elapsed());
    if (hasWhen && whenMs > 0) {
        const qint64 recStartEpochMs = m_recordingStartDt.toMSecsSinceEpoch();
        if (whenMs + 5000 < recStartEpochMs) {
            relMs = 0;
        }
    }

    const QString safeSender = sanitizeXmlText(sender).trimmed();
    const QString safePid = sanitizeXmlText(fromPid).trimmed();
    const QString safeColor = sanitizeXmlText(color).trimmed();

    m_chatWriter->writeStartElement(QStringLiteral("Message"));
    m_chatWriter->writeAttribute(QStringLiteral("time"), QString::number(relMs));
    m_chatWriter->writeTextElement(QStringLiteral("String"),
                                   (relMs == 0 && hasWhen) ? QStringLiteral("setHistory6") : QStringLiteral("sendMessage6"));
    m_chatWriter->writeStartElement(QStringLiteral("Object"));
    m_chatWriter->writeTextElement(QStringLiteral("fromName"), safeSender.isEmpty() ? tr("User") : safeSender);
    if (!safePid.isEmpty()) {
        m_chatWriter->writeTextElement(QStringLiteral("fromPID"), safePid);
    }
    m_chatWriter->writeTextElement(QStringLiteral("text"), cleanText);
    if (!safeColor.isEmpty()) {
        m_chatWriter->writeTextElement(QStringLiteral("color"), safeColor);
    }
    m_chatWriter->writeEndElement(); // Object
    m_chatWriter->writeEndElement(); // Message
    m_chatFile.flush();
    ++m_chatMessageCount;
}

void LiveSessionRecorder::closeStream(const QString &streamKey)
{
    if (streamKey.isEmpty()) {
        return;
    }
    const QStringList keys = {streamKey + QStringLiteral("#a"), streamKey + QStringLiteral("#v")};
    for (const QString &k : keys) {
        auto it = m_streams.find(k);
        if (it != m_streams.end()) {
            if (it->flvFile) {
                it->flvFile->flush();
                it->flvFile->close();
            }
            m_streams.erase(it);
        }
    }
}

void LiveSessionRecorder::setRoomName(const QString &roomName)
{
    const QString clean = roomName.trimmed();
    if (!clean.isEmpty()) {
        m_roomName = clean;
    }
}

void LiveSessionRecorder::flushOpenFiles()
{
    for (auto it = m_streams.begin(); it != m_streams.end(); ++it) {
        if (it->flvFile && it->flvFile->isOpen()) {
            it->flvFile->flush();
            it->tagsSinceFlush = 0;
        }
    }
    if (m_chatFile.isOpen()) {
        m_chatFile.flush();
    }
}

void LiveSessionRecorder::closeAllOpenFiles()
{
    m_flushTimer.stop();
    for (auto it = m_streams.begin(); it != m_streams.end(); ++it) {
        if (it->flvFile && it->flvFile->isOpen()) {
            it->flvFile->flush();
            it->flvFile->close();
        }
    }
    m_streams.clear();

    if (m_chatWriter) {
        m_chatWriter->writeEndElement(); // root
        m_chatWriter->writeEndDocument();
        m_chatWriter.reset();
    }
    if (m_chatFile.isOpen()) {
        m_chatFile.flush();
        m_chatFile.close();
    }
}

void LiveSessionRecorder::cleanupStagingDir()
{
    if (!m_stagingDirPath.isEmpty()) {
        QDir(m_stagingDirPath).removeRecursively();
        m_stagingDirPath.clear();
    }
}

QString LiveSessionRecorder::resolveCourseTargetDir(const QString &downloadsDir, const QString &roomName)
{
    const QString cleanBase = QDir::cleanPath(downloadsDir.trimmed());
    if (cleanBase.isEmpty()) {
        return cleanBase;
    }

    const QDir baseDir(cleanBase);
    if (!baseDir.exists()) {
        return cleanBase;
    }

    const QString safeRoom = FormatUtils::sanitizeFileComponent(roomName, QStringLiteral("LiveClass"));
    const QString normRoomSpaced = FormatUtils::normalizeForCourseMatch(safeRoom, true);
    const QString normRoomJoined = FormatUtils::normalizeForCourseMatch(safeRoom, false);
    if (normRoomSpaced.isEmpty() && normRoomJoined.isEmpty()) {
        return cleanBase;
    }

    auto matchesCleanPrefix = [](const QString &roomNorm, const QString &folderNorm) {
        if (folderNorm.isEmpty() || !roomNorm.startsWith(folderNorm)) {
            return false;
        }
        return (roomNorm.size() == folderNorm.size())
            || !roomNorm.at(folderNorm.size()).isLetterOrNumber();
    };

    QString bestSubdirPath;
    qsizetype bestNormLen = -1;

    const QFileInfoList subDirs = baseDir.entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
    for (const QFileInfo &sub : subDirs) {
        const QString folderName = sub.fileName();
        if (folderName.startsWith(QLatin1Char('.')) || sub.isHidden()) {
            continue;
        }
        const QString normFolderSpaced = FormatUtils::normalizeForCourseMatch(folderName, true);
        const QString normFolderJoined = FormatUtils::normalizeForCourseMatch(folderName, false);
        qsizetype matchedLen = -1;
        if (matchesCleanPrefix(normRoomSpaced, normFolderSpaced)) {
            matchedLen = std::max(matchedLen, normFolderSpaced.size());
        }
        if (matchesCleanPrefix(normRoomJoined, normFolderJoined)) {
            matchedLen = std::max(matchedLen, normFolderJoined.size());
        }
        if (matchedLen > bestNormLen) {
            bestNormLen = matchedLen;
            bestSubdirPath = QDir::cleanPath(sub.absoluteFilePath());
        }
    }

    return bestSubdirPath.isEmpty() ? cleanBase : bestSubdirPath;
}

QString LiveSessionRecorder::buildUniqueZipPath(const QString &downloadsDir,
                                                const QString &roomName,
                                                const QDateTime &startDt)
{
    const QString targetDir = resolveCourseTargetDir(downloadsDir, roomName);
    const QString safeRoom = FormatUtils::sanitizeFileComponent(roomName, QStringLiteral("LiveClass"));
    const QDateTime dt = startDt.isValid() ? startDt.toLocalTime() : QDateTime::currentDateTime();
    const QString stamp = dt.toString(QStringLiteral("yyyy-MM-dd_HH-mm"));
    const QString base = QStringLiteral("%1_%2").arg(safeRoom, stamp);

    const QDir dir(targetDir);
    QString candidate = dir.filePath(base + QStringLiteral(".zip"));
    int suffix = 2;
    while (QFileInfo::exists(candidate)) {
        candidate = dir.filePath(QStringLiteral("%1_%2.zip").arg(base).arg(suffix));
        ++suffix;
    }
    return QDir::cleanPath(candidate);
}

bool LiveSessionRecorder::writeStoredZipFromDirectory(const QString &stagingDir,
                                                      const QString &destZipPath,
                                                      QString *errorOut)
{
    const QDir dir(stagingDir);
    if (!dir.exists()) {
        if (errorOut) {
            *errorOut = tr("Temporary recording folder was not found.");
        }
        return false;
    }

    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
    if (entries.isEmpty()) {
        if (errorOut) {
            *errorOut = tr("There are no recorded files to save.");
        }
        return false;
    }
    if (entries.size() > std::numeric_limits<quint16>::max()) {
        if (errorOut) {
            *errorOut = tr("Too many recorded files for the ZIP format.");
        }
        return false;
    }

    QDir().mkpath(QFileInfo(destZipPath).absolutePath());
    QSaveFile outZip(destZipPath);
    if (!outZip.open(QIODevice::WriteOnly)) {
        if (errorOut) {
            *errorOut = tr("Unable to create ZIP file: %1").arg(outZip.errorString());
        }
        return false;
    }

    QList<ZipCdEntry> cdEntries;
    cdEntries.reserve(entries.size());
    quint64 currentOffset = 0;
    QByteArray chunkBuf(kZipChunkSize, Qt::Uninitialized);

    for (const QFileInfo &fi : entries) {
        const qint64 rawSize = fi.size();
        if (rawSize < 0 || static_cast<quint64>(rawSize) > std::numeric_limits<quint32>::max()) {
            outZip.cancelWriting();
            if (errorOut) {
                *errorOut = tr("File %1 exceeds the 4 GB standard ZIP limit.").arg(fi.fileName());
            }
            return false;
        }

        const QByteArray nameUtf8 = fi.fileName().toUtf8();
        if (nameUtf8.size() > std::numeric_limits<quint16>::max()) {
            outZip.cancelWriting();
            if (errorOut) {
                *errorOut = tr("File name is too long: %1").arg(fi.fileName());
            }
            return false;
        }

        QFile inFile(fi.absoluteFilePath());
        if (!inFile.open(QIODevice::ReadOnly)) {
            outZip.cancelWriting();
            if (errorOut) {
                *errorOut = tr("Failed to open temporary file for reading: %1").arg(fi.fileName());
            }
            return false;
        }

        // Pass 1: streaming IEEE CRC-32 calculation
        quint32 crc = 0;
        quint64 verifiedSize = 0;
        while (!inFile.atEnd()) {
            const qint64 n = inFile.read(chunkBuf.data(), chunkBuf.size());
            if (n < 0) {
                outZip.cancelWriting();
                if (errorOut) {
                    *errorOut = tr("Error reading file %1").arg(fi.fileName());
                }
                return false;
            }
            if (n > 0) {
                crc = updateCrc32(crc, chunkBuf.constData(), n);
                verifiedSize += static_cast<quint64>(n);
            }
        }
        if (verifiedSize > std::numeric_limits<quint32>::max()
            || !inFile.seek(0)) {
            outZip.cancelWriting();
            if (errorOut) {
                *errorOut = tr("Failed to reopen temporary file: %1").arg(fi.fileName());
            }
            return false;
        }

        const quint32 size32 = static_cast<quint32>(verifiedSize);
        const quint16 nameLen = static_cast<quint16>(nameUtf8.size());
        const quint64 localHeaderSize = 30ULL + nameLen;
        if (currentOffset > std::numeric_limits<quint32>::max()
            || currentOffset + localHeaderSize + size32 > std::numeric_limits<quint32>::max()) {
            outZip.cancelWriting();
            if (errorOut) {
                *errorOut = tr("Total archive size exceeds the 4 GB standard ZIP limit.");
            }
            return false;
        }

        quint16 dosTime = 0;
        quint16 dosDate = 0;
        encodeDosDateTime(fi.lastModified(), dosTime, dosDate);

        QByteArray localHdr;
        localHdr.reserve(30 + nameUtf8.size());
        appendLE32(localHdr, 0x04034B50U);
        appendLE16(localHdr, 20);      // Version needed to extract (2.0)
        appendLE16(localHdr, 0x0800U); // UTF-8 filename flag
        appendLE16(localHdr, 0);       // Compression method: STORE
        appendLE16(localHdr, dosTime);
        appendLE16(localHdr, dosDate);
        appendLE32(localHdr, crc);
        appendLE32(localHdr, size32);
        appendLE32(localHdr, size32);
        appendLE16(localHdr, nameLen);
        appendLE16(localHdr, 0);       // Extra field length
        localHdr.append(nameUtf8);

        if (outZip.write(localHdr) != localHdr.size()) {
            outZip.cancelWriting();
            if (errorOut) {
                *errorOut = tr("Error writing ZIP header: %1").arg(outZip.errorString());
            }
            return false;
        }

        // Pass 2: stream-copy payload
        while (!inFile.atEnd()) {
            const qint64 n = inFile.read(chunkBuf.data(), chunkBuf.size());
            if (n < 0) {
                outZip.cancelWriting();
                if (errorOut) {
                    *errorOut = tr("Error copying file %1").arg(fi.fileName());
                }
                return false;
            }
            if (n > 0 && outZip.write(chunkBuf.constData(), n) != n) {
                outZip.cancelWriting();
                if (errorOut) {
                    *errorOut = tr("Error writing ZIP file: %1").arg(outZip.errorString());
                }
                return false;
            }
        }

        ZipCdEntry cd;
        cd.nameUtf8 = nameUtf8;
        cd.crc32 = crc;
        cd.size32 = size32;
        cd.localOffset32 = static_cast<quint32>(currentOffset);
        cd.dosTime = dosTime;
        cd.dosDate = dosDate;
        cdEntries.append(std::move(cd));

        currentOffset += localHeaderSize + size32;
    }

    const quint64 cdOffset = currentOffset;
    if (cdOffset > std::numeric_limits<quint32>::max()) {
        outZip.cancelWriting();
        if (errorOut) {
            *errorOut = tr("Archive size exceeds the standard ZIP limit.");
        }
        return false;
    }

    QByteArray centralDir;
    for (const ZipCdEntry &cd : cdEntries) {
        const quint16 nameLen = static_cast<quint16>(cd.nameUtf8.size());
        appendLE32(centralDir, 0x02014B50U);
        appendLE16(centralDir, 20);      // Version made by
        appendLE16(centralDir, 20);      // Version needed
        appendLE16(centralDir, 0x0800U); // UTF-8 filename flag
        appendLE16(centralDir, 0);       // STORE
        appendLE16(centralDir, cd.dosTime);
        appendLE16(centralDir, cd.dosDate);
        appendLE32(centralDir, cd.crc32);
        appendLE32(centralDir, cd.size32);
        appendLE32(centralDir, cd.size32);
        appendLE16(centralDir, nameLen);
        appendLE16(centralDir, 0); // Extra length
        appendLE16(centralDir, 0); // Comment length
        appendLE16(centralDir, 0); // Disk number start
        appendLE16(centralDir, 0); // Internal file attributes
        appendLE32(centralDir, 0); // External file attributes
        appendLE32(centralDir, cd.localOffset32);
        centralDir.append(cd.nameUtf8);
    }

    const quint32 cdSize32 = static_cast<quint32>(centralDir.size());
    const quint16 totalEntries = static_cast<quint16>(cdEntries.size());

    QByteArray eocd;
    eocd.reserve(22);
    appendLE32(eocd, 0x06054B50U);
    appendLE16(eocd, 0); // Disk number
    appendLE16(eocd, 0); // Central dir start disk
    appendLE16(eocd, totalEntries);
    appendLE16(eocd, totalEntries);
    appendLE32(eocd, cdSize32);
    appendLE32(eocd, static_cast<quint32>(cdOffset));
    appendLE16(eocd, 0); // Comment length

    if (outZip.write(centralDir) != centralDir.size() || outZip.write(eocd) != eocd.size()) {
        outZip.cancelWriting();
        if (errorOut) {
            *errorOut = tr("Error writing ZIP central directory: %1").arg(outZip.errorString());
        }
        return false;
    }

    if (!outZip.commit()) {
        if (errorOut) {
            *errorOut = tr("Failed to finalize ZIP file: %1").arg(outZip.errorString());
        }
        return false;
    }
    return true;
}

void LiveSessionRecorder::stopAsync()
{
    if (m_state != State::Active) {
        return;
    }

    closeAllOpenFiles();

    if (!m_hasMediaPayload) {
        cleanupStagingDir();
        m_state = State::Idle;
        emit finishedEmpty();
        return;
    }

    m_state = State::Finalizing;
    const QString stagingPath = m_stagingDirPath;
    const QString destZipPath = buildUniqueZipPath(m_downloadsDir, m_roomName, m_recordingStartDt);
    m_stagingDirPath.clear();

    const QPointer<LiveSessionRecorder> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    waitAndDeleteFinalizeThread();
    m_finalizeThread = QThread::create([self, alive, stagingPath, destZipPath]() {
        QString errMsg;
        const bool ok = writeStoredZipFromDirectory(stagingPath, destZipPath, &errMsg);
        QDir(stagingPath).removeRecursively();

        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, ok, destZipPath, errMsg]() {
                    if (!alive->load(std::memory_order_acquire) || !self) {
                        return;
                    }
                    self->waitAndDeleteFinalizeThread();
                    self->m_state = State::Idle;
                    if (ok) {
                        emit self->finishedSaved(destZipPath);
                    } else {
                        emit self->finishedError(errMsg);
                    }
                },
                Qt::QueuedConnection);
        }
    });
    m_finalizeThread->start();
}

void LiveSessionRecorder::finalizeSyncOnShutdown()
{
    if (m_state == State::Finalizing) {
        waitAndDeleteFinalizeThread();
        m_state = State::Idle;
        return;
    }
    if (m_state != State::Active) {
        return;
    }

    closeAllOpenFiles();
    if (!m_hasMediaPayload) {
        cleanupStagingDir();
        m_state = State::Idle;
        return;
    }

    const QString destZipPath = buildUniqueZipPath(m_downloadsDir, m_roomName, m_recordingStartDt);
    QString errMsg;
    writeStoredZipFromDirectory(m_stagingDirPath, destZipPath, &errMsg);
    cleanupStagingDir();
    m_state = State::Idle;
}

} // namespace LibreConnect
