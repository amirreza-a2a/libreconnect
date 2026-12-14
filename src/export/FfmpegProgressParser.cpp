#include "FfmpegProgressParser.h"

#include <algorithm>
#include <cmath>

namespace LibreConnect {

void FfmpegProgressParser::feed(QByteArrayView chunk)
{
    if (chunk.isEmpty()) {
        return;
    }

    m_buffer.append(chunk.data(), chunk.size());

    qsizetype nl = m_buffer.indexOf('\n', m_readOffset);
    while (nl >= 0) {
        qsizetype lineLen = nl - m_readOffset;
        if (lineLen > 0 && m_buffer.at(m_readOffset + lineLen - 1) == '\r') {
            --lineLen;
        }
        processLine(QByteArrayView(m_buffer.constData() + m_readOffset, lineLen));
        m_readOffset = nl + 1;
        nl = m_buffer.indexOf('\n', m_readOffset);
    }

    if (m_readOffset == m_buffer.size()) {
        m_buffer.clear();
        m_readOffset = 0;
    } else if (m_readOffset >= 4096) {
        m_buffer.remove(0, m_readOffset);
        m_readOffset = 0;
    }
}

void FfmpegProgressParser::reset()
{
    m_buffer.clear();
    m_readOffset = 0;
    m_outTimeSec = 0.0;
    m_speedText.clear();
}

void FfmpegProgressParser::processLine(QByteArrayView line)
{
    const QByteArrayView trimmed = line.trimmed();
    constexpr QByteArrayView kOutTimeUsPrefix("out_time_us=");
    constexpr QByteArrayView kSpeedPrefix("speed=");

    if (trimmed.startsWith(kOutTimeUsPrefix)) {
        const QByteArrayView rawVal = trimmed.sliced(kOutTimeUsPrefix.size()).trimmed();
        const QByteArray numView = QByteArray::fromRawData(rawVal.data(), rawVal.size());
        bool ok = false;
        const qint64 us = numView.toLongLong(&ok);
        if (ok && us > 0) {
            m_outTimeSec = static_cast<double>(us) / 1000000.0;
        }
    } else if (trimmed.startsWith(kSpeedPrefix)) {
        const QByteArrayView rawSpeed = trimmed.sliced(kSpeedPrefix.size()).trimmed();
        if (!rawSpeed.isEmpty() && rawSpeed != QByteArrayView("N/A")) {
            const QString sp = QString::fromUtf8(rawSpeed.data(), rawSpeed.size());
            m_speedText = QStringLiteral("\u2066%1\u2069").arg(sp);
        }
    }
}

ProgressEstimate computeProgress(double curSec,
                                 double totalSec,
                                 double elapsedSec,
                                 double minFrac,
                                 double maxFrac)
{
    const double safeTotal = (std::isfinite(totalSec) && totalSec > 0.0) ? totalSec : 1.0;
    const double safeCur = (std::isfinite(curSec) && curSec > 0.0) ? curSec : 0.0;
    const double safeElapsed = (std::isfinite(elapsedSec) && elapsedSec > 0.1) ? elapsedSec : 0.1;
    const double lo = std::min(minFrac, maxFrac);
    const double hi = std::max(minFrac, maxFrac);

    ProgressEstimate est;
    est.fraction = std::clamp(safeCur / safeTotal, lo, hi);
    est.rate = safeCur / safeElapsed;
    if (est.rate > 0.05) {
        est.remainingSec = std::max(0.0, (safeTotal - safeCur) / est.rate);
        est.hasEta = est.remainingSec > 0.5;
    }
    return est;
}

} // namespace LibreConnect
