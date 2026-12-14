#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

namespace LibreConnect {

struct ProgressEstimate {
    double fraction = 0.0;
    double rate = 0.0;
    double remainingSec = 0.0;
    bool hasEta = false;
};

class FfmpegProgressParser
{
public:
    void feed(QByteArrayView chunk);
    void reset();

    double outTimeSec() const { return m_outTimeSec; }
    QString speedText() const { return m_speedText; }

private:
    void processLine(QByteArrayView line);

    QByteArray m_buffer;
    qsizetype m_readOffset = 0;
    double m_outTimeSec = 0.0;
    QString m_speedText;
};

ProgressEstimate computeProgress(double curSec,
                                 double totalSec,
                                 double elapsedSec,
                                 double minFrac,
                                 double maxFrac);

} // namespace LibreConnect
