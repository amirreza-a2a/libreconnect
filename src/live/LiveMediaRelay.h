#pragma once

#include "LiveFlvMuxer.h"

#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <functional>
#include <map>
#include <memory>

namespace LibreConnect {

class LiveRoomState;
class LiveSessionRecorder;

class LiveMediaRelay
{
public:
    static constexpr qint64 kWebcamInactivityMs = 11000;
    static constexpr qsizetype kMaxReassembledVideoBytes = 4 * 1024 * 1024;

    enum class CodecNoticeKind
    {
        None,
        ScreenshareF0V0V,
        ScreenshareUnsupported,
        WebcamF0V0V,
        WebcamUnsupported
    };

    struct StreamEntry
    {
        QString nsId;
        QString streamName;
        QString kind; // "audio", "screenshare", "video"
        qint64 packets = 0;
        qint64 bytes = 0;
        bool hasMedia = false;
        bool hasAudioMedia = false;
        bool hasVideoMedia = false;
        qint64 lastVideoPacketMs = 0;
        QString speakerId;
        QString speakerName;
        std::unique_ptr<LiveFlvMuxer> muxer;
        std::unique_ptr<LiveFlvMuxer> videoMuxer;
        QByteArray audioInitPayload;
        QByteArray videoInitPayload;
        QByteArray lastVideoKeyframePayload;
    };

    struct SubscribeResult
    {
        bool isNew = false;
        bool metadataUpdated = false;
        QString nsId;
    };

    struct UnsubscribeResult
    {
        bool removed = false;
        QString nsId;
        QString removedKind;
    };

    struct BinaryFrameResult
    {
        bool matchedStream = false;
        bool streamsChanged = false;
        bool mediaUrlsChanged = false;
        bool clearScreenshareNotice = false;
        bool clearWebcamNotice = false;
        CodecNoticeKind codecNotice = CodecNoticeKind::None;
    };

    struct MediaUrlsSnapshot
    {
        bool changed = false;
        QString videoUrl;
        QStringList audioUrls;
        QString webcamUrl;
        QVariantList webcamStreams;
    };

    LiveMediaRelay() = default;
    ~LiveMediaRelay();

    LiveMediaRelay(const LiveMediaRelay &) = delete;
    LiveMediaRelay &operator=(const LiveMediaRelay &) = delete;

    void clear();

    SubscribeResult subscribeStream(const QString &streamName,
                                    int &nextNsCounter,
                                    const QString &speakerId = QString(),
                                    const QString &speakerName = QString());
    UnsubscribeResult unsubscribeStream(const QString &streamNameOrKey);

    BinaryFrameResult handleBinaryFrame(const QByteArray &data,
                                        LiveSessionRecorder *recorder,
                                        bool recordingActive,
                                        bool debugLog = false);

    bool stopVideoForStreamMatch(const std::function<bool(const StreamEntry &)> &predicate);
    bool checkStaleWebcamStreams(qint64 nowMs = 0);

    static QString resolveSpeakerName(const StreamEntry &st, const LiveRoomState &state);
    static QString resolveSpeakerRole(const StreamEntry &st, const LiveRoomState &state);

    QVariantList rebuildStreamsVariant(const LiveRoomState &state) const;
    MediaUrlsSnapshot rebuildMediaUrls(const LiveRoomState &state);

    QString liveVideoUrl() const { return m_liveVideoUrl; }
    QStringList liveAudioUrls() const { return m_liveAudioUrls; }
    QString liveWebcamUrl() const { return m_liveWebcamUrl; }
    QVariantList liveWebcamStreams() const { return m_liveWebcamStreams; }
    bool hasStreams() const { return !m_streamsByNsId.empty(); }

    // Inspection helpers for unit tests
    int streamCount() const { return static_cast<int>(m_streamsByNsId.size()); }
    const StreamEntry *findStream(const QString &nsId) const;

private:
    static void stopMuxer(std::unique_ptr<LiveFlvMuxer> &muxer);
    static void stopStreamVideoMuxer(StreamEntry &st);

    std::map<QString, StreamEntry> m_streamsByNsId;
    QSet<QString> m_subscribedStreamNames;
    QHash<QString, QByteArray> m_videoChunkBuffers;

    QString m_liveVideoUrl;
    QStringList m_liveAudioUrls;
    QString m_liveWebcamUrl;
    QVariantList m_liveWebcamStreams;

    QHash<QString, int> m_debugBinaryPerStream;
    int m_debugUnknownBinaryCount = 0;
    int m_debugAudioBinaryCount = 0;
    int m_debugReassembledVideoCount = 0;
};

} // namespace LibreConnect
