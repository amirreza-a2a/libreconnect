#pragma once

#include <QDateTime>
#include <QString>

namespace LibreConnect {

struct MediaSegment {
    QString filePath;
    QString fileName;
    bool isVideo = false;
    QDateTime startDateTime;
    double recordingOffsetSec = 0.0; // Exact wall-clock offset from global T0
    double durationSec = 0.0;

    double endSec() const noexcept { return recordingOffsetSec + durationSec; }
};

struct ChatEntry {
    double recordingTimeSec = 0.0; // Exact wall-clock offset from global T0
    QString sender;
    QString text;
    QString color;
};

} // namespace LibreConnect
