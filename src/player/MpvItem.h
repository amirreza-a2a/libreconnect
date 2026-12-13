#pragma once

#include <QElapsedTimer>
#include <QQuickFramebufferObject>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include "TimelineEngine.h"
#include "TimelineModels.h"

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
    Q_PROPERTY(QString activeTracksText READ activeTracksText NOTIFY activeTracksTextChanged)

public:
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
    bool voiceBoost() const { return m_voiceBoost; }
    QString activeTracksText() const { return m_activeTracksText; }

    Q_INVOKABLE void loadFromTimeline(TimelineEngine *engine);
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
    Q_INVOKABLE void stop();

    mpv_handle *mpvHandle() const { return m_mpv; }
    mpv_render_context *mpvRenderContext() const { return m_mpvGl; }
    void setMpvRenderContext(mpv_render_context *ctx) { m_mpvGl = ctx; }

signals:
    void playingChanged();
    void videoActiveChanged();
    void positionChanged();
    void durationChanged();
    void speedChanged();
    void volumeChanged();
    void mutedChanged();
    void voiceBoostChanged();
    void activeTracksTextChanged();

private slots:
    void onMasterTick();
    void doUpdate();

private:
    struct AudioTrack {
        LibreConnect::MediaSegment seg;
        mpv_handle *handle = nullptr;
        bool loaded = false;
        bool paused = true;
        qint64 lastSeekMs = 0;
    };

    static void onMpvRenderUpdate(void *ctx);
    static void drainMpvEvents(mpv_handle *h);
    mpv_handle *createHeadlessAudioMpv() const;
    void destroyAudioTracks();
    void syncAllTracks(bool forceSeek);
    void setHandlePause(mpv_handle *h, bool paused);
    void setHandleSpeed(mpv_handle *h, double rate);
    void setHandleVolume(mpv_handle *h, double percent);
    void setHandleMute(mpv_handle *h, bool muted);
    void setHandleVoiceBoost(mpv_handle *h, bool enabled);
    void loadHandleAt(mpv_handle *h, const QString &path, double startSec, bool paused);
    void seekHandle(mpv_handle *h, double sec);

    mpv_handle *m_mpv = nullptr;
    mpv_render_context *m_mpvGl = nullptr;

    QTimer m_tickTimer;
    QElapsedTimer m_clock;
    QElapsedTimer m_monotonic;

    QVector<AudioTrack> m_audioTracks;
    QVector<LibreConnect::MediaSegment> m_videoSegments;
    int m_activeVideoIndex = -1;
    bool m_videoPaused = true;
    qint64 m_lastVideoSeekMs = 0;

    bool m_playing = false;
    bool m_videoActive = false;
    double m_position = 0.0;
    double m_duration = 0.0;
    double m_speed = 1.0;
    double m_volume = 100.0;
    bool m_muted = false;
    bool m_voiceBoost = false;
    QString m_activeTracksText;

    friend class MpvRenderer;
};
