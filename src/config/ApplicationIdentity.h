#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace remote::config {

// The GUI and unattended host must select the same settings and trust bundle.
// Keep existing installations in place so upgrades never copy credentials.
inline void setApplicationIdentity() {
    const auto select = [](const QString &name) {
        QCoreApplication::setOrganizationName(name);
        QCoreApplication::setApplicationName(name);
    };
    const auto configured = [] {
        const QDir root(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
        return !QSettings().allKeys().isEmpty() ||
               QFileInfo::exists(root.filePath(QStringLiteral("server.json")));
    };
    const auto name = QStringLiteral("PlaDesk");
    select(name);
    if (configured())
        return;
    select(QStringLiteral("Remote"));
    if (!configured())
        select(name);
}

} // namespace remote::config
