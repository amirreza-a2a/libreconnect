#pragma once

#include <QByteArray>
#include <QObject>
#include <QtGlobal>

#include <cstdint>

namespace LibreConnect {

class LiveFlvTagReader : public QObject
{
    Q_OBJECT

public:
    explicit LiveFlvTagReader(QObject *parent = nullptr);

    void reset();
    void feed(const QByteArray &chunk);

    bool headerSkipped() const { return m_headerSkipped; }
    bool hasError() const { return m_hasError; }
    qint64 parsedTagCount() const { return m_parsedTagCount; }
    qsizetype bufferedBytes() const { return m_buffer.size(); }

signals:
    void tagParsed(quint8 tagType, quint32 timestampMs, const QByteArray &payload);

private:
    QByteArray m_buffer;
    bool m_headerSkipped = false;
    bool m_hasError = false;
    qint64 m_parsedTagCount = 0;
};

} // namespace LibreConnect
