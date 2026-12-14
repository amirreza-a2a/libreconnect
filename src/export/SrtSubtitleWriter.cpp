#include "SrtSubtitleWriter.h"

#include <QFile>
#include <QStringConverter>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <cmath>

namespace LibreConnect {

namespace {

struct SanitizedCue {
    double recordingTimeSec = 0.0;
    QString sender;
    QString text;
};

QString sanitizeCueText(const QString &raw)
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
    return nonEmptyLines.join(QLatin1Char('\n'));
}

QString sanitizeSender(const QString &raw)
{
    QString normalized = raw;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    normalized.replace(QLatin1Char('\r'), QLatin1Char(' '));
    normalized.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return normalized.trimmed();
}

} // namespace

QString formatSrtTime(double sec)
{
    const double safeSec = (std::isfinite(sec) && sec > 0.0) ? sec : 0.0;
    const qint64 totalMs = std::max<qint64>(0, static_cast<qint64>(std::llround(safeSec * 1000.0)));
    const qint64 ms = totalMs % 1000;
    const qint64 totalSec = totalMs / 1000;
    const qint64 s = totalSec % 60;
    const qint64 m = (totalSec / 60) % 60;
    const qint64 h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3,%4")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(ms, 3, 10, QLatin1Char('0'));
}

QString formatChatSrt(const QVector<ChatEntry> &messages, double totalDuration)
{
    if (messages.isEmpty()) {
        return {};
    }

    QVector<SanitizedCue> cues;
    cues.reserve(messages.size());
    for (const ChatEntry &msg : messages) {
        const QString cleanText = sanitizeCueText(msg.text);
        if (cleanText.isEmpty()) {
            continue;
        }
        SanitizedCue cue;
        cue.recordingTimeSec = std::isfinite(msg.recordingTimeSec) ? msg.recordingTimeSec : 0.0;
        cue.sender = sanitizeSender(msg.sender);
        cue.text = cleanText;
        cues.append(std::move(cue));
    }

    if (cues.isEmpty()) {
        return {};
    }

    const bool hasPositiveDuration = std::isfinite(totalDuration) && totalDuration > 0.0;
    const double safeDuration = hasPositiveDuration ? totalDuration : 0.0;

    QString result;
    QTextStream out(&result);

    for (qsizetype i = 0; i < cues.size(); ++i) {
        const SanitizedCue &cue = cues.at(i);
        const double maxStart = hasPositiveDuration ? std::max(0.0, safeDuration - 0.5) : std::max(0.0, cue.recordingTimeSec);
        const double startSec = std::clamp(cue.recordingTimeSec, 0.0, maxStart);

        double endSec = startSec + 5.0;
        if (i + 1 < cues.size()) {
            const double nextSec = cues.at(i + 1).recordingTimeSec;
            if (nextSec > startSec + 1.5) {
                endSec = std::min(endSec, nextSec - 0.1);
            }
        }

        if (hasPositiveDuration) {
            endSec = std::min(endSec, safeDuration);
            if (endSec <= startSec) {
                endSec = std::min(safeDuration, startSec + 0.1);
                if (endSec <= startSec) {
                    endSec = startSec + 0.001;
                }
            }
        } else {
            endSec = std::max(endSec, startSec + 0.1);
        }

        out << (i + 1) << '\n';
        out << formatSrtTime(startSec) << " --> " << formatSrtTime(endSec) << '\n';
        if (!cue.sender.isEmpty()) {
            out << cue.sender << ": " << cue.text << "\n\n";
        } else {
            out << cue.text << "\n\n";
        }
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
