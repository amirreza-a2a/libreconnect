#include "SrtSubtitleWriter.h"

#include <QFile>
#include <QStringConverter>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <cmath>

namespace LibreConnect {

namespace {

constexpr qint64 kBurstWindowMs = 1500;
constexpr int kMaxLinesPerCue = 4;
constexpr qint64 kDefaultDurationMs = 5000;
constexpr qint64 kMinReadableMs = 1500;
constexpr qint64 kCueGapMs = 100;
constexpr qint64 kTailReserveMs = 500;
constexpr qint64 kMinTailCueMs = 250;

struct SanitizedMsg {
    qint64 timeMs = 0;
    QStringList lines;
};

struct CueGroup {
    qint64 anchorMs = 0;
    qint64 startMs = 0;
    qint64 endMs = 0;
    QStringList lines;
};

QStringList sanitizeCueLines(const QString &raw)
{
    QString normalized = raw;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    const QStringList rawLines = normalized.split(QLatin1Char('\n'));
    QStringList nonEmptyLines;
    nonEmptyLines.reserve(rawLines.size());
    for (const QString &line : rawLines) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) {
            nonEmptyLines.append(trimmed);
        }
    }
    return nonEmptyLines;
}

QString sanitizeSender(const QString &raw)
{
    QString normalized = raw;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    normalized.replace(QLatin1Char('\r'), QLatin1Char(' '));
    normalized.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return normalized.trimmed();
}

QString formatSrtTimeMs(qint64 totalMs)
{
    const qint64 clampedMs = (std::max)(qint64{0}, totalMs);
    const qint64 ms = clampedMs % 1000;
    const qint64 totalSec = clampedMs / 1000;
    const qint64 s = totalSec % 60;
    const qint64 m = (totalSec / 60) % 60;
    const qint64 h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3,%4")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(ms, 3, 10, QLatin1Char('0'));
}

} // namespace

QString formatSrtTime(double sec)
{
    const double safeSec = (std::isfinite(sec) && sec > 0.0)
                               ? (std::min)(sec, 86400.0 * 365.0)
                               : 0.0;
    const qint64 totalMs = (std::max)(qint64{0}, static_cast<qint64>(std::llround(safeSec * 1000.0)));
    return formatSrtTimeMs(totalMs);
}

QString formatChatSrt(const QVector<ChatEntry> &messages, double totalDuration)
{
    if (messages.isEmpty()) {
        return {};
    }

    const bool hasPositiveDuration = std::isfinite(totalDuration) && totalDuration > 0.0;
    const double clampedTotalSec = hasPositiveDuration
                                       ? (std::min)(totalDuration, 86400.0 * 365.0)
                                       : 0.0;
    const qint64 totalMs = hasPositiveDuration
                               ? (std::max)(qint64{1}, static_cast<qint64>(std::llround(clampedTotalSec * 1000.0)))
                               : 0;

    QVector<SanitizedMsg> sanitized;
    sanitized.reserve(messages.size());
    for (const ChatEntry &msg : messages) {
        QStringList lines = sanitizeCueLines(msg.text);
        if (lines.isEmpty()) {
            continue;
        }
        const QString sender = sanitizeSender(msg.sender);
        if (!sender.isEmpty()) {
            lines[0] = sender + QStringLiteral(": ") + lines.at(0);
        }

        const double safeSec = (std::isfinite(msg.recordingTimeSec) && msg.recordingTimeSec > 0.0)
                                   ? (std::min)(msg.recordingTimeSec, 86400.0 * 365.0)
                                   : 0.0;
        qint64 timeMs = (std::max)(qint64{0}, static_cast<qint64>(std::llround(safeSec * 1000.0)));
        if (hasPositiveDuration) {
            timeMs = (std::min)(timeMs, totalMs);
        }

        for (qsizetype off = 0; off < lines.size(); off += kMaxLinesPerCue) {
            SanitizedMsg chunk;
            chunk.timeMs = timeMs;
            chunk.lines = lines.mid(off, kMaxLinesPerCue);
            sanitized.append(std::move(chunk));
        }
    }

    if (sanitized.isEmpty()) {
        return {};
    }

    std::stable_sort(sanitized.begin(), sanitized.end(), [](const SanitizedMsg &a, const SanitizedMsg &b) {
        return a.timeMs < b.timeMs;
    });

    QVector<CueGroup> groups;
    groups.reserve(sanitized.size());
    for (const SanitizedMsg &msg : sanitized) {
        if (!groups.isEmpty()
            && (msg.timeMs - groups.last().anchorMs) < kBurstWindowMs
            && (groups.last().lines.size() + msg.lines.size()) <= kMaxLinesPerCue) {
            groups.last().lines.append(msg.lines);
        } else {
            CueGroup g;
            g.anchorMs = msg.timeMs;
            g.lines = msg.lines;
            groups.append(std::move(g));
        }
    }

    for (qsizetype i = 0; i < groups.size(); ++i) {
        const qint64 minStart = (i == 0) ? 0 : (groups.at(i - 1).endMs + kCueGapMs);
        qint64 startMs = (std::max)(groups.at(i).anchorMs, minStart);
        if (hasPositiveDuration && i == groups.size() - 1) {
            const qint64 tailAnchor = (std::max)(qint64{0}, totalMs - kTailReserveMs);
            if (startMs > tailAnchor && tailAnchor >= minStart) {
                startMs = tailAnchor;
            }
        }

        qint64 targetEnd = startMs + kDefaultDurationMs;
        if (i + 1 < groups.size()) {
            const qint64 nextAnchor = groups.at(i + 1).anchorMs;
            if (nextAnchor >= startMs + kMinReadableMs + kCueGapMs) {
                targetEnd = (std::min)(targetEnd, nextAnchor - kCueGapMs);
            } else {
                targetEnd = (std::min)(targetEnd, startMs + kMinReadableMs);
            }
        }

        groups[i].startMs = startMs;
        groups[i].endMs = (std::max)(startMs + 100, targetEnd);
    }

    if (hasPositiveDuration && groups.last().endMs > totalMs) {
        const qsizetype n = groups.size();
        qsizetype tailStart = n - 1;
        while (tailStart > 0 && groups.at(tailStart).startMs >= totalMs - kMinTailCueMs
               && groups.at(tailStart).startMs <= groups.at(tailStart - 1).endMs + kCueGapMs) {
            --tailStart;
        }
        // Also pull in contiguous burst cues whose end spilled or hit totalMs
        while (tailStart > 0 && groups.at(tailStart).startMs == groups.at(tailStart - 1).endMs + kCueGapMs
               && groups.at(tailStart - 1).endMs >= totalMs - kMinTailCueMs) {
            --tailStart;
        }

        qint64 minAllowed = 0;
        if (tailStart > 0) {
            minAllowed = groups.at(tailStart - 1).endMs + kCueGapMs;
            if (totalMs - minAllowed < kMinTailCueMs) {
                const qint64 desiredMin = (std::max)(qint64{0}, totalMs - kTailReserveMs);
                if (groups.at(tailStart - 1).startMs + kMinTailCueMs <= desiredMin - kCueGapMs) {
                    groups[tailStart - 1].endMs = (std::max)(groups.at(tailStart - 1).startMs + 1, desiredMin - kCueGapMs);
                    minAllowed = groups.at(tailStart - 1).endMs + kCueGapMs;
                } else {
                    --tailStart;
                    minAllowed = (tailStart > 0) ? (groups.at(tailStart - 1).endMs + kCueGapMs) : 0;
                }
            }
        }

        qint64 windowStart = std::clamp(
            groups.at(tailStart).anchorMs,
            minAllowed,
            (std::max)(minAllowed, totalMs - kTailReserveMs));
        if (windowStart >= totalMs) {
            windowStart = (std::max)(minAllowed, totalMs - 1);
        }
        const qint64 availMs = (std::max)(qint64{1}, totalMs - windowStart);
        const qsizetype maxFit = (std::max)(qsizetype{1}, static_cast<qsizetype>(availMs / kMinTailCueMs));

        while (groups.size() - tailStart > maxFit && groups.size() - tailStart > 1) {
            CueGroup removed = groups.takeLast();
            CueGroup &prev = groups.last();
            for (const QString &line : std::as_const(removed.lines)) {
                if (prev.lines.size() >= kMaxLinesPerCue) {
                    break;
                }
                prev.lines.append(line);
            }
        }

        const qsizetype k = groups.size() - tailStart;
        if (k == 1) {
            groups[tailStart].startMs = windowStart;
            groups[tailStart].endMs = totalMs;
        } else {
            const qint64 gap = (availMs >= k * (kMinTailCueMs + 50)) ? 50 : 0;
            for (qsizetype j = 0; j < k; ++j) {
                const qint64 s = windowStart + (availMs * j) / k;
                const qint64 nextS = windowStart + (availMs * (j + 1)) / k;
                const qint64 e = (j + 1 < k) ? (std::max)(s + 1, nextS - gap) : totalMs;
                groups[tailStart + j].startMs = s;
                groups[tailStart + j].endMs = e;
            }
        }
    }

    QString result;
    QTextStream out(&result);

    for (qsizetype i = 0; i < groups.size(); ++i) {
        const CueGroup &cue = groups.at(i);
        out << (i + 1) << '\n';
        out << formatSrtTimeMs(cue.startMs) << " --> " << formatSrtTimeMs(cue.endMs) << '\n';
        out << cue.lines.join(QLatin1Char('\n')) << "\n\n";
    }

    return result;
}

bool writeChatSrtFile(const QVector<ChatEntry> &messages,
                      double totalDuration,
                      const QString &srtPath)
{
    const QString content = formatChatSrt(messages, totalDuration);
    if (content.isEmpty()) {
        return false;
    }

    QFile file(srtPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << content;
    out.flush();
    const bool streamOk = (out.status() == QTextStream::Ok);
    file.close();
    return streamOk && file.error() == QFileDevice::NoError;
}

} // namespace LibreConnect
