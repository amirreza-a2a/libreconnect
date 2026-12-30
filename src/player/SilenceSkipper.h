#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

#include "SrtSubtitleWriter.h"
#include "TimelineEngine.h"
#include "TimelineModels.h"
#include "TranscriptEngine.h"

namespace LibreConnect {

struct SilenceInterval {
    double startSec = 0.0;
    double endSec = 0.0;

    double durationSec() const { return endSec > startSec ? (endSec - startSec) : 0.0; }
};

} // namespace LibreConnect

class SilenceSkipper : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool ready READ ready NOTIFY stateChanged)
    Q_PROPERTY(bool analyzing READ analyzing NOTIFY stateChanged)
    Q_PROPERTY(int silenceCount READ silenceCount NOTIFY stateChanged)
    Q_PROPERTY(double totalSilenceSec READ totalSilenceSec NOTIFY stateChanged)
    Q_PROPERTY(QString sourceKind READ sourceKind NOTIFY stateChanged)

public:
    static constexpr double kDefaultMinSilenceSec = 1.5;
    static constexpr double kDefaultGuardMarginSec = 0.25;

    explicit SilenceSkipper(QObject *parent = nullptr);
    ~SilenceSkipper() override;

    bool ready() const { return m_ready; }
    bool analyzing() const { return m_analyzing; }
    int silenceCount() const { return static_cast<int>(m_intervals.size()); }
    double totalSilenceSec() const { return m_totalSilenceSec; }
    QString sourceKind() const { return m_sourceKind; }

    Q_INVOKABLE void loadSession(TimelineEngine *timeline, TranscriptEngine *transcriptEngine = nullptr);
    Q_INVOKABLE void syncFromTranscript(TranscriptEngine *transcriptEngine, double totalDurationSec);
    Q_INVOKABLE void analyzeAudioIfNeeded(TimelineEngine *timeline);
    Q_INVOKABLE bool isInSilence(double positionSec) const;
    Q_INVOKABLE double silenceEndAt(double positionSec) const;
    Q_INVOKABLE void clear();

    // Pure, deterministic helpers exposed for unit testing.
    static QVector<LibreConnect::SilenceInterval> extractSilencesFromWords(
        const QVector<LibreConnect::TranscriptWord> &words,
        double totalDurationSec,
        double minSilenceSec = kDefaultMinSilenceSec,
        double guardMarginSec = kDefaultGuardMarginSec);

    static QVector<LibreConnect::SilenceInterval> parseFfmpegSilenceDetectOutput(
        const QByteArray &stderrBytes,
        double segmentOffsetSec,
        double segmentDurationSec);

    static QVector<LibreConnect::SilenceInterval> computeGlobalSilencesFromTracks(
        const QVector<QVector<LibreConnect::SilenceInterval>> &perTrackSilences,
        const QVector<LibreConnect::MediaSegment> &audioSegments,
        double totalDurationSec,
        double minSilenceSec = kDefaultMinSilenceSec,
        double guardMarginSec = kDefaultGuardMarginSec);

    static bool binarySearchInSilence(const QVector<LibreConnect::SilenceInterval> &intervals,
                                      double positionSec);
    static double findSilenceEnd(const QVector<LibreConnect::SilenceInterval> &intervals,
                                 double positionSec);

signals:
    void stateChanged();

private:
    void cancelAnalysisInternal();
    void applyIntervals(QVector<LibreConnect::SilenceInterval> intervals, const QString &sourceKind);

    QVector<LibreConnect::SilenceInterval> m_intervals;
    double m_totalSilenceSec = 0.0;
    double m_sessionDurationSec = 0.0;
    QString m_archivePath;
    QString m_sourceKind;
    bool m_ready = false;
    bool m_analyzing = false;

    QPointer<QThread> m_worker;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_cancelToken;
    quint64 m_jobGeneration = 0;
};
