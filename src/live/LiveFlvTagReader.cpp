#include "LiveFlvTagReader.h"

namespace LibreConnect {

namespace {

constexpr qsizetype kFlvHeaderWithPrevTag0Bytes = 13;
constexpr qsizetype kFlvTagHeaderBytes = 11;
constexpr qsizetype kFlvPrevTagSizeBytes = 4;
constexpr quint32 kMaxFlvTagPayloadBytes = 0xFFFFFFU; // 16 MiB - 1 (24-bit FLV limit)

quint32 readBE24(const unsigned char *p) noexcept
{
    return (static_cast<quint32>(p[0]) << 16)
         | (static_cast<quint32>(p[1]) << 8)
         | static_cast<quint32>(p[2]);
}

quint32 readBE32(const unsigned char *p) noexcept
{
    return (static_cast<quint32>(p[0]) << 24)
         | (static_cast<quint32>(p[1]) << 16)
         | (static_cast<quint32>(p[2]) << 8)
         | static_cast<quint32>(p[3]);
}

} // namespace

LiveFlvTagReader::LiveFlvTagReader(QObject *parent)
    : QObject(parent)
{
}

void LiveFlvTagReader::reset()
{
    m_buffer.clear();
    m_headerSkipped = false;
    m_hasError = false;
    m_parsedTagCount = 0;
}

void LiveFlvTagReader::feed(const QByteArray &chunk)
{
    if (m_hasError || chunk.isEmpty()) {
        return;
    }

    m_buffer.append(chunk);
    qsizetype offset = 0;

    if (!m_headerSkipped) {
        if (m_buffer.size() < kFlvHeaderWithPrevTag0Bytes) {
            return;
        }
        const auto *hdr = reinterpret_cast<const unsigned char *>(m_buffer.constData());
        if (hdr[0] != 'F' || hdr[1] != 'L' || hdr[2] != 'V') {
            m_hasError = true;
            m_buffer.clear();
            return;
        }
        const quint32 dataOffset = readBE32(hdr + 5);
        if (dataOffset < 9 || dataOffset > 4096) {
            m_hasError = true;
            m_buffer.clear();
            return;
        }
        const qsizetype skipBytes = static_cast<qsizetype>(dataOffset) + kFlvPrevTagSizeBytes;
        if (m_buffer.size() < skipBytes) {
            return;
        }
        offset = skipBytes;
        m_headerSkipped = true;
    }

    while (m_buffer.size() - offset >= kFlvTagHeaderBytes) {
        const auto *tag = reinterpret_cast<const unsigned char *>(m_buffer.constData() + offset);
        const quint8 tagType = tag[0];
        const quint32 dataSize = readBE24(tag + 1);
        if (dataSize > kMaxFlvTagPayloadBytes) {
            m_hasError = true;
            m_buffer.clear();
            return;
        }

        const qsizetype totalTagBytes =
            kFlvTagHeaderBytes + static_cast<qsizetype>(dataSize) + kFlvPrevTagSizeBytes;
        if (m_buffer.size() - offset < totalTagBytes) {
            break;
        }

        const quint32 ts24 = readBE24(tag + 4);
        const quint32 tsExt = static_cast<quint32>(tag[7]);
        const quint32 timestampMs = (tsExt << 24) | ts24;

        const QByteArray payload = m_buffer.mid(
            offset + kFlvTagHeaderBytes,
            static_cast<qsizetype>(dataSize));

        offset += totalTagBytes;

        if (tagType == 0x08 || tagType == 0x09) {
            ++m_parsedTagCount;
            emit tagParsed(tagType, timestampMs, payload);
        }
        // 0x12 (script data / onMetaData) and other non-A/V tags are intentionally ignored.
    }

    if (offset > 0) {
        m_buffer.remove(0, offset);
    }
}

} // namespace LibreConnect
