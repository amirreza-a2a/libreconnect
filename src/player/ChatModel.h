#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include "TimelineModels.h"

class ChatModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("ChatModel is owned by TimelineEngine")
    Q_PROPERTY(int totalCount READ totalCount NOTIFY totalCountChanged)
    Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeIndexChanged)

public:
    enum Roles {
        TimeSecRole = Qt::UserRole + 1,
        FormattedTimeRole,
        SenderRole,
        TextRole,
        IsPastRole
    };
    Q_ENUM(Roles)

    explicit ChatModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setMessages(QVector<LibreConnect::ChatEntry> messages);
    void clear();

    int totalCount() const { return static_cast<int>(m_messages.size()); }
    const QVector<LibreConnect::ChatEntry> &messages() const { return m_messages; }
    int activeIndex() const { return m_activeIndex; }

    Q_INVOKABLE void updatePlaybackRecordingTime(double recordingTimeSec);

signals:
    void totalCountChanged();
    void activeIndexChanged();

private:
    static QString formatTimestamp(double seconds);

    QVector<LibreConnect::ChatEntry> m_messages;
    double m_currentRecordingTimeSec = -1.0;
    int m_activeIndex = -1;
};
