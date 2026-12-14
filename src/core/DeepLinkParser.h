#pragma once

#include <QString>

struct ParsedDeepLink
{
    bool valid = false;
    bool isDeepLinkScheme = false;
    bool useHttps = true;
    int port = -1;
    QString scheme;
    QString host;
    QString originUrl;
    QString roomUrl;
    QString sessionToken;
    QString guestName;
    QString errorMessage;
};

class DeepLinkParser
{
public:
    static bool isConnectDeepLink(const QString &raw);
    static bool isSupportedUrlInput(const QString &raw);
    static ParsedDeepLink parse(const QString &raw);
    static bool isValidHost(const QString &host);
    static bool isValidSessionToken(const QString &token);
};
