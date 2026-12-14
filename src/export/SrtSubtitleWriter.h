#pragma once

#include <QString>
#include <QVector>

#include "TimelineModels.h"

namespace LibreConnect {

QString formatSrtTime(double sec);

QString formatChatSrt(const QVector<ChatEntry> &messages, double totalDuration);

bool writeChatSrtFile(const QVector<ChatEntry> &messages,
                      double totalDuration,
                      const QString &srtPath);

} // namespace LibreConnect
