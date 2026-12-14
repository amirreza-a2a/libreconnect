#include "LiveRoomBootstrap.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QUrl>

namespace LibreConnect {

namespace {

QString firstCapture(const QString &text, const QString &pattern)
{
    const QRegularExpression re(pattern, QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(text);
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

QString unescapeJsString(QString s)
{
    s.replace(QStringLiteral("\\/"), QStringLiteral("/"));
    s.replace(QStringLiteral("\\u002F"), QStringLiteral("/"));
    s.replace(QStringLiteral("\\u002f"), QStringLiteral("/"));
    s.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return s;
}

} // namespace

QString LiveRoomBootstrap::defaultChromeUserAgent()
{
    return QStringLiteral(
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
        "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
}

LiveRoomBootstrapInfo LiveRoomBootstrap::parseHtmlBootstrap(const QString &htmlBody,
                                                            const QString &originUrl,
                                                            const QString &host)
{
    LiveRoomBootstrapInfo info;
    info.originUrl = originUrl;
    info.host = host.toLower();
    info.swfUrl = originUrl + QStringLiteral("/common/meetinghtml/index.html");

    if (htmlBody.isEmpty() || info.host.isEmpty()) {
        info.errorMessage = QCoreApplication::translate(
            "LiveRoomBootstrap",
            "پاسخ خالی از سرور کلاس دریافت شد.");
        return info;
    }

    // Check for login redirect / access denied indicators
    if (htmlBody.contains(QStringLiteral("/system/login"), Qt::CaseInsensitive)
        && !htmlBody.contains(QStringLiteral("meetingas3app"), Qt::CaseInsensitive)
        && !htmlBody.contains(QStringLiteral("ticket"), Qt::CaseInsensitive)) {
        info.errorMessage = QCoreApplication::translate(
            "LiveRoomBootstrap",
            "برای ورود نیتیو ابتدا یک‌بار در «نمای وب» وارد حساب کاربری خود روی این سرور شوید.");
        return info;
    }

    // 1. Extract ticket (JSON property or query string)
    QString ticket = firstCapture(htmlBody, QStringLiteral(R"(["']?ticket["']?\s*[:=]\s*["']([A-Za-z0-9_\-]{12,128})["'])"));
    if (ticket.isEmpty()) {
        ticket = firstCapture(htmlBody, QStringLiteral(R"([?&]ticket=([A-Za-z0-9_\-]{12,128}))"));
    }

    // 2. Extract RTMP / meetingas3app URL
    QString rtmpUrl = firstCapture(htmlBody, QStringLiteral(R"((rtmps?:\\/\\/[^"'\s<>]+meetingas3app[^"'\s<>]*))"));
    if (rtmpUrl.isEmpty()) {
        rtmpUrl = firstCapture(htmlBody, QStringLiteral(R"((rtmps?://[^"'\s<>]+meetingas3app[^"'\s<>]*))"));
    }
    rtmpUrl = unescapeJsString(rtmpUrl);

    // Extract accountId & roomScoId from rtmpUrl or inline JSON
    QString accountId;
    QString roomScoId;
    {
        const QRegularExpression re(QStringLiteral(R"(meetingas3app/(\d+)/(\d+))"));
        const QRegularExpressionMatch m = re.match(rtmpUrl);
        if (m.hasMatch()) {
            accountId = m.captured(1);
            roomScoId = m.captured(2);
        }
    }
    if (accountId.isEmpty()) {
        accountId = firstCapture(htmlBody, QStringLiteral(R"(["']?account[_-]?id["']?\s*[:=]\s*["']?(\d+)["']?)"));
    }
    if (roomScoId.isEmpty()) {
        roomScoId = firstCapture(htmlBody, QStringLiteral(R"(["']?(?:roomScoID|sco[_-]?id)["']?\s*[:=]\s*["']?(\d+)["']?)"));
    }

    if (rtmpUrl.isEmpty() && !accountId.isEmpty() && !roomScoId.isEmpty()) {
        rtmpUrl = QStringLiteral("rtmp://%1:1935/?rtmp://localhost:8506/meetingas3app/%2/%3/")
                      .arg(info.host, accountId, roomScoId);
    }

    // 3. Extract explicit WSS endpoint or default to standard Adobe Connect HTML5 port 1443
    QString wsUrl = firstCapture(htmlBody, QStringLiteral(R"((wss?:\\/\\/[^"'\s<>]+))"));
    if (wsUrl.isEmpty()) {
        wsUrl = firstCapture(htmlBody, QStringLiteral(R"((wss?://[^"'\s<>]+))"));
    }
    wsUrl = unescapeJsString(wsUrl);
    if (wsUrl.isEmpty()) {
        const QUrl origin(originUrl);
        const bool isHttps = origin.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0;
        wsUrl = QStringLiteral("%1://%2:%3/")
                    .arg(isHttps ? QStringLiteral("wss") : QStringLiteral("ws"),
                         info.host,
                         isHttps ? QStringLiteral("1443") : QStringLiteral("1935"));
    }

    // 4. Optional room title
    QString title = firstCapture(htmlBody, QStringLiteral(R"(<title[^>]*>([^<]{1,200})</title>)"));

    if (ticket.isEmpty() || rtmpUrl.isEmpty()) {
        info.errorMessage = QCoreApplication::translate(
            "LiveRoomBootstrap",
            "توکن ورود زنده (ticket) در HTML اولیه نبود — یک‌بار صفحهٔ کلاس را در «نمای وب» باز یا رفرش (↻) کنید تا بلیط زنده به‌طور خودکار ثبت شود.");
        return info;
    }

    info.valid = true;
    info.wsUrl = wsUrl;
    info.rtmpUrl = rtmpUrl;
    info.ticket = ticket;
    info.roomName = title;
    info.accountId = accountId;
    info.roomScoId = roomScoId;
    return info;
}

} // namespace LibreConnect
