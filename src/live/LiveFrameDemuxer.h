#pragma once

#include <QByteArray>
#include <QString>
#include <QtGlobal>

#include <cstdint>

namespace LibreConnect {

struct DemuxedLiveFrame
{
    bool valid = false;
    std::uint8_t frameType = 0; // e.g. 0x04 = video/screenshare, 0x03/0x08 = audio
    quint32 timestampMs = 0;
    QString nsId;               // e.g. "nsID_0", "nsID_1"
    QByteArray payload;
};

class LiveFrameDemuxer
{
public:
    // Parses an Adobe Connect HTML5 WebSocket binary frame:
    //   [uint8 frameType][uint32 BE timestamp][uint32 BE nsIdLen][ASCII nsId][payload]
    static DemuxedLiveFrame demux(const QByteArray &frame);
};

} // namespace LibreConnect
