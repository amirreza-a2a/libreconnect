#pragma once

#include <QList>
#include <QNetworkCookie>
#include <QString>

namespace LibreConnect {

struct LiveRoomBootstrapInfo
{
    bool valid = false;
    QString originUrl;  // e.g. "https://vc2.shirazu.ac.ir"
    QString host;       // e.g. "vc2.shirazu.ac.ir"
    QString wsUrl;      // e.g. "wss://vc2.shirazu.ac.ir:1443/"
    QString rtmpUrl;    // e.g. "rtmp://vc2.shirazu.ac.ir:1935/?rtmp://localhost:8506/meetingas3app/7/53390544/"
    QString ticket;     // One-time meeting ticket from HTML5 bootstrap
    QString swfUrl;     // e.g. "https://vc2.shirazu.ac.ir/common/meetinghtml/index.html"
    QString roomName;
    QString accountId;
    QString roomScoId;
    QString errorMessage;
};

class LiveRoomBootstrap
{
public:
    // Pure parser: extracts ticket, rtmpUrl, wsUrl, accountId, roomScoId from Adobe Connect HTML5 page
    static LiveRoomBootstrapInfo parseHtmlBootstrap(const QString &htmlBody,
                                                    const QString &originUrl,
                                                    const QString &host,
                                                    const QString &finalUrl = QString());

    // Parses Adobe Connect swfParam / swfUrl query string (used by client.min.js parseSWFURL)
    static LiveRoomBootstrapInfo parseSwfParam(const QString &swfParamOrUrl,
                                               const QString &originUrl,
                                               const QString &host,
                                               const QString &roomName = QString());

    static QString defaultChromeUserAgent();
    static QString observerScriptSource();
};

} // namespace LibreConnect
