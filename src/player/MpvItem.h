#pragma once

#include <QElapsedTimer>
#include <QPointer>
#include <QQuickFramebufferObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>
#include <vector>

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include "AudioFilterChain.h"
#include "TimelineEngine.h"
#include "TimelineModels.h"

namespace LibreConnect {

enum class AvSyncAction {
    None,
    SpeedNudge,
    RestoreSpeed,
    HardSeek
};

struct AvSyncDecision {
    AvSyncAction action = AvSyncAction::None;
    double targetSpeed = 1.0;
};

AvSyncDecision evaluateAvSyncDrift(double driftSec,
                                   double baseSpeed,
                                   bool isVideo,
                                   bool isHeavyAudioFilter,
                                   bool currentlyNudged) noexcept;

} // namespace LibreConnect

class MpvRenderer;

class MpvItem : public QQuickFramebufferObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool videoActive READ videoActive NOTIFY videoActiveChanged)
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    Q_PROPERTY(double duration READ duration NOTIFY durationChanged)
    Q_PROPERTY(double speed READ speed WRITE setSpeed NOTIFY speedChanged)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    Q_PROPERTY(bool voiceBoost READ voiceBoost WRITE setVoiceBoost NOTIFY voiceBoostChanged)
    Q_PROPERTY(int voiceEnhanceMode READ voiceEnhanceMode WRITE setVoiceEnhanceMode NOTIFY voiceEnhanceModeChanged)
    Q_PROPERTY(int effectiveEnhanceBackend READ effectiveEnhanceBackend NOTIFY effectiveEnhanceBackendChanged)
    Q_PROPERTY(QString deepFilterLadspaPath READ deepFilterLadspaPath WRITE setDeepFilterLadspaPathProp NOTIFY deepFilterChanged)
    Q_PROPERTY(bool deepFilterEnabled READ deepFilterEnabled WRITE setDeepFilterEnabled NOTIFY deepFilterChanged)
    Q_PROPERTY(QString activeTracksText READ activeTracksText NOTIFY activeTracksTextChanged)
    Q_PROPERTY(bool liveMode READ liveMode WRITE setLiveMode NOTIFY liveModeChanged)
    Q_PROPERTY(bool videoOnlyFollower READ videoOnlyFollower WRITE setVideoOnlyFollower NOTIFY videoOnlyFollowerChanged)

public:
    struct MpvHandleDeleter {
        void operator()(mpv_handle *h) const noexcept
        {
            if (h) {
                mpv_terminate_destroy(h);
            }
        }
    };
    using UniqueMpvHandle = std::unique_ptr<mpv_handle, MpvHandleDeleter>;

    explicit MpvItem(QQuickItem *parent = nullptr);
    ~MpvItem() override;

    Renderer *createRenderer() const override;

    bool playing() const { return m_playing; }
    bool videoActive() const { return m_videoActive; }
    double position() const { return m_position; }
    double duration() const { return m_duration; }
    double speed() const { return m_speed; }
    double volume() const { return m_volume; }
    bool muted() const { return m_muted; }
    bool voiceBoost() const { return m_voiceEnhanceMode > 0; }
    int voiceEnhanceMode() const { return m_voiceEnhanceMode; }
    int effectiveEnhanceBackend() const { return m_effectiveEnhanceBackend; }
    QString deepFilterLadspaPath() const { return m_deepFilterLadspaPath; }
    bool deepFilterEnabled() const { return m_deepFilterLadspaEnabled; }
    QString activeTracksText() const { return m_activeTracksText; }
    bool liveMode() const { return m_liveMode; }
    void setLiveMode(bool live);
    bool videoOnlyFollower() const { return m_videoOnlyFollower; }
    void setVideoOnlyFollower(bool follower);

    Q_INVOKABLE void loadFromTimeline(TimelineEngine *engine);
    Q_INVOKABLE void loadWebcamFromTimeline(TimelineEngine *engine,
                                            double initialPositionSec = 0.0,
                                            bool initialPlaying = false,
                                            double initialSpeed = 1.0);
    Q_INVOKABLE void syncExternalClock(double positionSec, bool playing, double speed, bool forceSeek = false);
    Q_INVOKABLE void loadLiveVideo(const QString &url);
    Q_INVOKABLE void syncLiveAudioUrls(const QStringList &urls);
    Q_INVOKABLE void stopLive();
    Q_INVOKABLE void togglePlayPause();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void seek(double seconds);
    Q_INVOKABLE void setSpeed(double rate);
    Q_INVOKABLE void stepSpeed(double delta);
    Q_INVOKABLE void setVolume(double percent);
    Q_INVOKABLE void setMuted(bool muted);
    Q_INVOKABLE void toggleMute();
    Q_INVOKABLE void setVoiceBoost(bool enabled);
    Q_INVOKABLE void toggleVoiceBoost();
    Q_INVOKABLE void setVoiceEnhanceMode(int mode);
    Q_INVOKABLE void cycleVoiceEnhanceMode();
    Q_INVOKABLE void setDeepFilterLadspaPathProp(const QString &path);
    Q_INVOKABLE void setDeepFilterEnabled(bool enabled);
    Q_INVOKABLE void setDeepFilterLadspaPath(const QString &path, bool enabled);
    Q_INVOKABLE void stop();

    mpv_handle *mpvHandle() const { return m_videoMpv.get(); }

signals:
    void playingChanged();
    void videoActiveChanged();
    void positionChanged();
    void durationChanged();
    void speedChanged();
    void volumeChanged();
    void mutedChanged();
    void voiceBoostChanged();
    void voiceEnhanceModeChanged();
    void effectiveEnhanceBackendChanged();
    void deepFilterChanged();
    void activeTracksTextChanged();
    void liveModeChanged();
    void videoOnlyFollowerChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private slots:
    void onMasterTick();
    void onVideoMpvWakeup();
    void onRenderContextReady();
    void doUpdate();

private:
    struct AudioTrack {
        LibreConnect::MediaSegment seg;
        UniqueMpvHandle handle;
        bool isLive = false;
        bool loaded = false;
        bool paused = true;
        qint64 lastSeekMs = 0;
        qint64 filterPrimeUntilMs = 0;
        double appliedSpeed = 1.0;
        bool speedNudged = false;
        LibreConnect::VoiceEnhanceMode appliedEnhanceMode = LibreConnect::VoiceEnhanceMode::Off;
        int appliedEnhanceBackend = 0;
        bool filterApplied = false;
    };

    struct WakeupContext {
        WakeupContext(MpvItem *it, std::shared_ptr<std::atomic<bool>> al)
            : item(it)
            , alive(std::move(al))
        {
        }
        QPointer<MpvItem> item;
        std::shared_ptr<std::atomic<bool>> alive;
        std::atomic<bool> pending{false};
    };

    static void onMpvRenderUpdate(void *ctx);
    static void onMpvWakeup(void *ctx);
    void drainMpvEvents(mpv_handle *h, bool isAudioHandle = false);
    static void applyLiveOptions(mpv_handle *h);
    UniqueMpvHandle createHeadlessAudioMpv(bool live = false) const;
    void destroyAudioTracks();
    bool isTrackActiveAtPosition(const AudioTrack &track) const;
    void applyEnhanceFilterToTrack(AudioTrack &track);
    void clearHandleAudioFilter(AudioTrack &track);
    void syncAllTracks(bool forceSeek);
    void syncSingleHandle(mpv_handle *h,
                          double targetLocal,
                          bool forceSeek,
                          bool isVideo,
                          qint64 nowMs,
                          bool &pausedState,
                          qint64 &lastSeekMs,
                          qint64 &filterPrimeUntilMs,
                          double &appliedSpeed,
                          bool &speedNudged,
                          int appliedEnhanceBackend = 0,
                          const QString &debugTrackName = QString());
    void setHandlePause(mpv_handle *h, bool paused);
    void setHandleSpeed(mpv_handle *h, double rate);
    void setHandleVolume(mpv_handle *h, double percent);
    void setHandleMute(mpv_handle *h, bool muted);
    void setHandleVoiceEnhanceMode(mpv_handle *h,
                                   qint64 *filterPrimeUntilMs = nullptr,
                                   int *appliedEnhanceBackend = nullptr,
                                   bool *filterApplied = nullptr);
    void triggerRuntimeFallback(int failedBackend, const QString &reason);
    void applyEnhanceModeToAllAudioTracks(bool reloadTracks);
    void loadHandleAt(mpv_handle *h, const QString &path, double startSec, bool paused);
    void seekHandle(mpv_handle *h, double sec);

    // Declared before mpv handles so handles are always destroyed before temp dir & wakeup context
    std::shared_ptr<QTemporaryDir> m_tempDir;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_renderContextReady = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<WakeupContext> m_videoWakeupCtx;
    std::shared_ptr<mpv_handle> m_videoMpv;

    QTimer m_tickTimer;
    QElapsedTimer m_clock;
    QElapsedTimer m_monotonic;

    std::vector<AudioTrack> m_audioTracks;
    QVector<LibreConnect::MediaSegment> m_videoSegments;
    int m_activeVideoIndex = -1;
    bool m_videoPaused = true;
    bool m_videoFileLoaded = false;
    bool m_hasPendingVideoSeek = false;
    bool m_pendingVideoLoad = false;
    qint64 m_lastVideoSeekMs = 0;
    double m_videoAppliedSpeed = 1.0;
    bool m_videoSpeedNudged = false;

    bool m_playing = false;
    bool m_videoActive = false;
    double m_position = 0.0;
    double m_duration = 0.0;
    double m_speed = 1.0;
    double m_volume = 100.0;
    bool m_muted = false;
    int m_voiceEnhanceMode = 0;
    int m_effectiveEnhanceBackend = 0;
    QString m_rnnModelPath;
    QString m_deepFilterLadspaPath;
    bool m_deepFilterLadspaEnabled = false;
    bool m_arnndnRuntimeFailed = false;
    bool m_ladspaRuntimeFailed = false;
    qint64 m_lastFallbackMs = -10000;
    bool m_liveMode = false;
    bool m_videoOnlyFollower = false;
    bool m_liveVideoOptionsApplied = false;
    QString m_liveVideoUrl;
    QString m_activeTracksText;

    friend class MpvRenderer;
};
