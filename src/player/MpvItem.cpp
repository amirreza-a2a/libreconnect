#include "MpvItem.h"

#include <QByteArray>
#include <QMetaObject>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace {

constexpr qint64 kSeekCooldownMs = 650;
constexpr const char *kVoiceBoostFilter = "lavfi=[highpass=f=80,dynaudnorm=f=150:g=15:p=0.9]";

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

class MpvRenderer : public QQuickFramebufferObject::Renderer
{
public:
    explicit MpvRenderer(MpvItem *item)
        : m_item(item)
    {
    }

    ~MpvRenderer() override = default;

    QOpenGLFramebufferObject *createFramebufferObject(const QSize &size) override
    {
        if (!m_item->mpvRenderContext() && m_item->mpvHandle()) {
            mpv_opengl_init_params glInitParams{getProcAddressMpv, nullptr};
            mpv_render_param params[] = {
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInitParams},
                {MPV_RENDER_PARAM_INVALID, nullptr}
            };

            mpv_render_context *ctx = nullptr;
            if (mpv_render_context_create(&ctx, m_item->mpvHandle(), params) >= 0) {
                m_item->setMpvRenderContext(ctx);
                mpv_render_context_set_update_callback(ctx, MpvItem::onMpvRenderUpdate, m_item);
            }
        }
        return QQuickFramebufferObject::Renderer::createFramebufferObject(size);
    }

    void render() override
    {
        mpv_render_context *ctx = m_item->mpvRenderContext();
        if (!ctx) {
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

        mpv_render_context_render(ctx, params);
    }

private:
    MpvItem *m_item = nullptr;
};

MpvItem::MpvItem(QQuickItem *parent)
    : QQuickFramebufferObject(parent)
{
    m_monotonic.start();

    m_mpv = mpv_create();
    if (m_mpv) {
        mpv_set_option_string(m_mpv, "terminal", "no");
        mpv_set_option_string(m_mpv, "vo", "libmpv");
        mpv_set_option_string(m_mpv, "aid", "no");
        mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
        mpv_set_option_string(m_mpv, "keep-open", "yes");
        mpv_set_option_string(m_mpv, "ytdl", "no");

        if (mpv_initialize(m_mpv) < 0) {
            mpv_terminate_destroy(m_mpv);
            m_mpv = nullptr;
        }
    }

    m_tickTimer.setInterval(50);
    connect(&m_tickTimer, &QTimer::timeout, this, &MpvItem::onMasterTick);
}

MpvItem::~MpvItem()
{
    m_tickTimer.stop();
    destroyAudioTracks();

    if (m_mpvGl) {
        mpv_render_context_free(m_mpvGl);
        m_mpvGl = nullptr;
    }
    if (m_mpv) {
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
    }
}

QQuickFramebufferObject::Renderer *MpvItem::createRenderer() const
{
    if (window()) {
        window()->setPersistentSceneGraph(true);
    }
    return new MpvRenderer(const_cast<MpvItem *>(this));
}

void MpvItem::drainMpvEvents(mpv_handle *h)
{
    if (!h) {
        return;
    }
    while (mpv_wait_event(h, 0)->event_id != MPV_EVENT_NONE) {
    }
}

mpv_handle *MpvItem::createHeadlessAudioMpv() const
{
    mpv_handle *h = mpv_create();
    if (!h) {
        return nullptr;
    }
    mpv_set_option_string(h, "terminal", "no");
    mpv_set_option_string(h, "vid", "no");
    mpv_set_option_string(h, "vo", "null");
    mpv_set_option_string(h, "keep-open", "yes");
    mpv_set_option_string(h, "ytdl", "no");
    mpv_set_option_string(h, "audio-pitch-correction", "yes");
    mpv_set_option_string(h, "volume-max", "150");

    if (mpv_initialize(h) < 0) {
        mpv_terminate_destroy(h);
        return nullptr;
    }
    return h;
}

void MpvItem::destroyAudioTracks()
{
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            mpv_terminate_destroy(track.handle);
            track.handle = nullptr;
        }
    }
    m_audioTracks.clear();
}

void MpvItem::loadFromTimeline(TimelineEngine *engine)
{
    if (!engine) {
        return;
    }

    m_tickTimer.stop();
    destroyAudioTracks();

    if (m_mpv) {
        const char *stopCmd[] = {"stop", nullptr};
        mpv_command_async(m_mpv, 0, stopCmd);
    }
    m_activeVideoIndex = -1;
    m_videoPaused = true;
    m_lastVideoSeekMs = 0;

    m_videoSegments = engine->videoSegments();
    const auto &audios = engine->audioSegments();
    m_audioTracks.reserve(audios.size());
    for (const auto &seg : audios) {
        AudioTrack t;
        t.seg = seg;
        m_audioTracks.push_back(t);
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
    if (m_duration <= 0.0 || m_playing) {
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
    if (m_duration <= 0.0) {
        return;
    }
    m_position = std::clamp(seconds, 0.0, m_duration);
    m_clock.restart();
    emit positionChanged();
    syncAllTracks(true);
}

void MpvItem::setSpeed(double rate)
{
    const double clamped = std::clamp(rate, 0.5, 3.0);
    if (std::abs(clamped - m_speed) < 0.01) {
        return;
    }
    m_speed = clamped;
    if (m_mpv) {
        setHandleSpeed(m_mpv, m_speed);
    }
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            setHandleSpeed(track.handle, m_speed);
        }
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
    const double clamped = std::clamp(percent, 0.0, 150.0);
    if (std::abs(clamped - m_volume) < 0.5) {
        return;
    }
    m_volume = clamped;
    if (m_muted && m_volume > 0.0) {
        setMuted(false);
    }
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            setHandleVolume(track.handle, m_volume);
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
            setHandleMute(track.handle, m_muted);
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
    if (m_voiceBoost == enabled) {
        return;
    }
    m_voiceBoost = enabled;
    for (auto &track : m_audioTracks) {
        if (track.handle) {
            setHandleVoiceBoost(track.handle, m_voiceBoost);
        }
    }
    emit voiceBoostChanged();
}

void MpvItem::toggleVoiceBoost()
{
    setVoiceBoost(!m_voiceBoost);
}

void MpvItem::stop()
{
    pause();
    m_position = 0.0;
    emit positionChanged();
    syncAllTracks(true);
}

void MpvItem::onMasterTick()
{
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

void MpvItem::syncAllTracks(bool forceSeek)
{
    const qint64 nowMs = m_monotonic.elapsed();
    QStringList activeNames;

    drainMpvEvents(m_mpv);

    // 1. Parallel multi-track audio sync
    for (auto &track : m_audioTracks) {
        drainMpvEvents(track.handle);

        const bool inRange = (m_position >= track.seg.recordingOffsetSec)
                             && (m_position < track.seg.endSec());
        if (inRange) {
            activeNames.append(track.seg.fileName);
            const double targetLocal = std::max(0.0, m_position - track.seg.recordingOffsetSec);

            if (!track.handle) {
                track.handle = createHeadlessAudioMpv();
                if (!track.handle) {
                    continue;
                }
                setHandleSpeed(track.handle, m_speed);
                setHandleVolume(track.handle, m_volume);
                setHandleMute(track.handle, m_muted);
                setHandleVoiceBoost(track.handle, m_voiceBoost);
            }

            if (!track.loaded) {
                loadHandleAt(track.handle, track.seg.filePath, targetLocal, !m_playing);
                track.loaded = true;
                track.paused = !m_playing;
                track.lastSeekMs = nowMs;
            } else {
                const bool cooldownElapsed = (nowMs - track.lastSeekMs) >= kSeekCooldownMs;
                if (forceSeek) {
                    seekHandle(track.handle, targetLocal);
                    track.lastSeekMs = nowMs;
                } else if (cooldownElapsed) {
                    double curPos = -1.0;
                    const bool hasPos = (mpv_get_property(track.handle, "time-pos", MPV_FORMAT_DOUBLE, &curPos) >= 0);
                    if (hasPos && std::abs(curPos - targetLocal) > 0.5) {
                        seekHandle(track.handle, targetLocal);
                        track.lastSeekMs = nowMs;
                    }
                }
                if (track.paused != !m_playing) {
                    setHandlePause(track.handle, !m_playing);
                    track.paused = !m_playing;
                }
            }
        } else {
            if (track.handle && !track.paused) {
                setHandlePause(track.handle, true);
                track.paused = true;
            }
        }
    }

    // 2. Video stage sync
    int targetVideoIdx = -1;
    for (int i = 0; i < m_videoSegments.size(); ++i) {
        const auto &v = m_videoSegments.at(i);
        if (m_position >= v.recordingOffsetSec && m_position < v.endSec()) {
            targetVideoIdx = i;
            break;
        }
    }

    if (targetVideoIdx >= 0 && m_mpv) {
        const auto &v = m_videoSegments.at(targetVideoIdx);
        activeNames.prepend(v.fileName);
        const double targetLocal = std::max(0.0, m_position - v.recordingOffsetSec);

        if (targetVideoIdx != m_activeVideoIndex) {
            setHandleSpeed(m_mpv, m_speed);
            loadHandleAt(m_mpv, v.filePath, targetLocal, !m_playing);
            m_activeVideoIndex = targetVideoIdx;
            m_videoPaused = !m_playing;
            m_lastVideoSeekMs = nowMs;
        } else {
            const bool cooldownElapsed = (nowMs - m_lastVideoSeekMs) >= kSeekCooldownMs;
            if (forceSeek) {
                seekHandle(m_mpv, targetLocal);
                m_lastVideoSeekMs = nowMs;
            } else if (cooldownElapsed) {
                double curPos = -1.0;
                const bool hasPos = (mpv_get_property(m_mpv, "time-pos", MPV_FORMAT_DOUBLE, &curPos) >= 0);
                if (hasPos && std::abs(curPos - targetLocal) > 0.5) {
                    seekHandle(m_mpv, targetLocal);
                    m_lastVideoSeekMs = nowMs;
                }
            }
            if (m_videoPaused != !m_playing) {
                setHandlePause(m_mpv, !m_playing);
                m_videoPaused = !m_playing;
            }
        }

        if (!m_videoActive) {
            m_videoActive = true;
            emit videoActiveChanged();
        }
    } else {
        if (m_mpv && !m_videoPaused) {
            setHandlePause(m_mpv, true);
            m_videoPaused = true;
        }
        if (m_videoActive) {
            m_videoActive = false;
            emit videoActiveChanged();
        }
    }

    const QString summary = activeNames.isEmpty()
                                ? tr("سکوت (گپ بین فایل‌ها)")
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

void MpvItem::setHandleVoiceBoost(mpv_handle *h, bool enabled)
{
    const char *af = enabled ? kVoiceBoostFilter : "";
    mpv_set_property_string(h, "af", af);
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
    const char *cmd[] = {"seek", secStr.constData(), "absolute", nullptr};
    mpv_command_async(h, 0, cmd);
}

void MpvItem::onMpvRenderUpdate(void *ctx)
{
    auto *self = static_cast<MpvItem *>(ctx);
    QMetaObject::invokeMethod(self, &MpvItem::doUpdate, Qt::QueuedConnection);
}

void MpvItem::doUpdate()
{
    update();
}
