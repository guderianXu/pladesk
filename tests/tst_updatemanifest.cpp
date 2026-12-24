#include "update/UpdateManifest.h"

#include "AgentCrypto.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

class UpdateManifestTest final : public QObject {
    Q_OBJECT
  private slots:
    void acceptsStrictManifest();
    void acceptsFullRuntimeManifest();
    void acceptsInstallerManifest();
    void acceptsAuthenticSignedInstaller();
    void rejectsTamperedSignedInstaller();
    void rejectsUntrustedArtifactPath();
    void rejectsInstallerWithWrongName();
    void comparesSemanticVersions();
};

namespace {
QByteArray installerPayload() {
    return R"({"schemaVersion":3,"platform":"windows","architecture":"x86_64","version":"0.8.1","runtimeAbi":"remote-win64-runtime-2026.09-host-v2","artifactKind":"installer-exe","artifactPath":"/updates/windows-x64/PlaDesk-Setup-0.8.1.exe","size":175000000,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","notes":"签名更新"})";
}

QByteArray signedManifest(const QByteArray &payload,
                          const std::vector<unsigned char> &privateKey) {
    const auto message = std::span<const unsigned char>(
        reinterpret_cast<const unsigned char *>(payload.constData()),
        static_cast<std::size_t>(payload.size()));
    const auto signature = remote::agent::signEd25519(privateKey, message);
    return QJsonDocument(QJsonObject{
                             {QStringLiteral("schemaVersion"), 4},
                             {QStringLiteral("signatureAlgorithm"), QStringLiteral("Ed25519")},
                             {QStringLiteral("signedPayload"),
                              QString::fromLatin1(payload.toHex())},
                             {QStringLiteral("signature"),
                              QString::fromLatin1(QByteArray(
                                  reinterpret_cast<const char *>(signature.data()),
                                  static_cast<qsizetype>(signature.size())).toHex())}})
        .toJson(QJsonDocument::Compact);
}

QByteArray bytes(const std::vector<unsigned char> &value) {
    return {reinterpret_cast<const char *>(value.data()),
            static_cast<qsizetype>(value.size())};
}
} // namespace

void UpdateManifestTest::acceptsStrictManifest() {
    const QByteArray json = R"({
          "schemaVersion":1,"platform":"windows","architecture":"x86_64",
          "version":"0.2.1","runtimeAbi":"remote-win64-runtime-2026.09",
          "artifactPath":"/updates/windows-x64/remote-0.2.1.exe",
          "size":1750000,
          "sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
          "notes":"稳定性更新"
        })";
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY(remote::update::parseUpdateManifest(json, &manifest, &error));
    QCOMPARE(manifest.version, QStringLiteral("0.2.1"));
    QCOMPARE(manifest.size, 1750000);
}

void UpdateManifestTest::acceptsFullRuntimeManifest() {
    const QByteArray json = R"({"schemaVersion":2,"platform":"windows","architecture":"x86_64",
          "version":"0.6.5","runtimeAbi":"remote-win64-runtime-2026.09-host-v2",
          "artifactKind":"runtime-zip",
          "artifactPath":"/updates/windows-x64/remote-runtime-0.6.5.zip",
          "size":175000000,
          "sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
          "notes":"完整运行时更新"})";
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY(remote::update::parseUpdateManifest(json, &manifest, &error));
    QCOMPARE(manifest.artifactKind, remote::update::UpdateManifest::ArtifactKind::RuntimeArchive);
}

void UpdateManifestTest::acceptsInstallerManifest() {
    const QByteArray json = R"({"schemaVersion":3,"platform":"windows","architecture":"x86_64",
          "version":"0.7.2","runtimeAbi":"remote-win64-runtime-2026.09-host-v2",
          "artifactKind":"installer-exe",
          "artifactPath":"/updates/windows-x64/PlaDesk-Setup-0.7.2.exe",
          "size":175000000,
          "sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
          "notes":"完整安装包更新"})";
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY(remote::update::parseUpdateManifest(json, &manifest, &error));
    QCOMPARE(manifest.artifactKind, remote::update::UpdateManifest::ArtifactKind::Installer);
}

void UpdateManifestTest::acceptsAuthenticSignedInstaller() {
    const auto key = remote::agent::generateEd25519KeyPair();
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY2(remote::update::parseSignedUpdateManifest(
                 signedManifest(installerPayload(), key.privateKey), bytes(key.publicKey),
                 &manifest, &error),
             qPrintable(error));
    QCOMPARE(manifest.version, QStringLiteral("0.8.1"));
    QCOMPARE(manifest.artifactKind, remote::update::UpdateManifest::ArtifactKind::Installer);
}

void UpdateManifestTest::rejectsTamperedSignedInstaller() {
    const auto key = remote::agent::generateEd25519KeyPair();
    QByteArray envelope = signedManifest(installerPayload(), key.privateKey);
    envelope.replace("0.8.1", "9.9.9"); // The value is hex-encoded, so this alone is inert.
    QJsonDocument document = QJsonDocument::fromJson(envelope);
    QJsonObject object = document.object();
    QByteArray payload = QByteArray::fromHex(
        object.value(QStringLiteral("signedPayload")).toString().toLatin1());
    payload.replace("0.8.1", "9.9.9");
    object.insert(QStringLiteral("signedPayload"), QString::fromLatin1(payload.toHex()));
    envelope = QJsonDocument(object).toJson(QJsonDocument::Compact);
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY(!remote::update::parseSignedUpdateManifest(envelope, bytes(key.publicKey),
                                                       &manifest, &error));
    QVERIFY(error.contains(QStringLiteral("签名")));
}

void UpdateManifestTest::rejectsUntrustedArtifactPath() {
    const QByteArray json = R"({
          "schemaVersion":1,"platform":"windows","architecture":"x86_64",
          "version":"0.2.1","runtimeAbi":"runtime-1",
          "artifactPath":"https://example.com/pladesk.exe","size":1750000,
          "sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        })";
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY(!remote::update::parseUpdateManifest(json, &manifest, &error));
}

void UpdateManifestTest::rejectsInstallerWithWrongName() {
    const QByteArray json = R"({"schemaVersion":3,"platform":"windows","architecture":"x86_64",
          "version":"0.7.2","runtimeAbi":"runtime-1","artifactKind":"installer-exe",
          "artifactPath":"/updates/windows-x64/PlaDesk-Setup-latest.exe","size":1750000,
          "sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"})";
    remote::update::UpdateManifest manifest;
    QString error;
    QVERIFY(!remote::update::parseUpdateManifest(json, &manifest, &error));
}

void UpdateManifestTest::comparesSemanticVersions() {
    QVERIFY(remote::update::isNewerVersion(u"0.2.1", u"0.2.0"));
    QVERIFY(remote::update::isNewerVersion(u"1.0.0", u"0.99.99"));
    QVERIFY(!remote::update::isNewerVersion(u"0.2.0", u"0.2.0"));
    QVERIFY(!remote::update::isNewerVersion(u"0.1.9", u"0.2.0"));
    QVERIFY(!remote::update::isNewerVersion(u"latest", u"0.2.0"));
}

QTEST_GUILESS_MAIN(UpdateManifestTest)
#include "tst_updatemanifest.moc"
