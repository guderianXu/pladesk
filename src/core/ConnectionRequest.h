#pragma once

#include <QString>

namespace remote {

struct ConnectionRequest {
    QString host;
    quint16 port = 3389;
    QString username;
    QString password;
    QString domain;
    quint32 width = 1600;
    quint32 height = 900;
    quint32 desktopScaleFactor = 100;

    // Splits host:port and [IPv6]:port forms. A separate port remains the fallback.
    void normalizeEndpoint();
    [[nodiscard]] QString validationError() const;
    [[nodiscard]] bool isValid() const { return validationError().isEmpty(); }
};

} // namespace remote
