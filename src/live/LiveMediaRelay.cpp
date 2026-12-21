#include "LiveMediaRelay.h"
#include "LiveFrameDemuxer.h"
#include "LiveProtocolCodec.h"
#include "LiveRoomState.h"
#include "LiveSessionRecorder.h"

#include <QDateTime>
#include <QDebug>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace LibreConnect {

namespace {
constexpr int kMaxDebugUnknownBinaryLogs = 10;
} // namespace

LiveMediaRelay::~LiveMediaRelay()
{
    clear();
}

void LiveMediaRelay::stopMuxer(std::unique_ptr<LiveFlvMuxer> &muxer)
{
    if (!muxer) {
        return;
    }
    muxer->stop();
    muxer->disconnect();
    muxer.reset();
}

void LiveMediaRelay::stopStreamVideoMuxer(StreamEntry &st)
{
    stopMuxer(st.videoMuxer);
    st.hasVideoMedia = false;
    st.lastVideoPacketMs = 0;
    st.hasMedia = st.hasAudioMedia || (st.kind != QLatin1String("audio") && st.hasVideoMedia);
}

void LiveMediaRelay::clear()
{
    for (auto &pair : m_streamsByNsId) {
        stopMuxer(pair.second.muxer);
        stopMuxer(pair.second.videoMuxer);
    }
    m_streamsByNsId.clear();
    m_subscribedStreamNames.clear();
    m_videoChunkBuffers.clear();

    m_liveVideoUrl.clear();
    m_liveAudioUrls.clear();
    m_liveWebcamUrl.clear();
    m_liveWebcamStreams.clear();

    m_debugBinaryPerStream.clear();
    m_debugUnknownBinaryCount = 0;
    m_debugAudioBinaryCount = 0;
    m_debugReassembledVideoCount = 0;
}

const LiveMediaRelay::StreamEntry *LiveMediaRelay::findStream(const QString &nsId) const
{
    const auto it = m_streamsByNsId.find(nsId);
    return (it != m_streamsByNsId.end()) ? &it->second : nullptr;
}

LiveMediaRelay::SubscribeResult LiveMediaRelay::subscribeStream(const QString &streamName,
                                                                int &nextNsCounter,
                                                                const QString &speakerId,
                                                                const QString &speakerName)
{
    SubscribeResult res;
    if (streamName.isEmpty()) {
        return res;
    }

    if (m_subscribedStreamNames.contains(streamName)) {
        for (auto &pair : m_streamsByNsId) {
            if (pair.second.streamName == streamName) {
                res.nsId = pair.second.nsId;
                if (!speakerId.isEmpty() && pair.second.speakerId.isEmpty()) {
                    pair.second.speakerId = speakerId;
                    res.metadataUpdated = true;
                }
                if (!speakerName.isEmpty() && pair.second.speakerName.isEmpty()) {
                    pair.second.speakerName = speakerName;
                    res.metadataUpdated = true;
                }
                break;
            }
        }
        return res;
    }
    m_subscribedStreamNames.insert(streamName);

    const QString nsId = QStringLiteral("nsID_%1").arg(nextNsCounter++);
    StreamEntry entry;
    entry.nsId = nsId;
    entry.streamName = streamName;
    entry.speakerId = speakerId.trimmed();
    entry.speakerName = speakerName.trimmed();
    if (streamName.contains(QLatin1String("screenshare"), Qt::CaseInsensitive)) {
        entry.kind = QStringLiteral("screenshare");
    } else if (streamName.contains(QLatin1String("Voip"), Qt::CaseInsensitive)
               || streamName.contains(QLatin1String("audio"), Qt::CaseInsensitive)) {
        entry.kind = QStringLiteral("audio");
    } else {
        entry.kind = QStringLiteral("video");
    }

    const bool hasAudio = (entry.kind == QLatin1String("audio") || entry.kind == QLatin1String("video"));
    const bool hasVideo = (entry.kind == QLatin1String("screenshare") || entry.kind == QLatin1String("video"));
    auto muxer = std::make_unique<LiveFlvMuxer>(streamName, hasAudio, hasVideo, nullptr);
    if (muxer->start()) {
        entry.muxer = std::move(muxer);
    }

    m_streamsByNsId.emplace(nsId, std::move(entry));
    res.isNew = true;
    res.nsId = nsId;
    return res;
}

LiveMediaRelay::UnsubscribeResult LiveMediaRelay::unsubscribeStream(const QString &streamNameOrKey)
{
    UnsubscribeResult res;
    if (streamNameOrKey.isEmpty()) {
        return res;
    }

    auto targetIt = m_streamsByNsId.end();
    for (auto it = m_streamsByNsId.begin(); it != m_streamsByNsId.end(); ++it) {
        if (it->second.streamName == streamNameOrKey
            || it->second.streamName.endsWith(QLatin1Char('/') + streamNameOrKey)
            || it->first == streamNameOrKey) {
            targetIt = it;
            break;
        }
    }
    if (targetIt == m_streamsByNsId.end()) {
        return res;
    }

    res.removed = true;
    res.nsId = targetIt->first;
    res.removedKind = targetIt->second.kind;

    m_videoChunkBuffers.remove(res.nsId);
    m_subscribedStreamNames.remove(targetIt->second.streamName);
    stopMuxer(targetIt->second.muxer);
    stopMuxer(targetIt->second.videoMuxer);
    m_streamsByNsId.erase(targetIt);
    return res;
}

LiveMediaRelay::BinaryFrameResult LiveMediaRelay::handleBinaryFrame(const QByteArray &data,
                                                                    LiveSessionRecorder *recorder,
                                                                    bool recordingActive,
                                                                    bool debugLog)
{
    BinaryFrameResult res;
    const auto frame = LiveFrameDemuxer::demux(data);
    if (!frame.valid) {
        return res;
    }

    auto it = m_streamsByNsId.find(frame.nsId);
    if (it == m_streamsByNsId.end()) {
        return res;
    }

    res.matchedStream = true;
    StreamEntry &st = it->second;
    st.packets += 1;
    st.bytes += frame.payload.size();

    const bool isAudioStream = (st.kind == QLatin1String("audio"));
    const bool isVideoStream = (st.kind == QLatin1String("screenshare") || st.kind == QLatin1String("video"));
    const bool isAudioPacket = (frame.frameType == 0x08 || frame.frameType == 0x03)
        || (isAudioStream
            && frame.frameType != 0x09
            && frame.frameType != 0x04
            && frame.frameType != 0x12
            && LiveProtocolCodec::isValidFlvAudioPayload(frame.payload));
    const bool isVideoPacket = !isAudioPacket
        && (frame.frameType == 0x09 || frame.frameType == 0x04
            || (isVideoStream && frame.frameType != 0x12));

    if (debugLog && isAudioStream && isAudioPacket && m_debugAudioBinaryCount < 3) {
        ++m_debugAudioBinaryCount;
        qInfo().noquote() << QStringLiteral("[LiveDebug BinAudio #%1] nsId=%2 stream=%3 frameType=0x%4 ts=%5 payloadSize=%6 payloadHex=%7 rawHex=%8")
                                 .arg(m_debugAudioBinaryCount)
                                 .arg(frame.nsId, st.streamName)
                                 .arg(frame.frameType, 2, 16, QLatin1Char('0'))
                                 .arg(frame.timestampMs)
                                 .arg(frame.payload.size())
                                 .arg(QString::fromLatin1(frame.payload.left(24).toHex(' ')),
                                      QString::fromLatin1(data.left(32).toHex(' ')));
    } else if (debugLog && m_debugBinaryPerStream.value(frame.nsId) < 3) {
        const int idx = m_debugBinaryPerStream.value(frame.nsId) + 1;
        m_debugBinaryPerStream.insert(frame.nsId, idx);
        qInfo().noquote() << QStringLiteral("[LiveDebug Bin #%1 %2] stream=%3 kind=%4 frameType=0x%5 ts=%6 payloadSize=%7 payloadHex=%8 rawHex=%9")
                                 .arg(idx)
                                 .arg(frame.nsId, st.streamName, st.kind)
                                 .arg(frame.frameType, 2, 16, QLatin1Char('0'))
                                 .arg(frame.timestampMs)
                                 .arg(frame.payload.size())
                                 .arg(QString::fromLatin1(frame.payload.left(24).toHex(' ')),
                                      QString::fromLatin1(data.left(32).toHex(' ')));
    }

    // Route Audio Frames strictly by frameType (0x08 / 0x03) before stream heuristics
    if (isAudioPacket) {
        QByteArray audioPayload = frame.payload;
        // Handle unexpected 2-byte zero chunk prefix if present on small audio frames
        if (audioPayload.size() >= 4
            && static_cast<quint8>(audioPayload.at(0)) == 0x00
            && static_cast<quint8>(audioPayload.at(1)) == 0x00
            && LiveProtocolCodec::isValidFlvAudioPayload(audioPayload.mid(2))) {
            audioPayload = audioPayload.mid(2);
        }
        if (LiveProtocolCodec::isValidFlvAudioPayload(audioPayload)) {
            if (LiveProtocolCodec::isAacSeqHeader(audioPayload)) {
                st.audioInitPayload = audioPayload;
            }
            if (recorder && recordingActive) {
                recorder->pushAudioTag(frame.nsId, frame.timestampMs, audioPayload, st.audioInitPayload);
            }
            if (st.muxer) {
                st.muxer->pushMediaTag(0x08, frame.timestampMs, audioPayload);
                if (!st.hasAudioMedia || !st.hasMedia) {
                    st.hasAudioMedia = true;
                    st.hasMedia = true;
                    res.mediaUrlsChanged = true;
                }
            }
        }
    } else if (isVideoPacket) {
        // Video/Screenshare/Webcam frames with fragmentVideoPacket chunk reassembly
        QByteArray reassembled;
        QByteArray &chunkBuf = m_videoChunkBuffers[frame.nsId];

        if (frame.payload.size() >= 2) {
            const quint16 remainingChunks =
                (static_cast<quint16>(static_cast<quint8>(frame.payload.at(0))) << 8)
                | static_cast<quint16>(static_cast<quint8>(frame.payload.at(1)));

            if (chunkBuf.isEmpty()
                && remainingChunks > 1000
                && (LiveProtocolCodec::isValidFlvVideoPayload(frame.payload)
                    || frame.payload.left(16).contains(QByteArrayLiteral("F0V0V")))) {
                // Unfragmented FLV video tag (or unfragmented F0V0V) directly
                reassembled = frame.payload;
            } else if (remainingChunks <= 10000) {
                chunkBuf.append(frame.payload.constData() + 2, frame.payload.size() - 2);
                if (chunkBuf.size() > kMaxReassembledVideoBytes) {
                    chunkBuf.clear();
                } else if (remainingChunks == 0) {
                    reassembled = std::move(chunkBuf);
                    chunkBuf.clear();
                }
            } else {
                chunkBuf.clear();
            }
        }

        if (!reassembled.isEmpty()) {
            const bool isScreenshare = (st.kind == QLatin1String("screenshare"));
            if (LiveProtocolCodec::isValidFlvVideoPayload(reassembled)) {
                if (isVideoStream) {
                    if (isScreenshare) {
                        res.clearScreenshareNotice = true;
                    } else {
                        res.clearWebcamNotice = true;
                    }
                    if (isScreenshare) {
                        if (LiveProtocolCodec::isAvcSeqHeader(reassembled)) {
                            st.videoInitPayload = reassembled;
                        } else if (LiveProtocolCodec::isFlvVideoKeyframe(reassembled)) {
                            st.lastVideoKeyframePayload = reassembled;
                        }
                        if (recorder && recordingActive) {
                            recorder->pushVideoTag(frame.nsId,
                                                   frame.timestampMs,
                                                   reassembled,
                                                   st.videoInitPayload,
                                                   st.lastVideoKeyframePayload);
                        }
                    }
                    if (st.muxer) {
                        st.muxer->pushMediaTag(0x09, frame.timestampMs, reassembled);
                        st.lastVideoPacketMs = QDateTime::currentMSecsSinceEpoch();
                        if (!st.hasVideoMedia || !st.hasMedia) {
                            st.hasVideoMedia = true;
                            st.hasMedia = true;
                            res.mediaUrlsChanged = true;
                        }
                    }
                } else {
                    // Webcam video multiplexed onto a cameraVoip_* stream
                    res.clearWebcamNotice = true;
                    if (!st.videoMuxer) {
                        auto vm = std::make_unique<LiveFlvMuxer>(
                            st.streamName + QStringLiteral("#video"), false, true, nullptr);
                        if (vm->start()) {
                            st.videoMuxer = std::move(vm);
                        }
                    }
                    if (st.videoMuxer) {
                        st.videoMuxer->pushMediaTag(0x09, frame.timestampMs, reassembled);
                        st.lastVideoPacketMs = QDateTime::currentMSecsSinceEpoch();
                        if (!st.hasVideoMedia) {
                            st.hasVideoMedia = true;
                            st.hasMedia = true;
                            res.streamsChanged = true;
                            res.mediaUrlsChanged = true;
                        }
                    }
                }
            } else {
                if (debugLog && m_debugReassembledVideoCount < 3) {
                    ++m_debugReassembledVideoCount;
                    qInfo().noquote() << QStringLiteral("[LiveDebug ReassembledVideo #%1] nsId=%2 stream=%3 totalSize=%4 hex=%5")
                                             .arg(m_debugReassembledVideoCount)
                                             .arg(frame.nsId, st.streamName)
                                             .arg(reassembled.size())
                                             .arg(QString::fromLatin1(reassembled.left(32).toHex(' ')));
                }
                const bool isF0V0V = reassembled.left(16).contains(QByteArrayLiteral("F0V0V"));
                if (isScreenshare) {
                    res.codecNotice = isF0V0V
                        ? CodecNoticeKind::ScreenshareF0V0V
                        : CodecNoticeKind::ScreenshareUnsupported;
                } else {
                    res.codecNotice = isF0V0V
                        ? CodecNoticeKind::WebcamF0V0V
                        : CodecNoticeKind::WebcamUnsupported;
                }
            }
        }
    } else if (frame.frameType == 0x12) {
        if (st.muxer && !frame.payload.isEmpty()) {
            st.muxer->pushMediaTag(0x12, frame.timestampMs, frame.payload);
        }
    } else if (debugLog && m_debugUnknownBinaryCount < kMaxDebugUnknownBinaryLogs) {
        ++m_debugUnknownBinaryCount;
        qInfo().noquote() << QStringLiteral("[LiveDebug Binary #%1] nsId=%2 stream=%3 frameType=0x%4 size=%5 hex=%6")
                                 .arg(m_debugUnknownBinaryCount)
                                 .arg(frame.nsId, st.streamName)
                                 .arg(frame.frameType, 2, 16, QLatin1Char('0'))
                                 .arg(frame.payload.size())
                                 .arg(QString::fromLatin1(frame.payload.left(24).toHex(' ')));
    }

    return res;
}

bool LiveMediaRelay::stopVideoForStreamMatch(const std::function<bool(const StreamEntry &)> &predicate)
{
    if (!predicate) {
        return false;
    }
    bool stopped = false;
    for (auto &pair : m_streamsByNsId) {
        if (pair.second.videoMuxer && predicate(pair.second)) {
            stopStreamVideoMuxer(pair.second);
            m_videoChunkBuffers.remove(pair.first);
            stopped = true;
        }
    }
    return stopped;
}

bool LiveMediaRelay::checkStaleWebcamStreams(qint64 nowMs)
{
    const qint64 effectiveNow = (nowMs > 0) ? nowMs : QDateTime::currentMSecsSinceEpoch();
    bool changed = false;
    for (auto &pair : m_streamsByNsId) {
        StreamEntry &st = pair.second;
        if (st.videoMuxer && st.hasVideoMedia && st.lastVideoPacketMs > 0
            && (effectiveNow - st.lastVideoPacketMs) >= kWebcamInactivityMs) {
            stopStreamVideoMuxer(st);
            m_videoChunkBuffers.remove(pair.first);
            changed = true;
        }
    }
    return changed;
}

QString LiveMediaRelay::resolveSpeakerName(const StreamEntry &st, const LiveRoomState &state)
{
    if (!st.speakerName.isEmpty()) {
        return st.speakerName;
    }
    if (!st.speakerId.isEmpty()) {
        const QString n = state.attendeeNameById(st.speakerId);
        if (!n.isEmpty()) {
            return n;
        }
    }
    static const QRegularExpression voipIdRe(QStringLiteral(R"(cameraVoip_(\d+))"));
    const QRegularExpressionMatch m = voipIdRe.match(st.streamName);
    if (m.hasMatch()) {
        const QString n = state.attendeeNameById(m.captured(1));
        if (!n.isEmpty()) {
            return n;
        }
    }
    return {};
}

QString LiveMediaRelay::resolveSpeakerRole(const StreamEntry &st, const LiveRoomState &state)
{
    if (!st.speakerId.isEmpty() && state.hasAttendee(st.speakerId)) {
        return state.attendeeRoleById(st.speakerId);
    }
    static const QRegularExpression voipIdRe(QStringLiteral(R"(cameraVoip_(\d+))"));
    const QRegularExpressionMatch m = voipIdRe.match(st.streamName);
    if (m.hasMatch()) {
        const QString candidateId = m.captured(1);
        if (state.hasAttendee(candidateId)) {
            return state.attendeeRoleById(candidateId);
        }
    }
    return state.attendeeRoleByName(st.speakerName);
}

QVariantList LiveMediaRelay::rebuildStreamsVariant(const LiveRoomState &state) const
{
    QVariantList list;
    list.reserve(static_cast<qsizetype>(m_streamsByNsId.size()));
    for (const auto &pair : m_streamsByNsId) {
        const StreamEntry &st = pair.second;
        QVariantMap row;
        const QString effectiveKind = (st.kind == QLatin1String("audio") && st.hasVideoMedia)
            ? QStringLiteral("cameraVoip")
            : st.kind;
        row.insert(QStringLiteral("nsId"), st.nsId);
        row.insert(QStringLiteral("streamName"), st.streamName);
        row.insert(QStringLiteral("kind"), effectiveKind);
        row.insert(QStringLiteral("packets"), st.packets);
        row.insert(QStringLiteral("bytes"), st.bytes);
        row.insert(QStringLiteral("streamUrl"), st.muxer ? st.muxer->streamUrl() : QString());
        row.insert(QStringLiteral("videoUrl"), st.videoMuxer ? st.videoMuxer->streamUrl() : QString());
        row.insert(QStringLiteral("speakerName"), resolveSpeakerName(st, state));
        list.append(row);
    }
    return list;
}

LiveMediaRelay::MediaUrlsSnapshot LiveMediaRelay::rebuildMediaUrls(const LiveRoomState &state)
{
    struct WebcamCandidate {
        int roleRank = 2;
        QString nsId;
        QString streamName;
        QString speakerName;
        QString url;
    };

    QString nextVideoUrl;
    QStringList nextAudioUrls;
    QList<WebcamCandidate> webcamCandidates;

    for (const auto &pair : m_streamsByNsId) {
        const StreamEntry &st = pair.second;
        if (st.kind == QLatin1String("screenshare")) {
            if (st.hasMedia && st.muxer && st.muxer->isListening()) {
                const QString url = st.muxer->streamUrl();
                if (!url.isEmpty() && nextVideoUrl.isEmpty()) {
                    nextVideoUrl = url;
                }
            }
        } else if (st.kind == QLatin1String("video")) {
            if (st.hasMedia && st.muxer && st.muxer->isListening()) {
                const QString url = st.muxer->streamUrl();
                if (!url.isEmpty()) {
                    WebcamCandidate cand;
                    cand.roleRank = LiveProtocolCodec::roleSortRank(resolveSpeakerRole(st, state));
                    cand.nsId = st.nsId;
                    cand.streamName = st.streamName;
                    cand.speakerName = resolveSpeakerName(st, state);
                    cand.url = url;
                    webcamCandidates.append(cand);
                }
            }
        } else if (st.kind == QLatin1String("audio")) {
            if (st.hasAudioMedia && st.muxer && st.muxer->isListening()) {
                const QString url = st.muxer->streamUrl();
                if (!url.isEmpty()) {
                    nextAudioUrls.append(url);
                }
            }
            if (st.hasVideoMedia && st.videoMuxer && st.videoMuxer->isListening()) {
                const QString vurl = st.videoMuxer->streamUrl();
                if (!vurl.isEmpty()) {
                    WebcamCandidate cand;
                    cand.roleRank = LiveProtocolCodec::roleSortRank(resolveSpeakerRole(st, state));
                    cand.nsId = st.nsId;
                    cand.streamName = st.streamName;
                    cand.speakerName = resolveSpeakerName(st, state);
                    cand.url = vurl;
                    webcamCandidates.append(cand);
                }
            }
        }
    }

    std::stable_sort(webcamCandidates.begin(), webcamCandidates.end(),
                     [](const WebcamCandidate &a, const WebcamCandidate &b) {
                         if (a.roleRank != b.roleRank) {
                             return a.roleRank < b.roleRank;
                         }
                         return a.nsId < b.nsId;
                     });

    QVariantList nextWebcamStreams;
    nextWebcamStreams.reserve(webcamCandidates.size());
    for (const WebcamCandidate &cand : webcamCandidates) {
        QVariantMap item;
        item.insert(QStringLiteral("nsId"), cand.nsId);
        item.insert(QStringLiteral("streamName"), cand.streamName);
        item.insert(QStringLiteral("speakerName"), cand.speakerName);
        item.insert(QStringLiteral("url"), cand.url);
        nextWebcamStreams.append(item);
    }
    const QString nextWebcamUrl = webcamCandidates.isEmpty() ? QString() : webcamCandidates.constFirst().url;

    const bool changed = (nextVideoUrl != m_liveVideoUrl
                          || nextAudioUrls != m_liveAudioUrls
                          || nextWebcamUrl != m_liveWebcamUrl
                          || nextWebcamStreams != m_liveWebcamStreams);
    if (changed) {
        m_liveVideoUrl = nextVideoUrl;
        m_liveAudioUrls = nextAudioUrls;
        m_liveWebcamUrl = nextWebcamUrl;
        m_liveWebcamStreams = nextWebcamStreams;
    }

    return MediaUrlsSnapshot{changed, m_liveVideoUrl, m_liveAudioUrls, m_liveWebcamUrl, m_liveWebcamStreams};
}

} // namespace LibreConnect
