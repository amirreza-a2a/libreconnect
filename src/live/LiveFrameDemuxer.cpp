#include "LiveFrameDemuxer.h"

namespace LibreConnect {

namespace {
constexpr qsizetype kHeaderFixedBytes = 9; // 1 (type) + 4 (timestamp) + 4 (nsId length)
constexpr quint32 kMaxNsIdLength = 128;

void appendBigEndian32(QByteArray &out, quint32 val)
{
    out.append(static_cast<char>((val >> 24) & 0xFFU));
    out.append(static_cast<char>((val >> 16) & 0xFFU));
    out.append(static_cast<char>((val >> 8) & 0xFFU));
    out.append(static_cast<char>(val & 0xFFU));
}

quint32 readBigEndianU32(const unsigned char *p) noexcept
{
    return (static_cast<quint32>(p[0]) << 24)
         | (static_cast<quint32>(p[1]) << 16)
         | (static_cast<quint32>(p[2]) << 8)
         | static_cast<quint32>(p[3]);
}
} // namespace

DemuxedLiveFrame LiveFrameDemuxer::demux(const QByteArray &frame)
{
    DemuxedLiveFrame out;
    if (frame.size() < kHeaderFixedBytes) {
        return out;
    }

    const auto *bytes = reinterpret_cast<const unsigned char *>(frame.constData());
    const std::uint8_t type = bytes[0];
    const quint32 ts = readBigEndianU32(bytes + 1);
    const quint32 idLen = readBigEndianU32(bytes + 5);

    if (idLen == 0 || idLen > kMaxNsIdLength) {
        return out;
    }
    const qsizetype payloadOffset = kHeaderFixedBytes + static_cast<qsizetype>(idLen);
    if (payloadOffset > frame.size()) {
        return out;
    }

    const QByteArray idBytes = frame.mid(kHeaderFixedBytes, static_cast<qsizetype>(idLen));
    for (const char ch : idBytes) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc < 0x20 || uc >= 0x7F) {
            return out;
        }
    }

    out.valid = true;
    out.frameType = type;
    out.timestampMs = ts;
    out.nsId = QString::fromLatin1(idBytes);
    out.payload = frame.mid(payloadOffset);
    return out;
}

QByteArray LiveFrameDemuxer::mux(std::uint8_t frameType,
                                 quint32 timestampMs,
                                 const QString &nsId,
                                 const QByteArray &payload)
{
    const QByteArray idBytes = nsId.toLatin1();
    if (idBytes.isEmpty() || static_cast<quint32>(idBytes.size()) > kMaxNsIdLength) {
        return {};
    }
    for (const char ch : idBytes) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc < 0x20 || uc >= 0x7F) {
            return {};
        }
    }

    QByteArray out;
    out.reserve(kHeaderFixedBytes + idBytes.size() + payload.size());
    out.append(static_cast<char>(frameType));
    appendBigEndian32(out, timestampMs);
    appendBigEndian32(out, static_cast<quint32>(idBytes.size()));
    out.append(idBytes);
    out.append(payload);
    return out;
}

} // namespace LibreConnect
