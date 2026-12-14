#include "ChatModel.h"

#include <algorithm>
#include <cmath>

ChatModel::ChatModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int ChatModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_messages.size());
}

QVariant ChatModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_messages.size()) {
        return {};
    }

    const auto &msg = m_messages.at(index.row());
    switch (role) {
    case TimeSecRole:
        return msg.recordingTimeSec;
    case FormattedTimeRole:
        return formatTimestamp(msg.recordingTimeSec);
    case SenderRole:
        return msg.sender;
    case TextRole:
        return msg.text;
    case IsPastRole:
        return msg.recordingTimeSec <= m_currentRecordingTimeSec + 0.5;
    default:
        return {};
    }
}

QHash<int, QByteArray> ChatModel::roleNames() const
{
    static const QHash<int, QByteArray> roles{
        {TimeSecRole, "timeSec"},
        {FormattedTimeRole, "formattedTime"},
        {SenderRole, "sender"},
        {TextRole, "text"},
        {IsPastRole, "isPast"}
    };
    return roles;
}

void ChatModel::setMessages(QVector<LibreConnect::ChatEntry> messages)
{
    const auto byTime = [](const LibreConnect::ChatEntry &a, const LibreConnect::ChatEntry &b) {
        return a.recordingTimeSec < b.recordingTimeSec;
    };
    if (!std::is_sorted(messages.cbegin(), messages.cend(), byTime)) {
        std::stable_sort(messages.begin(), messages.end(), byTime);
    }

    beginResetModel();
    m_messages = std::move(messages);
    m_currentRecordingTimeSec = -1.0;
    m_activeIndex = -1;
    endResetModel();

    emit totalCountChanged();
    emit activeIndexChanged();
}

void ChatModel::clear()
{
    setMessages({});
}

void ChatModel::updatePlaybackRecordingTime(double recordingTimeSec)
{
    if (!std::isfinite(recordingTimeSec)) {
        return;
    }
    if (std::abs(recordingTimeSec - m_currentRecordingTimeSec) < 0.25) {
        return;
    }
    m_currentRecordingTimeSec = recordingTimeSec;

    // Binary search for the latest message at or before recordingTimeSec
    auto it = std::upper_bound(
        m_messages.cbegin(),
        m_messages.cend(),
        recordingTimeSec + 0.5,
        [](double t, const LibreConnect::ChatEntry &entry) {
            return t < entry.recordingTimeSec;
        });

    const int newActive = static_cast<int>(std::distance(m_messages.cbegin(), it)) - 1;
    if (newActive != m_activeIndex) {
        const int low = std::max(0, std::min(m_activeIndex, newActive));
        const int high = std::min(static_cast<int>(m_messages.size()) - 1, std::max(m_activeIndex, newActive));
        m_activeIndex = newActive;
        if (low <= high && !m_messages.isEmpty()) {
            emit dataChanged(index(low), index(high), {IsPastRole});
        }
        emit activeIndexChanged();
    }
}

QString ChatModel::formatTimestamp(double seconds)
{
    const int total = std::max(0, static_cast<int>(std::floor(seconds)));
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h, 2, 10, QLatin1Char('0'))
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}
