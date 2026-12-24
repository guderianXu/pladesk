#include "update/UpdateManifest.h"

#include "AgentCrypto.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QVersionNumber>

#include <exception>

namespace remote::update {

namespace {
constexpr qsizetype MaximumManifestBytes = 64 * 1024;
const QRegularExpression VersionPattern(QStringLiteral(R"(^[0-9]+\.[0-9]+\.[0-9]+$)"));
const QRegularExpression RuntimePattern(QStringLiteral(R"(^[A-Za-z0-9._-]{1,80}$)"));
const QRegularExpression ExecutableArtifactPattern(
    QStringLiteral(R"(^/updates/windows-x64/remote-[0-9]+\.[0-9]+\.[0-9]+\.exe$)"));
const QRegularExpression RuntimeArtifactPattern(
    QStringLiteral(R"(^/updates/windows-x64/remote-runtime-[0-9]+\.[0-9]+\.[0-9]+\.zip$)"));
const QRegularExpression InstallerArtifactPattern(
    QStringLiteral(R"(^/updates/windows-x64/PlaDesk-Setup-[0-9]+\.[0-9]+\.[0-9]+\.exe$)"));
const QRegularExpression HashPattern(QStringLiteral(R"(^[0-9a-f]{64}$)"));
const QRegularExpression PayloadPattern(QStringLiteral(R"(^[0-9a-f]+$)"));
const QRegularExpression SignaturePattern(QStringLiteral(R"(^[0-9a-f]{128}$)"));

bool hasOnlyKeys(const QJsonObject &object, const QSet<QString> &allowed) {
    for (auto iterator = object.constBegin(); iterator != object.constEnd(); ++iterator) {
        if (!allowed.contains(iterator.key()))
            return false;
    }
    return true;
}
} // namespace

bool parseUpdateManifest(const QByteArray &json, UpdateManifest *manifest, QString *error) {
    if (!manifest) {
        if (error)
            *error = QStringLiteral("缺少更新清单输出对象。");
        return false;
    }
    if (json.isEmpty() || json.size() > MaximumManifestBytes) {
        if (error)
            *error = QStringLiteral("更新清单大小无效。");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("更新清单不是有效的 JSON。");
        return false;
    }
    const QJsonObject object = document.object();
    const QString version = object.value(QStringLiteral("version")).toString();
    const QString runtimeAbi = object.value(QStringLiteral("runtimeAbi")).toString();
    const QString artifactPath = object.value(QStringLiteral("artifactPath")).toString();
    const QString notes = object.value(QStringLiteral("notes")).toString();
    const QString sha256 = object.value(QStringLiteral("sha256")).toString().toLower();
    const qint64 size = object.value(QStringLiteral("size")).toVariant().toLongLong();
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
    const QString artifactKind = object.value(QStringLiteral("artifactKind")).toString();
    const bool executableArtifact = schemaVersion == 1 && artifactKind.isEmpty() &&
                                    ExecutableArtifactPattern.match(artifactPath).hasMatch();
    const bool runtimeArtifact = schemaVersion == 2 &&
                                 artifactKind == QStringLiteral("runtime-zip") &&
                                 RuntimeArtifactPattern.match(artifactPath).hasMatch();
    const bool installerArtifact = schemaVersion == 3 &&
                                   artifactKind == QStringLiteral("installer-exe") &&
                                   InstallerArtifactPattern.match(artifactPath).hasMatch();
    if ((!executableArtifact && !runtimeArtifact && !installerArtifact) ||
        object.value(QStringLiteral("platform")).toString() != QStringLiteral("windows") ||
        object.value(QStringLiteral("architecture")).toString() != QStringLiteral("x86_64") ||
        !VersionPattern.match(version).hasMatch() || !RuntimePattern.match(runtimeAbi).hasMatch() ||
        !HashPattern.match(sha256).hasMatch() || size < 64 * 1024 || size > 1024LL * 1024 * 1024 ||
        notes.size() > 2000) {
        if (error)
            *error = QStringLiteral("更新清单字段校验失败。");
        return false;
    }
    *manifest = {version,
                 runtimeAbi,
                 artifactPath,
                 notes,
                 sha256.toLatin1(),
                 size,
                 installerArtifact
                     ? UpdateManifest::ArtifactKind::Installer
                     : (runtimeArtifact ? UpdateManifest::ArtifactKind::RuntimeArchive
                                        : UpdateManifest::ArtifactKind::Executable)};
    return true;
}

bool parseSignedUpdateManifest(const QByteArray &json, const QByteArray &ed25519PublicKey,
                               UpdateManifest *manifest, QString *error) {
    if (!manifest || ed25519PublicKey.size() != 32 || json.isEmpty() ||
        json.size() > MaximumManifestBytes) {
        if (error)
            *error = QStringLiteral("更新签名配置或清单大小无效。");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("签名更新清单不是有效的 JSON。");
        return false;
    }
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("signatureAlgorithm"),
        QStringLiteral("signedPayload"), QStringLiteral("signature")};
    const QString payloadHex = object.value(QStringLiteral("signedPayload")).toString().toLower();
    const QString signatureHex = object.value(QStringLiteral("signature")).toString().toLower();
    if (object.value(QStringLiteral("schemaVersion")).toInt(-1) != 4 ||
        object.value(QStringLiteral("signatureAlgorithm")).toString() !=
            QStringLiteral("Ed25519") ||
        !hasOnlyKeys(object, allowed) || payloadHex.size() < 2 ||
        payloadHex.size() > MaximumManifestBytes * 2 ||
        !PayloadPattern.match(payloadHex).hasMatch() || (payloadHex.size() % 2) != 0 ||
        !SignaturePattern.match(signatureHex).hasMatch()) {
        if (error)
            *error = QStringLiteral("签名更新清单字段校验失败。");
        return false;
    }
    const QByteArray payload = QByteArray::fromHex(payloadHex.toLatin1());
    const QByteArray signature = QByteArray::fromHex(signatureHex.toLatin1());
    try {
        const auto key = std::span<const unsigned char>(
            reinterpret_cast<const unsigned char *>(ed25519PublicKey.constData()),
            static_cast<std::size_t>(ed25519PublicKey.size()));
        const auto message = std::span<const unsigned char>(
            reinterpret_cast<const unsigned char *>(payload.constData()),
            static_cast<std::size_t>(payload.size()));
        const auto proof = std::span<const unsigned char>(
            reinterpret_cast<const unsigned char *>(signature.constData()),
            static_cast<std::size_t>(signature.size()));
        if (!remote::agent::verifyEd25519(key, message, proof)) {
            if (error)
                *error = QStringLiteral("更新清单签名验证失败。");
            return false;
        }
    } catch (const std::exception &) {
        if (error)
            *error = QStringLiteral("无法验证更新清单签名。");
        return false;
    }
    if (!parseUpdateManifest(payload, manifest, error))
        return false;
    if (manifest->artifactKind != UpdateManifest::ArtifactKind::Installer) {
        if (error)
            *error = QStringLiteral("签名更新清单必须发布完整安装包。");
        *manifest = {};
        return false;
    }
    return true;
}

bool isNewerVersion(const QStringView candidate, const QStringView current) {
    if (!VersionPattern.match(candidate.toString()).hasMatch() ||
        !VersionPattern.match(current.toString()).hasMatch())
        return false;
    return QVersionNumber::compare(QVersionNumber::fromString(candidate),
                                   QVersionNumber::fromString(current)) > 0;
}

} // namespace remote::update
