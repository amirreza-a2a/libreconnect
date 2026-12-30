#include "MpvItem.h"
#include "AudioFilterChain.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QMetaObject>
#include <QPointer>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr qint64 kSeekCooldownMs = 450;
constexpr qint64 kFallbackCooldownMs = 300;
constexpr qint64 kFilterPrimeGraceMs = 2500;

constexpr double kVideoHardSeekThresholdSec = 0.22;
constexpr double kAudioHardSeekThresholdSec = 0.22;
constexpr double kHeavyAudioHardSeekThresholdSec = 0.45;
constexpr double kVideoNudgeEnterSec = 0.045;
constexpr double kVideoNudgeExitSec = 0.020;
constexpr double kAudioNudgeEnterSec = 0.055;
constexpr double kAudioNudgeExitSec = 0.025;
constexpr double kSpeedEpsilon = 0.002;

bool isMpvLiveDebugEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
}

const char *studioBackendName(LibreConnect::StudioBackend backend) noexcept
{
    switch (backend) {
    case LibreConnect::StudioBackend::DeepFilterLadspa:
        return "DeepFilterLadspa";
    case LibreConnect::StudioBackend::NeuralArnndn:
        return "NeuralArnndn";
    case LibreConnect::StudioBackend::SpectralAfftdn:
        return "SpectralAfftdn";
    case LibreConnect::StudioBackend::None:
        return "None";
    }
    return "None";
}

struct RenderCallbackContext {
    QPointer<MpvItem> item;
    std::shared_ptr<std::atomic<bool>> alive;
};

void *getProcAddressMpv(void *ctx, const char *name)
{
    Q_UNUSED(ctx);
    QOpenGLContext *glctx = QOpenGLContext::currentContext();
    if (!glctx) {
        return nullptr;
    }
    return reinterpret_cast<void *>(glctx->getProcAddress(QByteArray(name)));
}

} // namespace

namespace LibreConnect {

AvSyncDecision evaluateAvSyncDrift(double driftSec,
                                   double baseSpeed,
                                   bool isVideo,
                                   bool isHeavyAudioFilter,
                                   bool currentlyNudged) noexcept
{
    const double safeBase = std::isfinite(baseSpeed) ? std::clamp(baseSpeed, 0.5, 4.0) : 1.0;
    if (!std::isfinite(driftSec)) {
        return {currentlyNudged ? AvSyncAction::RestoreSpeed : AvSyncAction::None, safeBase};
    }

    const double absDrift = std::abs(driftSec);
    const double hardSeekThreshold = isVideo
                                         ? kVideoHardSeekThresholdSec
                                         : (isHeavyAudioFilter ? kHeavyAudioHardSeekThresholdSec
                                                               : kAudioHardSeekThresholdSec);
    if (absDrift > hardSeekThreshold) {
        return {AvSyncAction::HardSeek, safeBase};
    }

    if (isHeavyAudioFilter) {
        return {currentlyNudged ? AvSyncAction::RestoreSpeed : AvSyncAction::None, safeBase};
    }

    const double enterThreshold = isVideo ? kVideoNudgeEnterSec : kAudioNudgeEnterSec;
    const double exitThreshold = isVideo ? kVideoNudgeExitSec : kAudioNudgeExitSec;
    if (absDrift > enterThreshold || (currentlyNudged && absDrift > exitThreshold)) {
        const double gain = isVideo ? 0.40 : 0.25;
        const double minFactor = isVideo ? 0.94 : 0.97;
        const double maxFactor = isVideo ? 1.06 : 1.03;
        const double factor = std::clamp(1.0 - (driftSec * gain), minFactor, maxFactor);
        return {AvSyncAction::SpeedNudge, safeBase * factor};
    }

    if (currentlyNudged) {
        return {AvSyncAction::RestoreSpeed, safeBase};
    }
    return {AvSyncAction::None, safeBase};
}

} // namespace LibreConnect

class MpvRenderer : public QQuickFramebufferObject::Renderer
{
    Q_DISABLE_COPY_MOVE(MpvRenderer)

public:
    MpvRenderer(MpvItem *item,
                std::shared_ptr<std::atomic<bool>> alive,
                std::shared_ptr<std::atomic<bool>> renderContextReady,
                std::shared_ptr<mpv_handle> videoMpv)
        : m_cbCtx{item, std::move(alive)}
        , m_renderContextReady(std::move(renderContextReady))
        , m_videoMpv(std::move(videoMpv))
    {
    }

    ~MpvRenderer() override
    {
        if (m_renderContextReady) {
            m_renderContextReady->store(false, std::memory_order_release);
        }
        if (m_mpvGl) {
            mpv_render_context_set_update_callback(m_mpvGl, nullptr, nullptr);
            mpv_render_context_free(m_mpvGl);
            m_mpvGl = nullptr;
        }
        m_videoMpv.reset();
    }

    QOpenGLFramebufferObject *createFramebufferObject(const QSize &size) override
    {
        if (!m_mpvGl && m_videoMpv && m_cbCtx.alive
            && m_cbCtx.alive->load(std::memory_order_acquire)) {
            mpv_opengl_init_params glInitParams{getProcAddressMpv, nullptr};
            mpv_render_param params[] = {
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInitParams},
                {MPV_RENDER_PARAM_INVALID, nullptr}
            };

            mpv_render_context *ctx = nullptr;
            if (mpv_render_context_create(&ctx, m_videoMpv.get(), params) >= 0) {
                m_mpvGl = ctx;
                if (m_renderContextReady) {
                    m_renderContextReady->store(true, std::memory_order_release);
                }
                mpv_render_context_set_update_callback(m_mpvGl, MpvItem::onMpvRenderUpdate, &m_cbCtx);
                if (QCoreApplication *app = QCoreApplication::instance()) {
                    QMetaObject::invokeMethod(
                        app,
                        [itemPtr = m_cbCtx.item, alive = m_cbCtx.alive]() {
                            if (alive->load(std::memory_order_acquire) && itemPtr) {
                                itemPtr->onRenderContextReady();
                            }
                        },
                        Qt::QueuedConnection);
                }
                MpvItem::onMpvRenderUpdate(&m_cbCtx);
            }
        }
        return QQuickFramebufferObject::Renderer::createFramebufferObject(size);
    }

    void render() override
    {
        if (!m_mpvGl) {
            return;
        }

        QOpenGLFramebufferObject *fbo = framebufferObject();
        mpv_opengl_fbo mpvFbo{
            static_cast<int>(fbo->handle()),
            fbo->width(),
            fbo->height(),
            0
        };
        int flipY = 0;

        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &mpvFbo},
            {MPV_RENDER_PARAM_FLIP_Y, &flipY},
            {MPV_RENDER_PARAM_INVALID, nullptr}
        };

        mpv_render_context_update(m_mpvGl);
        mpv_render_context_render(m_mpvGl, params);
    }

private:
    RenderCallbackContext m_cbCtx;
    std::shared_ptr<std::atomic<bool>> m_renderContextReady;
    std::shared_ptr<mpv_handle> m_videoMpv;
    mpv_render_context *m_mpvGl = nullptr;
};

MpvItem::MpvItem(QQuickItem *parent)
    : QQuickFramebufferObject(parent)
{
    m_monotonic.start();
    m_rnnModelPath = LibreConnect::ensureBundledRnnoiseModel();

    if (mpv_handle *raw = mpv_create()) {
        std::shared_ptr<mpv_handle> videoHandle(raw, MpvHandleDeleter{});
        mpv_set_option_string(videoHandle.get(), "terminal", "no");
        mpv_set_option_string(videoHandle.get(), "vo", "libmpv");
        mpv_set_option_string(videoHandle.get(), "aid", "no");
        mpv_set_option_string(videoHandle.get(), "hwdec", "auto-safe");
        mpv_set_option_string(videoHandle.get(), "keep-open", "yes");
        mpv_set_option_string(videoHandle.get(), "hr-seek", "yes");
        mpv_set_option_string(videoHandle.get(), "ytdl", "no");

        if (mpv_initialize(videoHandle.get()) >= 0) {
            if (isMpvLiveDebugEnabled()) {
                mpv_request_log_messages(videoHandle.get(), "warn");
            }
            m_videoWakeupCtx = std::make_shared<WakeupContext>(this, m_alive);
            mpv_set_wakeup_callback(videoHandle.get(), MpvItem::onMpvWakeup, m_videoWakeupCtx.get());
            m_videoMpv = std::move(videoHandle);
        }
    }

    m_tickTimer.setInterval(50);
    connect(&m_tickTimer, &QTimer::timeout, this, &MpvItem::onMasterTick);
}

MpvItem::~MpvItem()
{
    m_alive->store(false, std::memory_order_release);
    m_tickTimer.stop();
    destroyAudioTracks();
    if (m_videoMpv) {
        mpv_set_wakeup_callback(m_videoMpv.get(), nullptr, nullptr);
        const char *stopCmd[] = {"stop", nullptr};
        mpv_command(m_videoMpv.get(), stopCmd);
        m_videoMpv.reset();
    }
    m_tempDir.reset();
}

void MpvItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    if (change == ItemSceneChange && value.window) {
        value.window->setPersistentSceneGraph(true);
    }
    QQuickFramebufferObject::itemChange(change, value);
}

QQuickFramebufferObject::Renderer *MpvItem::createRenderer() const
{
    return new MpvRenderer(const_cast<MpvItem *>(this), m_alive, m_renderContextReady, m_videoMpv);
}

void MpvItem::drainMpvEvents(mpv_handle *h, bool isAudioHandle)
{
    if (!h) {
        return;
    }
    const bool debug = isMpvLiveDebugEnabled();
    int detectedFallbackBackend = 0;
    QString fallbackReason;

    while (true) {
        const mpv_event *ev = mpv_wait_event(h, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) {
            break;
        }
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE && ev->data) {
            const auto *msg = static_cast<const mpv_event_log_message *>(ev->data);
            const QString prefix = QString::fromUtf8(msg->prefix ? msg->prefix : "core");
            const QString level = QString::fromUtf8(msg->level ? msg->level : "info");
            const QString text = QString::fromUtf8(msg->text ? msg->text : "").trimmed();

            if (isAudioHandle && m_voiceEnhanceMode == static_cast<int>(LibreConnect::VoiceEnhanceMode::Studio)
                && LibreConnect::isMpvAudioFilterRuntimeError(prefix, level, text)) {
                const QString lower = text.toLower();
                if (lower.contains(QLatin1String("ladspa")) || lower.contains(QLatin1String("deep_filter"))) {
                    detectedFallbackBackend = static_cast<int>(LibreConnect::StudioBackend::DeepFilterLadspa);
                    fallbackReason = text;
                } else if (lower.contains(QLatin1String("arnndn"))) {
                    detectedFallbackBackend = static_cast<int>(LibreConnect::StudioBackend::NeuralArnndn);
                    fallbackReason = text;
                } else if (m_effectiveEnhanceBackend > static_cast<int>(LibreConnect::StudioBackend::SpectralAfftdn)) {
                    detectedFallbackBackend = m_effectiveEnhanceBackend;
                    fallbackReason = text;
                }
            }

            if (debug && !text.isEmpty()) {
                qInfo().noquote() << QStringLiteral("[LiveDebug Mpv %1/%2] %3").arg(prefix, level, text);
            }
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            if (!isAudioHandle && h == m_videoMpv.get()) {
                m_videoFileLoaded = true;
                if (!m_liveMode && m_activeVideoIndex >= 0 && m_activeVideoIndex < m_videoSegments.size()) {
                    if (m_hasPendingVideoSeek) {
                        const auto &seg = m_videoSegments.at(m_activeVideoIndex);
                        const double seekTarget = (std::max)(0.0, m_position - seg.recordingOffsetSec);
                        m_hasPendingVideoSeek = false;
                        seekHandle(h, seekTarget);
                        m_lastVideoSeekMs = m_monotonic.elapsed();
                    }
                    const bool wantPaused = !m_playing;
                    if (wantPaused != m_videoPaused) {
                        setHandlePause(h, wantPaused);
                        m_videoPaused = wantPaused;
                    }
                }
                doUpdate();
            }
            if (debug) {
                auto propStr = [h](const char *name) -> QString {
                    if (char *s = mpv_get_property_string(h, name)) {
                        const QString out = QString::fromUtf8(s);
                        mpv_free(s);
                        return out;
                    }
                    return QStringLiteral("-");
                };
                qInfo().noquote() << QStringLiteral("[LiveDebug Mpv] FILE_LOADED tracks=%1 audioCodec=%2 videoCodec=%3")
                                         .arg(propStr("track-list/count"),
                                              propStr("audio-codec"),
                                              propStr("video-codec"));
            }
        } else if (ev->event_id == MPV_EVENT_VIDEO_RECONFIG || ev->event_id == MPV_EVENT_PLAYBACK_RESTART) {
            if (!isAudioHandle && h == m_videoMpv.get()) {
                doUpdate();
            }
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            const auto *endf = ev->data ? static_cast<const mpv_event_end_file *>(ev->data) : nullptr;
            if (!isAudioHandle && h == m_videoMpv.get()) {
                m_videoFileLoaded = false;
                if (endf && endf->reason == MPV_END_FILE_REASON_ERROR
                    && endf->error == MPV_ERROR_VO_INIT_FAILED) {
                    m_activeVideoIndex = -1;
                    m_pendingVideoLoad = true;
                }
            }
            if (debug && endf) {
                qInfo().noquote() << QStringLiteral("[LiveDebug Mpv] END_FILE reason=%1 error=%2")
                                         .arg(static_cast<int>(endf->reason))
                                         .arg(endf->error);
            }
        }
    }

    if (detectedFallbackBackend != 0) {
        triggerRuntimeFallback(detectedFallbackBackend, fallbackReason);
    }
}

void MpvItem::applyLiveOptions(mpv_handle *h)
{
    if (!h) {
        return;
    }
    mpv_set_property_string(h, "cache", "no");
    mpv_set_property_string(h, "cache-pause", "no");
    mpv_set_property_string(h, "untimed", "yes");
    mpv_set_property_string(h, "demuxer-lavf-format", "flv");
    mpv_set_property_string(h, "demuxer-lavf-analyzeduration", "0.2");
    mpv_set_property_string(h, "demuxer-lavf-probesize", "32768");
    mpv_set_property_string(h, "demuxer-lavf-o", "fflags=+nobuffer");
    mpv_set_property_string(h, "vd-lavc-threads", "1");
    mpv_set_property_string(h, "video-latency-hacks", "yes");
    mpv_set_property_string(h, "interpolation", "no");
    mpv_set_property_string(h, "keep-open", "no");
    if (isMpvLiveDebugEnabled()) {
        mpv_request_log_messages(h, "info");
    }
}

MpvItem::UniqueMpvHandle MpvItem::createHeadlessAudioMpv(bool live) const
{
    UniqueMpvHandle h(mpv_create());
    if (!h) {
        return nullptr;
    }
    mpv_set_option_string(h.get(), "terminal", "no");
    mpv_set_option_string(h.get(), "vid", "no");
    mpv_set_option_string(h.get(), "vo", "null");
    mpv_set_option_string(h.get(), "ytdl", "no");
    mpv_set_option_string(h.get(), "audio-pitch-correction", "yes");
    mpv_set_option_string(h.get(), "volume-max", "200");
    if (live) {
        // Keep a tiny in-memory ring cache so mpv's internal refresh-seek on runtime `af` changes
        // never fails with "[cplayer/error] Cannot seek in this stream" on live HTTP FLV tracks.
        mpv_set_option_string(h.get(), "cache", "yes");
        mpv_set_option_string(h.get(), "cache-pause", "no");
        mpv_set_option_string(h.get(), "demuxer-max-bytes", "256KiB");
        mpv_set_option_string(h.get(), "demuxer-max-back-bytes", "256KiB");
        mpv_set_option_string(h.get(), "demuxer-readahead-secs", "0.2");
        mpv_set_option_string(h.get(), "untimed", "yes");
        mpv_set_option_string(h.get(), "audio-buffer", "0.15");
        mpv_set_option_string(h.get(), "demuxer-lavf-format", "flv");
        mpv_set_option_string(h.get(), "demuxer-lavf-analyzeduration", "0.2");
        mpv_set_option_string(h.get(), "demuxer-lavf-probesize", "32768");
        mpv_set_option_string(h.get(), "demuxer-lavf-o", "fflags=+nobuffer");
        mpv_set_option_string(h.get(), "keep-open", "no");
    } else {
        mpv_set_option_string(h.get(), "keep-open", "yes");
        mpv_set_option_string(h.get(), "hr-seek", "yes");
    }

    if (mpv_initialize(h.get()) < 0) {
        return nullptr;
    }
    mpv_request_log_messages(h.get(), (live && isMpvLiveDebugEnabled()) ? "info" : "error");
    return h;
}

void MpvItem::destroyAudioTracks()
{
    m_audioTracks.clear();
}

void MpvItem::setLiveMode(bool live)
{
    if (m_liveMode == live) {
        return;
    }
    m_liveMode = live;
    emit liveModeChanged();
}

void MpvItem::setVideoOnlyFollower(bool follower)
{
    if (m_videoOnlyFollower == follower) {
        return;
    }
    m_videoOnlyFollower = follower;
    if (m_videoOnlyFollower) {
        m_tickTimer.stop();
        destroyAudioTracks();
    }
    emit videoOnlyFollowerChanged();
}

void MpvItem::loadLiveVideo(const QString &url)
{
    setLiveMode(true);
    const QString cleanUrl = url.trimmed();
    if (cleanUrl == m_liveVideoUrl) {
        return;
    }
    m_liveVideoUrl = cleanUrl;

    if (!m_videoMpv) {
        return;
    }

    if (!m_liveVideoOptionsApplied) {
        applyLiveOptions(m_videoMpv.get());
        m_liveVideoOptionsApplied = true;
    }

    if (cleanUrl.isEmpty()) {
        const char *stopCmd[] = {"stop", nullptr};
        mpv_command(m_videoMpv.get(), stopCmd);
        if (m_videoActive) {
            m_videoActive = false;
            emit videoActiveChanged();
        }
        if (m_audioTracks.empty()) {
            m_tickTimer.stop();
            if (m_playing) {
                m_playing = false;
                emit playingChanged();
            }
        }
        return;
    }

    const bool renderReady = m_renderContextReady && m_renderContextReady->load(std::memory_order_acquire);
    if (renderReady) {
        m_pendingVideoLoad = false;
        mpv_set_property_string(m_videoMpv.get(), "start", "");
        int pauseFlag = 0;
        mpv_set_property(m_videoMpv.get(), "pause", MPV_FORMAT_FLAG, &pauseFlag);

        const QByteArray urlUtf8 = cleanUrl.toUtf8();
        const char *cmd[] = {"loadfile", urlUtf8.constData(), "replace", nullptr};
        mpv_command_async(m_videoMpv.get(), 0, cmd);
        if (isMpvLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Mpv] loadLiveVideo url=%1").arg(cleanUrl);
        }
    } else {
        m_pendingVideoLoad = true;
        doUpdate();
    }

    if (!m_videoActive) {
        m_videoActive = true;
        emit videoActiveChanged();
    }
    if (!m_playing) {
        m_playing = true;
        emit playingChanged();
    }
    if (!m_tickTimer.isActive()) {
        m_tickTimer.start();
    }
}

void MpvItem::syncLiveAudioUrls(const QStringList &urls)
{
    setLiveMode(true);

    // Remove audio tracks no longer present
    for (auto it = m_audioTracks.begin(); it != m_audioTracks.end(); ) {
        if (!urls.contains(it->seg.filePath)) {
            if (it->handle) {
                const char *stopCmd[] = {"stop", nullptr};
                mpv_command(it->handle.get(), stopCmd);
            }
            it = m_audioTracks.erase(it);
        } else {
            ++it;
        }
    }

    // Add newly active live audio tracks
    for (const QString &url : urls) {
        const QString cleanUrl = url.trimmed();
        if (cleanUrl.isEmpty()) {
            continue;
        }
        const bool alreadyActive = std::any_of(
            m_audioTracks.cbegin(),
            m_audioTracks.cend(),
            [&cleanUrl](const AudioTrack &t) { return t.seg.filePath == cleanUrl; });
        if (alreadyActive) {
            continue;
        }

        AudioTrack track;
        track.seg.filePath = cleanUrl;
        track.seg.fileName = cleanUrl;
        track.handle = createHeadlessAudioMpv(true);
        if (!track.handle) {
            continue;
        }
        setHandleVolume(track.handle.get(), m_volume);
        setHandleMute(track.handle.get(), m_muted);
        track.isLive = true;
        applyEnhanceFilterToTrack(track);

        int pauseFlag = 0;
        mpv_set_property(track.handle.get(), "pause", MPV_FORMAT_FLAG, &pauseFlag);
        const QByteArray urlUtf8 = cleanUrl.toUtf8();
        const char *cmd[] = {"loadfile", urlUtf8.constData(), "replace", nullptr};
        mpv_command_async(track.handle.get(), 0, cmd);
        if (isMpvLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Mpv] loadLiveAudio url=%1 vol=%2 muted=%3")
                                     .arg(cleanUrl)
                                     .arg(m_volume)
                                     .arg(m_muted);
        }

        track.loaded = true;
        track.paused = false;
        m_audioTracks.push_back(std::move(track));
    }

    if (!m_audioTracks.empty() || m_videoActive) {
        if (!m_playing) {
            m_playing = true;
            emit playingChanged();
        }
        if (!m_tickTimer.isActive()) {
            m_tickTimer.start();
        }
    } else {
        m_tickTimer.stop();
        if (m_playing) {
            m_playing = false;
            emit playingChanged();
        }
    }
}

void MpvItem::stopLive()
{
    m_tickTimer.stop();
    m_liveVideoUrl.clear();
    destroyAudioTracks();

    if (m_videoMpv) {
        const char *stopCmd[] = {"stop", nullptr};
        mpv_command(m_videoMpv.get(), stopCmd);
    }
    m_videoFileLoaded = false;
    m_hasPendingVideoSeek = false;
    m_pendingVideoLoad = false;
    if (m_videoActive) {
        m_videoActive = false;
        emit videoActiveChanged();
    }
    if (m_playing) {
        m_playing = false;
        emit playingChanged();
    }
}

void MpvItem::loadFromTimeline(TimelineEngine *engine)
{
    if (!engine) {
        return;
    }

    setVideoOnlyFollower(false);
    setLiveMode(false);
    m_liveVideoUrl.clear();
    m_tickTimer.stop();
    destroyAudioTracks();

    if (m_videoMpv) {
        const char *stopCmd[] = {"stop", nullptr};
        mpv_command(m_videoMpv.get(), stopCmd);
        if (m_liveVideoOptionsApplied) {
            mpv_set_property_string(m_videoMpv.get(), "cache", "auto");
            mpv_set_property_string(m_videoMpv.get(), "untimed", "no");
            mpv_set_property_string(m_videoMpv.get(), "demuxer-lavf-format", "");
            mpv_set_property_string(m_videoMpv.get(), "demuxer-lavf-o", "");
            mpv_set_property_string(m_videoMpv.get(), "keep-open", "yes");
            mpv_set_property_string(m_videoMpv.get(), "hr-seek", "yes");
            m_liveVideoOptionsApplied = false;
        }
    }
    m_tempDir = engine->tempDirHandle();
    m_activeVideoIndex = -1;
    m_videoPaused = true;
    m_videoFileLoaded = false;
    m_hasPendingVideoSeek = false;
    m_pendingVideoLoad = false;
    m_lastVideoSeekMs = 0;
    m_videoAppliedSpeed = m_speed;
    m_videoSpeedNudged = false;

    m_videoSegments = engine->videoSegments();
    const auto &audios = engine->audioSegments();
    m_audioTracks.reserve(static_cast<size_t>(audios.size()));
    for (const auto &seg : audios) {
        AudioTrack t;
        t.seg = seg;
        m_audioTracks.push_back(std::move(t));
    }

    m_duration = engine->totalDuration();
    m_position = 0.0;
    m_playing = true;
    m_clock.start();
    m_tickTimer.start();

    emit durationChanged();
    emit positionChanged();
    emit playingChanged();

    syncAllTracks(true);
}

void MpvItem::loadWebcamFromTimeline(TimelineEngine *engine,
                                     double initialPositionSec,
                                     bool initialPlaying,
                                     double initialSpeed)
{
    setVideoOnlyFollower(true);
    setLiveMode(false);
    m_liveVideoUrl.clear();
    m_tickTimer.stop();
    destroyAudioTracks();

    if (m_videoMpv) {
        const char *stopCmd[] = {"stop", nullptr};
        mpv_command(m_videoMpv.get(), stopCmd);
    }

    m_activeVideoIndex = -1;
    m_videoPaused = true;
    m_videoFileLoaded = false;
    m_hasPendingVideoSeek = false;
    m_pendingVideoLoad = false;
    m_lastVideoSeekMs = 0;
    const double clampedSpeed = std::isfinite(initialSpeed) ? std::clamp(initialSpeed, 0.5, 4.0) : 1.0;
    const bool speedChangedNow = (std::abs(clampedSpeed - m_speed) >= 0.01);
    m_speed = clampedSpeed;
    m_videoAppliedSpeed = m_speed;
    m_videoSpeedNudged = false;
    m_playing = false;
    m_position = 0.0;

    if (!engine || engine->webcamSegments().isEmpty()) {
        m_tempDir.reset();
        m_videoSegments.clear();
        m_duration = 0.0;
        if (m_videoActive) {
            m_videoActive = false;
            emit videoActiveChanged();
        }
        if (speedChangedNow) {
            emit speedChanged();
        }
        emit durationChanged();
        emit positionChanged();
        emit playingChanged();
        return;
    }

    m_tempDir = engine->tempDirHandle();
    m_videoSegments = engine->webcamSegments();
    m_duration = engine->totalDuration();
    m_position = std::isfinite(initialPositionSec)
                     ? std::clamp(initialPositionSec, 0.0, (std::max)(0.0, m_duration))
                     : 0.0;
    m_playing = initialPlaying;

    if (speedChangedNow) {
        emit speedChanged();
    }
    emit durationChanged();
    emit positionChanged();
    emit playingChanged();

    syncAllTracks(true);
}

void MpvItem::syncExternalClock(double positionSec, bool playing, double speed, bool forceSeek)
{
    if (!m_videoOnlyFollower || m_liveMode || m_videoSegments.isEmpty()) {
        return;
    }

    const double clampedPos = std::clamp(positionSec, 0.0, (std::max)(0.0, m_duration));
    const double clampedSpeed = std::clamp(speed, 0.5, 4.0);
    const bool jumped = std::abs(clampedPos - m_position) > 0.35;
    const bool playStateChanged = (playing != m_playing);
    const bool speedChangedNow = (std::abs(clampedSpeed - m_speed) >= 0.01);

    m_position = clampedPos;
    if (speedChangedNow) {
        m_speed = clampedSpeed;
        if (m_videoMpv) {
            setHandleSpeed(m_videoMpv.get(), m_speed);
        }
        m_videoAppliedSpeed = m_speed;
        m_videoSpeedNudged = false;
        emit speedChanged();
    }
    if (playStateChanged) {
        m_playing = playing;
        emit playingChanged();
    }

    syncAllTracks(forceSeek || jumped || (playStateChanged && m_playing));
}

void MpvItem::togglePlayPause()
{
    if (m_playing) {
        pause();
    } else {
        play();
    }
}

void MpvItem::play()
{
    if (m_liveMode || m_videoOnlyFollower || m_duration <= 0.0 || m_playing) {
        return;
    }
    if (m_position >= m_duration - 0.1) {
        m_position = 0.0;
        emit positionChanged();
    }
    m_playing = true;
    m_clock.start();
    m_tickTimer.start();
    emit playingChanged();
    syncAllTracks(true);
}

void MpvItem::pause()
{
    if (!m_playing) {
        return;
    }
    m_playing = false;
    m_tickTimer.stop();
    emit playingChanged();
    syncAllTracks(false);
}

void MpvItem::seek(double seconds)
{
    if (m_liveMode || m_videoOnlyFollower || m_duration <= 0.0) {
        return;
    }
    m_position = std::clamp(seconds, 0.0, m_duration);
    m_clock.restart();
    emit positionChanged();
    syncAllTracks(true);
}

void MpvItem::setSpeed(double rate)
{
    const double clamped = std::clamp(rate, 0.5, 4.0);
    if (std::abs(clamped - m_speed) < 0.01) {
        return;
    }
    m_speed = clamped;
    if (m_videoMpv) {
        setHandleSpeed(m_videoMpv.get(), m_speed);
    }
    m_videoAppliedSpeed = m_speed;
    m_videoSpeedNudged = false;
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            setHandleSpeed(track.handle.get(), m_speed);
        }
        track.appliedSpeed = m_speed;
        track.speedNudged = false;
    }
    emit speedChanged();
}

void MpvItem::stepSpeed(double delta)
{
    const double next = std::round((m_speed + delta) * 20.0) / 20.0;
    setSpeed(next);
}

void MpvItem::setVolume(double percent)
{
    const double clamped = std::clamp(percent, 0.0, 200.0);
    if (std::abs(clamped - m_volume) < 0.5) {
        return;
    }
    m_volume = clamped;
    if (m_muted && m_volume > 0.0) {
        setMuted(false);
    }
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            setHandleVolume(track.handle.get(), m_volume);
        }
    }
    emit volumeChanged();
}

void MpvItem::setMuted(bool muted)
{
    if (m_muted == muted) {
        return;
    }
    m_muted = muted;
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            setHandleMute(track.handle.get(), m_muted);
        }
    }
    emit mutedChanged();
}

void MpvItem::toggleMute()
{
    setMuted(!m_muted);
}

void MpvItem::setVoiceBoost(bool enabled)
{
    setVoiceEnhanceMode(enabled
                            ? static_cast<int>(LibreConnect::VoiceEnhanceMode::Clear)
                            : static_cast<int>(LibreConnect::VoiceEnhanceMode::Off));
}

void MpvItem::toggleVoiceBoost()
{
    cycleVoiceEnhanceMode();
}

void MpvItem::setVoiceEnhanceMode(int mode)
{
    const int clamped = static_cast<int>(LibreConnect::clampVoiceEnhanceMode(mode));
    if (m_voiceEnhanceMode == clamped) {
        return;
    }
    const bool wasBoost = (m_voiceEnhanceMode > 0);
    m_voiceEnhanceMode = clamped;
    const bool isBoost = (m_voiceEnhanceMode > 0);

    applyEnhanceModeToAllAudioTracks(false);

    emit voiceEnhanceModeChanged();
    if (wasBoost != isBoost) {
        emit voiceBoostChanged();
    }
}

void MpvItem::cycleVoiceEnhanceMode()
{
    setVoiceEnhanceMode((m_voiceEnhanceMode + 1) % 3);
}

void MpvItem::setDeepFilterLadspaPathProp(const QString &path)
{
    setDeepFilterLadspaPath(path, m_deepFilterLadspaEnabled);
}

void MpvItem::setDeepFilterEnabled(bool enabled)
{
    setDeepFilterLadspaPath(m_deepFilterLadspaPath, enabled);
}

void MpvItem::setDeepFilterLadspaPath(const QString &path, bool enabled)
{
    const QString clean = path.trimmed();
    if (m_deepFilterLadspaPath == clean && m_deepFilterLadspaEnabled == enabled) {
        return;
    }
    if (m_deepFilterLadspaPath != clean) {
        m_ladspaRuntimeFailed = false;
    }
    m_deepFilterLadspaPath = clean;
    m_deepFilterLadspaEnabled = enabled;
    emit deepFilterChanged();
    if (m_voiceEnhanceMode == static_cast<int>(LibreConnect::VoiceEnhanceMode::Studio)) {
        applyEnhanceModeToAllAudioTracks(false);
    }
}

void MpvItem::stop()
{
    if (m_liveMode) {
        stopLive();
        return;
    }
    const bool wasPlaying = m_playing;
    m_playing = false;
    m_tickTimer.stop();
    m_position = 0.0;
    if (m_videoOnlyFollower) {
        if (m_videoMpv) {
            const char *stopCmd[] = {"stop", nullptr};
            mpv_command(m_videoMpv.get(), stopCmd);
        }
        m_activeVideoIndex = -1;
        m_videoPaused = true;
        m_videoFileLoaded = false;
        m_hasPendingVideoSeek = false;
        m_pendingVideoLoad = false;
        if (m_videoActive) {
            m_videoActive = false;
            emit videoActiveChanged();
        }
        if (wasPlaying) {
            emit playingChanged();
        }
        emit positionChanged();
        return;
    }
    if (wasPlaying) {
        emit playingChanged();
    }
    emit positionChanged();
    syncAllTracks(true);
}

void MpvItem::onMasterTick()
{
    if (m_liveMode) {
        drainMpvEvents(m_videoMpv.get(), false);
        for (const auto &track : m_audioTracks) {
            drainMpvEvents(track.handle.get(), true);
        }
        return;
    }
    if (!m_playing || m_duration <= 0.0) {
        return;
    }

    const double dt = (static_cast<double>(m_clock.restart()) / 1000.0) * m_speed;
    m_position += dt;
    if (m_position >= m_duration) {
        m_position = m_duration;
        m_playing = false;
        m_tickTimer.stop();
        emit positionChanged();
        emit playingChanged();
        syncAllTracks(false);
        return;
    }

    emit positionChanged();
    syncAllTracks(false);
}

bool MpvItem::isTrackActiveAtPosition(const AudioTrack &track) const
{
    if (m_liveMode || track.isLive) {
        return true;
    }
    return (m_position >= track.seg.recordingOffsetSec) && (m_position < track.seg.endSec());
}

void MpvItem::applyEnhanceFilterToTrack(AudioTrack &track)
{
    if (!track.handle) {
        clearHandleAudioFilter(track);
        return;
    }
    const LibreConnect::VoiceEnhanceMode targetMode = LibreConnect::clampVoiceEnhanceMode(m_voiceEnhanceMode);
    setHandleVoiceEnhanceMode(track.handle.get(),
                              &track.filterPrimeUntilMs,
                              &track.appliedEnhanceBackend,
                              &track.filterApplied);
    track.appliedEnhanceMode = track.filterApplied ? targetMode : LibreConnect::VoiceEnhanceMode::Off;
}

void MpvItem::clearHandleAudioFilter(AudioTrack &track)
{
    if (track.handle && track.filterApplied) {
        mpv_set_property_string(track.handle.get(), "af", "");
    }
    track.filterApplied = false;
    track.appliedEnhanceMode = LibreConnect::VoiceEnhanceMode::Off;
    track.appliedEnhanceBackend = static_cast<int>(LibreConnect::StudioBackend::None);
    track.filterPrimeUntilMs = 0;
}

void MpvItem::syncSingleHandle(mpv_handle *h,
                               double targetLocal,
                               bool forceSeek,
                               bool isVideo,
                               qint64 nowMs,
                               bool &pausedState,
                               qint64 &lastSeekMs,
                               qint64 &filterPrimeUntilMs,
                               double &appliedSpeed,
                               bool &speedNudged,
                               int appliedEnhanceBackend,
                               const QString &debugTrackName)
{
    const bool hasHeavyFilter =
        (!isVideo
         && (appliedEnhanceBackend == static_cast<int>(LibreConnect::StudioBackend::DeepFilterLadspa)
             || appliedEnhanceBackend == static_cast<int>(LibreConnect::StudioBackend::NeuralArnndn)));
    const bool primingFilter = (filterPrimeUntilMs > 0 && nowMs < filterPrimeUntilMs);
    const bool cooldownElapsed = (nowMs - lastSeekMs) >= kSeekCooldownMs;

    auto restoreNominalSpeed = [&]() {
        if (speedNudged || std::abs(appliedSpeed - m_speed) >= kSpeedEpsilon) {
            setHandleSpeed(h, m_speed);
            appliedSpeed = m_speed;
            speedNudged = false;
        }
    };

    if (forceSeek) {
        seekHandle(h, targetLocal);
        restoreNominalSpeed();
        lastSeekMs = nowMs;
        if (hasHeavyFilter) {
            filterPrimeUntilMs = nowMs + kFilterPrimeGraceMs;
        }
    } else if (m_playing && !primingFilter) {
        double curPos = -1.0;
        const bool hasPos = (mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &curPos) >= 0);
        if (hasPos) {
            const double drift = curPos - targetLocal;
            const LibreConnect::AvSyncDecision decision = LibreConnect::evaluateAvSyncDrift(
                drift, m_speed, isVideo, hasHeavyFilter, speedNudged);

            if (decision.action == LibreConnect::AvSyncAction::HardSeek) {
                if (cooldownElapsed) {
                    if (!debugTrackName.isEmpty() && isMpvLiveDebugEnabled()) {
                        qInfo().noquote() << QStringLiteral("[AvSync] drift-seek track=%1 pos=%2 target=%3 drift=%4")
                                                 .arg(debugTrackName)
                                                 .arg(curPos, 0, 'f', 3)
                                                 .arg(targetLocal, 0, 'f', 3)
                                                 .arg(drift, 0, 'f', 3);
                    }
                    seekHandle(h, targetLocal);
                    restoreNominalSpeed();
                    lastSeekMs = nowMs;
                    if (hasHeavyFilter) {
                        filterPrimeUntilMs = nowMs + kFilterPrimeGraceMs;
                    }
                }
            } else if (decision.action == LibreConnect::AvSyncAction::SpeedNudge) {
                speedNudged = true;
                if (std::abs(decision.targetSpeed - appliedSpeed) >= kSpeedEpsilon) {
                    setHandleSpeed(h, decision.targetSpeed);
                    appliedSpeed = decision.targetSpeed;
                }
            } else if (decision.action == LibreConnect::AvSyncAction::RestoreSpeed) {
                restoreNominalSpeed();
            }
        }
    } else if (!m_playing && speedNudged) {
        restoreNominalSpeed();
    }

    const bool wantPaused = !m_playing;
    if (pausedState != wantPaused) {
        setHandlePause(h, wantPaused);
        pausedState = wantPaused;
    }
}

void MpvItem::syncAllTracks(bool forceSeek)
{
    if (m_liveMode) {
        return;
    }
    const qint64 nowMs = m_monotonic.elapsed();
    QStringList activeNames;
    const LibreConnect::VoiceEnhanceMode targetMode = LibreConnect::clampVoiceEnhanceMode(m_voiceEnhanceMode);

    drainMpvEvents(m_videoMpv.get(), false);

    // 1a. Park inactive audio tracks and clear heavy Studio filters BEFORE activating new tracks
    // so peak concurrent DeepFilterLadspa/RNNoise instances remain bounded to active tracks.
    for (auto &track : m_audioTracks) {
        drainMpvEvents(track.handle.get(), true);
        if (track.isLive) {
            continue;
        }
        if (!isTrackActiveAtPosition(track)) {
            if (track.handle && !track.paused) {
                setHandlePause(track.handle.get(), true);
                track.paused = true;
            }
            if (track.handle && track.speedNudged) {
                setHandleSpeed(track.handle.get(), m_speed);
                track.appliedSpeed = m_speed;
                track.speedNudged = false;
            }
            if (track.filterApplied) {
                clearHandleAudioFilter(track);
            }
        }
    }

    // 1b. Activate/sync in-range audio tracks and lazily attach filters only while active.
    for (qsizetype idx = 0; idx < static_cast<qsizetype>(m_audioTracks.size()); ++idx) {
        auto &track = m_audioTracks[static_cast<size_t>(idx)];
        if (track.isLive || !isTrackActiveAtPosition(track)) {
            continue;
        }

        activeNames.append(track.seg.fileName);
        const double targetLocal = std::max(0.0, m_position - track.seg.recordingOffsetSec);

        if (!track.handle) {
            track.handle = createHeadlessAudioMpv();
            if (!track.handle) {
                continue;
            }
            setHandleSpeed(track.handle.get(), m_speed);
            track.appliedSpeed = m_speed;
            track.speedNudged = false;
            setHandleVolume(track.handle.get(), m_volume);
            setHandleMute(track.handle.get(), m_muted);
            applyEnhanceFilterToTrack(track);
        } else {
            const bool wantFilter = (targetMode != LibreConnect::VoiceEnhanceMode::Off);
            if (wantFilter && (!track.filterApplied || track.appliedEnhanceMode != targetMode)) {
                applyEnhanceFilterToTrack(track);
            } else if (!wantFilter && track.filterApplied) {
                clearHandleAudioFilter(track);
            }
        }

        if (!track.loaded) {
            loadHandleAt(track.handle.get(), track.seg.filePath, targetLocal, !m_playing);
            track.loaded = true;
            track.paused = !m_playing;
            track.lastSeekMs = nowMs;
            if (track.appliedEnhanceBackend == static_cast<int>(LibreConnect::StudioBackend::DeepFilterLadspa)
                || track.appliedEnhanceBackend == static_cast<int>(LibreConnect::StudioBackend::NeuralArnndn)) {
                track.filterPrimeUntilMs = std::max(track.filterPrimeUntilMs, nowMs + kFilterPrimeGraceMs);
            }
        } else {
            const QString debugLabel = QStringLiteral("#%1:%2").arg(idx).arg(track.seg.fileName);
            syncSingleHandle(track.handle.get(),
                             targetLocal,
                             forceSeek,
                             /*isVideo=*/false,
                             nowMs,
                             track.paused,
                             track.lastSeekMs,
                             track.filterPrimeUntilMs,
                             track.appliedSpeed,
                             track.speedNudged,
                             track.appliedEnhanceBackend,
                             debugLabel);
        }
    }

    // 2. Video stage sync
    int targetVideoIdx = -1;
    for (qsizetype i = 0; i < m_videoSegments.size(); ++i) {
        const auto &v = m_videoSegments.at(i);
        if (m_position >= v.recordingOffsetSec && m_position < v.endSec()) {
            targetVideoIdx = static_cast<int>(i);
            break;
        }
    }

    if (targetVideoIdx >= 0 && m_videoMpv) {
        const auto &v = m_videoSegments.at(targetVideoIdx);
        activeNames.prepend(v.fileName);
        const double targetLocal = std::max(0.0, m_position - v.recordingOffsetSec);
        const bool renderReady = m_renderContextReady && m_renderContextReady->load(std::memory_order_acquire);

        if (!renderReady) {
            // Defer loadfile until MpvRenderer::createFramebufferObject() attaches mpv_render_context;
            // otherwise vo=libmpv fails fatally with "No render context set." (MPV_ERROR_VO_INIT_FAILED).
            m_activeVideoIndex = -1;
            m_videoFileLoaded = false;
            m_hasPendingVideoSeek = false;
            m_pendingVideoLoad = true;
            m_videoPaused = !m_playing;
            doUpdate();
        } else if (targetVideoIdx != m_activeVideoIndex) {
            setHandleSpeed(m_videoMpv.get(), m_speed);
            m_videoAppliedSpeed = m_speed;
            m_videoSpeedNudged = false;
            m_videoFileLoaded = false;
            m_hasPendingVideoSeek = false;
            m_pendingVideoLoad = false;
            loadHandleAt(m_videoMpv.get(), v.filePath, targetLocal, !m_playing);
            m_activeVideoIndex = targetVideoIdx;
            m_videoPaused = !m_playing;
            m_lastVideoSeekMs = nowMs;
        } else if (!m_videoFileLoaded) {
            // libmpv drops seek commands issued before MPV_EVENT_FILE_LOADED; defer until loaded.
            if (forceSeek) {
                m_hasPendingVideoSeek = true;
            }
            const bool wantPaused = !m_playing;
            if (wantPaused != m_videoPaused) {
                setHandlePause(m_videoMpv.get(), wantPaused);
                m_videoPaused = wantPaused;
            }
        } else {
            qint64 videoPrimeUntilMs = 0;
            syncSingleHandle(m_videoMpv.get(),
                             targetLocal,
                             forceSeek,
                             /*isVideo=*/true,
                             nowMs,
                             m_videoPaused,
                             m_lastVideoSeekMs,
                             videoPrimeUntilMs,
                             m_videoAppliedSpeed,
                             m_videoSpeedNudged,
                             0,
                             v.fileName);
        }

        if (!m_videoActive) {
            m_videoActive = true;
            emit videoActiveChanged();
        }
    } else {
        if (m_videoMpv && !m_videoPaused) {
            setHandlePause(m_videoMpv.get(), true);
            m_videoPaused = true;
        }
        if (m_videoActive) {
            m_videoActive = false;
            emit videoActiveChanged();
        }
    }

    const QString summary = activeNames.isEmpty()
                                ? tr("Silence (gap between files)")
                                : activeNames.join(QStringLiteral(" + "));
    if (summary != m_activeTracksText) {
        m_activeTracksText = summary;
        emit activeTracksTextChanged();
    }
}

void MpvItem::setHandlePause(mpv_handle *h, bool paused)
{
    int flag = paused ? 1 : 0;
    mpv_set_property_async(h, 0, "pause", MPV_FORMAT_FLAG, &flag);
}

void MpvItem::setHandleSpeed(mpv_handle *h, double rate)
{
    double val = rate;
    mpv_set_property_async(h, 0, "speed", MPV_FORMAT_DOUBLE, &val);
}

void MpvItem::setHandleVolume(mpv_handle *h, double percent)
{
    double val = percent;
    mpv_set_property_async(h, 0, "volume", MPV_FORMAT_DOUBLE, &val);
}

void MpvItem::setHandleMute(mpv_handle *h, bool muted)
{
    int flag = muted ? 1 : 0;
    mpv_set_property_async(h, 0, "mute", MPV_FORMAT_FLAG, &flag);
}

void MpvItem::applyEnhanceModeToAllAudioTracks(bool reloadTracks)
{
    const LibreConnect::VoiceEnhanceMode targetMode = LibreConnect::clampVoiceEnhanceMode(m_voiceEnhanceMode);

    // Keep effectiveEnhanceBackend up to date even when tracks are currently inactive/gap.
    {
        LibreConnect::AudioFilterOptions opts;
        opts.mode = targetMode;
        opts.rnnModelPath = m_rnnModelPath;
        opts.deepFilterLadspaPath = m_deepFilterLadspaPath;
        opts.allowArnndn = !m_arnndnRuntimeFailed;
        opts.allowLadspa = m_deepFilterLadspaEnabled && !m_ladspaRuntimeFailed;
        opts.forExport = false;
        const int previewBackend = static_cast<int>(LibreConnect::buildVoiceFilterChain(opts).activeBackend);
        if (m_effectiveEnhanceBackend != previewBackend) {
            m_effectiveEnhanceBackend = previewBackend;
            emit effectiveEnhanceBackendChanged();
        }
    }

    for (auto &track : m_audioTracks) {
        if (!track.handle) {
            continue;
        }
        const bool isActive = isTrackActiveAtPosition(track);
        if (targetMode == LibreConnect::VoiceEnhanceMode::Studio && !isActive) {
            clearHandleAudioFilter(track);
            continue;
        }
        if (targetMode == LibreConnect::VoiceEnhanceMode::Off) {
            clearHandleAudioFilter(track);
        } else {
            applyEnhanceFilterToTrack(track);
        }

        if (reloadTracks && track.loaded && isActive) {
            if (m_liveMode || track.isLive) {
                const QByteArray urlUtf8 = track.seg.filePath.toUtf8();
                const char *cmd[] = {"loadfile", urlUtf8.constData(), "replace", nullptr};
                mpv_command_async(track.handle.get(), 0, cmd);
            } else {
                const double targetLocal = std::max(0.0, m_position - track.seg.recordingOffsetSec);
                loadHandleAt(track.handle.get(), track.seg.filePath, targetLocal, !m_playing);
                track.paused = !m_playing;
                track.lastSeekMs = m_monotonic.elapsed();
                if (track.appliedEnhanceBackend == static_cast<int>(LibreConnect::StudioBackend::DeepFilterLadspa)
                    || track.appliedEnhanceBackend == static_cast<int>(LibreConnect::StudioBackend::NeuralArnndn)) {
                    track.filterPrimeUntilMs = std::max(track.filterPrimeUntilMs, track.lastSeekMs + kFilterPrimeGraceMs);
                }
            }
        }
    }
}

void MpvItem::triggerRuntimeFallback(int failedBackend, const QString &reason)
{
    const qint64 nowMs = m_monotonic.elapsed();
    if (nowMs - m_lastFallbackMs < kFallbackCooldownMs) {
        return;
    }

    bool changed = false;
    if (failedBackend == static_cast<int>(LibreConnect::StudioBackend::DeepFilterLadspa) && !m_ladspaRuntimeFailed) {
        m_ladspaRuntimeFailed = true;
        changed = true;
    } else if (failedBackend == static_cast<int>(LibreConnect::StudioBackend::NeuralArnndn) && !m_arnndnRuntimeFailed) {
        m_arnndnRuntimeFailed = true;
        changed = true;
    }
    if (!changed) {
        return;
    }

    m_lastFallbackMs = nowMs;
    qWarning().noquote() << QStringLiteral("[AudioEnhance] falling back after mpv filter error (%1): %2")
                                .arg(failedBackend)
                                .arg(reason);
    applyEnhanceModeToAllAudioTracks(true);
}

void MpvItem::setHandleVoiceEnhanceMode(mpv_handle *h,
                                        qint64 *filterPrimeUntilMs,
                                        int *appliedEnhanceBackend,
                                        bool *filterApplied)
{
    if (!h) {
        if (filterPrimeUntilMs) {
            *filterPrimeUntilMs = 0;
        }
        if (appliedEnhanceBackend) {
            *appliedEnhanceBackend = static_cast<int>(LibreConnect::StudioBackend::None);
        }
        if (filterApplied) {
            *filterApplied = false;
        }
        return;
    }

    LibreConnect::AudioFilterOptions opts;
    opts.mode = LibreConnect::clampVoiceEnhanceMode(m_voiceEnhanceMode);
    opts.rnnModelPath = m_rnnModelPath;
    opts.deepFilterLadspaPath = m_deepFilterLadspaPath;
    opts.allowArnndn = !m_arnndnRuntimeFailed;
    opts.allowLadspa = m_deepFilterLadspaEnabled && !m_ladspaRuntimeFailed;
    opts.forExport = false;

    const LibreConnect::AudioFilterResult res = LibreConnect::buildVoiceFilterChain(opts);
    const int newBackend = static_cast<int>(res.activeBackend);
    if (m_effectiveEnhanceBackend != newBackend) {
        m_effectiveEnhanceBackend = newBackend;
        emit effectiveEnhanceBackendChanged();
    }
    if (isMpvLiveDebugEnabled()) {
        qInfo().noquote() << QStringLiteral("[AudioEnhance] mode=%1 activeBackend=%2")
                                 .arg(static_cast<int>(opts.mode))
                                 .arg(QLatin1String(studioBackendName(res.activeBackend)));
    }

    if (res.filterExpression.isEmpty()) {
        mpv_set_property_string(h, "af", "");
        if (filterPrimeUntilMs) {
            *filterPrimeUntilMs = 0;
        }
        if (appliedEnhanceBackend) {
            *appliedEnhanceBackend = static_cast<int>(LibreConnect::StudioBackend::None);
        }
        if (filterApplied) {
            *filterApplied = false;
        }
        return;
    }

    const QByteArray afProp = QByteArrayLiteral("lavfi=[") + res.filterExpression.toUtf8() + QByteArrayLiteral("]");
    const int rc = mpv_set_property_string(h, "af", afProp.constData());
    if (rc < 0) {
        qWarning().noquote() << QStringLiteral("[AudioEnhance] mpv rejected af=%1 rc=%2")
                                    .arg(QString::fromUtf8(afProp))
                                    .arg(rc);
        if (res.activeBackend == LibreConnect::StudioBackend::DeepFilterLadspa && !m_ladspaRuntimeFailed) {
            m_ladspaRuntimeFailed = true;
            setHandleVoiceEnhanceMode(h, filterPrimeUntilMs, appliedEnhanceBackend, filterApplied);
        } else if (res.activeBackend == LibreConnect::StudioBackend::NeuralArnndn && !m_arnndnRuntimeFailed) {
            m_arnndnRuntimeFailed = true;
            setHandleVoiceEnhanceMode(h, filterPrimeUntilMs, appliedEnhanceBackend, filterApplied);
        } else {
            mpv_set_property_string(h, "af", "");
            if (filterPrimeUntilMs) {
                *filterPrimeUntilMs = 0;
            }
            if (appliedEnhanceBackend) {
                *appliedEnhanceBackend = static_cast<int>(LibreConnect::StudioBackend::None);
            }
            if (filterApplied) {
                *filterApplied = false;
            }
        }
        return;
    }

    if (filterPrimeUntilMs) {
        const bool needsPrime = (res.activeBackend == LibreConnect::StudioBackend::DeepFilterLadspa
                                 || res.activeBackend == LibreConnect::StudioBackend::NeuralArnndn);
        *filterPrimeUntilMs = needsPrime ? (m_monotonic.elapsed() + kFilterPrimeGraceMs) : 0;
    }
    if (appliedEnhanceBackend) {
        *appliedEnhanceBackend = newBackend;
    }
    if (filterApplied) {
        *filterApplied = true;
    }
}

void MpvItem::loadHandleAt(mpv_handle *h, const QString &path, double startSec, bool paused)
{
    const QByteArray startStr = "+" + QByteArray::number(std::max(0.0, startSec), 'f', 3);
    mpv_set_property_string(h, "start", startStr.constData());
    int flag = paused ? 1 : 0;
    mpv_set_property(h, "pause", MPV_FORMAT_FLAG, &flag);

    const QByteArray pathUtf8 = path.toUtf8();
    const char *cmd[] = {"loadfile", pathUtf8.constData(), "replace", nullptr};
    mpv_command_async(h, 0, cmd);
}

void MpvItem::seekHandle(mpv_handle *h, double sec)
{
    const QByteArray secStr = QByteArray::number(std::max(0.0, sec), 'f', 3);
    const char *cmd[] = {"seek", secStr.constData(), "absolute+exact", nullptr};
    mpv_command_async(h, 0, cmd);
}

void MpvItem::onMpvRenderUpdate(void *ctx)
{
    auto *cb = static_cast<RenderCallbackContext *>(ctx);
    if (!cb || !cb->alive || !cb->alive->load(std::memory_order_acquire)) {
        return;
    }
    if (QCoreApplication *app = QCoreApplication::instance()) {
        QMetaObject::invokeMethod(
            app,
            [itemPtr = cb->item, alive = cb->alive]() {
                if (alive->load(std::memory_order_acquire) && itemPtr) {
                    itemPtr->doUpdate();
                }
            },
            Qt::QueuedConnection);
    }
}

void MpvItem::onMpvWakeup(void *ctx)
{
    auto *wctx = static_cast<WakeupContext *>(ctx);
    if (!wctx || !wctx->alive || !wctx->alive->load(std::memory_order_acquire)) {
        return;
    }
    if (wctx->pending.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (QCoreApplication *app = QCoreApplication::instance()) {
        QMetaObject::invokeMethod(
            app,
            [itemPtr = wctx->item, alive = wctx->alive]() {
                if (alive->load(std::memory_order_acquire) && itemPtr) {
                    itemPtr->onVideoMpvWakeup();
                }
            },
            Qt::QueuedConnection);
    } else {
        wctx->pending.store(false, std::memory_order_release);
    }
}

void MpvItem::onVideoMpvWakeup()
{
    if (m_videoWakeupCtx) {
        m_videoWakeupCtx->pending.store(false, std::memory_order_release);
    }
    drainMpvEvents(m_videoMpv.get(), false);
}

void MpvItem::onRenderContextReady()
{
    if (!m_pendingVideoLoad || !m_videoMpv) {
        return;
    }
    m_pendingVideoLoad = false;
    if (m_liveMode) {
        if (!m_liveVideoUrl.isEmpty()) {
            mpv_set_property_string(m_videoMpv.get(), "start", "");
            int pauseFlag = 0;
            mpv_set_property(m_videoMpv.get(), "pause", MPV_FORMAT_FLAG, &pauseFlag);
            const QByteArray urlUtf8 = m_liveVideoUrl.toUtf8();
            const char *cmd[] = {"loadfile", urlUtf8.constData(), "replace", nullptr};
            mpv_command_async(m_videoMpv.get(), 0, cmd);
            if (isMpvLiveDebugEnabled()) {
                qInfo().noquote() << QStringLiteral("[LiveDebug Mpv] loadLiveVideo (deferred) url=%1").arg(m_liveVideoUrl);
            }
        }
        return;
    }
    syncAllTracks(true);
}

void MpvItem::doUpdate()
{
    update();
}
