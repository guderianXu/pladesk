#pragma once

#include <QByteArray>
#include <QString>

namespace remote::update {

struct UpdateManifest {
    enum class ArtifactKind { Executable, RuntimeArchive, Installer };

    QString version;
    QString runtimeAbi;
    QString artifactPath;
    QString notes;
    QByteArray sha256;
    qint64 size = 0;
    ArtifactKind artifactKind = ArtifactKind::Executable;
};

[[nodiscard]] bool parseUpdateManifest(const QByteArray &json, UpdateManifest *manifest,
                                       QString *error);
[[nodiscard]] bool parseSignedUpdateManifest(const QByteArray &json,
                                             const QByteArray &ed25519PublicKey,
                                             UpdateManifest *manifest, QString *error);
[[nodiscard]] bool isNewerVersion(QStringView candidate, QStringView current);

} // namespace remote::update
