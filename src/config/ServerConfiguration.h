#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

namespace remote::config {

struct ServerConfiguration {
    QUrl origin;
    QByteArray caCertificatePem;
    QString expectedServerId;
    QByteArray updateSigningPublicKey;
    QString sourcePath;
};

class ServerConfigurationLoader final {
  public:
    [[nodiscard]] static bool load(ServerConfiguration *configuration, QString *error = nullptr,
                                   const QString &explicitPath = {});
    [[nodiscard]] static bool installUserConfiguration(const QString &sourcePath,
                                                       QString *installedPath = nullptr,
                                                       QString *error = nullptr);
    [[nodiscard]] static QString userConfigurationPath();

  private:
    [[nodiscard]] static bool loadFile(const QString &path,
                                       ServerConfiguration *configuration, QString *error);
};

} // namespace remote::config
