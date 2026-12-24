#include "core/ConnectionRequest.h"

namespace remote {

void ConnectionRequest::normalizeEndpoint()
{
    host = host.trimmed();

    if (host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']'))) {
        host = host.sliced(1, host.size() - 2);
        return;
    }

    if (host.startsWith(QLatin1Char('['))) {
        const qsizetype bracket = host.indexOf(QStringLiteral("]:"));
        bool inlinePortOk = false;
        const int inlinePort = bracket > 0 ? host.sliced(bracket + 2).toInt(&inlinePortOk) : 0;
        if (inlinePortOk && inlinePort > 0 && inlinePort <= 65535) {
            host = host.sliced(1, bracket - 1);
            port = static_cast<quint16>(inlinePort);
        }
        return;
    }

    // An unbracketed IPv6 literal has multiple colons and no unambiguous port suffix.
    if (host.count(QLatin1Char(':')) != 1)
        return;

    const qsizetype separator = host.lastIndexOf(QLatin1Char(':'));
    bool inlinePortOk = false;
    const int inlinePort = host.sliced(separator + 1).toInt(&inlinePortOk);
    if (inlinePortOk && inlinePort > 0 && inlinePort <= 65535) {
        host.truncate(separator);
        port = static_cast<quint16>(inlinePort);
    }
}

QString ConnectionRequest::validationError() const
{
    if (host.trimmed().isEmpty())
        return QStringLiteral("请输入远端主机名或 IP 地址");
    if (host.contains(QLatin1Char(' ')))
        return QStringLiteral("主机地址不能包含空格");
    if (port == 0)
        return QStringLiteral("端口必须在 1 到 65535 之间");
    if (username.trimmed().isEmpty())
        return QStringLiteral("请输入用户名");
    if (width < 640 || height < 480)
        return QStringLiteral("远端分辨率不能低于 640 × 480");
    if (width > 8192 || height > 8192)
        return QStringLiteral("远端分辨率不能高于 8192 × 8192");
    if (desktopScaleFactor < 100 || desktopScaleFactor > 500)
        return QStringLiteral("远端显示缩放必须在 100% 到 500% 之间");
    return {};
}

} // namespace remote
