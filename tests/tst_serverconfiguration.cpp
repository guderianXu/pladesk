#include "config/ServerConfiguration.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using remote::config::ServerConfiguration;
using remote::config::ServerConfigurationLoader;

class ServerConfigurationTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void cleanupTestCase();
    void loadsStrictExternalBundle();
    void rejectsUnsafeOrUntrustedInput();
    void legacyUserBundleInheritsMatchingPackagedReleaseKey();
    void installsNormalizedUserBundle();
};

void ServerConfigurationTest::initTestCase() {
    QCoreApplication::setOrganizationName(QStringLiteral("RemoteTests"));
    QCoreApplication::setApplicationName(QStringLiteral("ServerConfiguration"));
    QStandardPaths::setTestModeEnabled(true);
    QDir(QFileInfo(ServerConfigurationLoader::userConfigurationPath()).absolutePath())
        .removeRecursively();
}

void ServerConfigurationTest::cleanupTestCase() {
    QDir(QFileInfo(ServerConfigurationLoader::userConfigurationPath()).absolutePath())
        .removeRecursively();
}

static QString writeBundle(QTemporaryDir &directory, const QString &origin,
                           const QString &caFile = QStringLiteral("ca.pem"),
                           const QString &serverId = QString(64, QLatin1Char('a')),
                           const QString &updateKey = QString(64, QLatin1Char('b'))) {
    const QString certificatePath = directory.filePath(QStringLiteral("ca.pem"));
    if (!QFileInfo::exists(certificatePath) &&
        !QFile::copy(QStringLiteral(REMOTE_TEST_CA_PATH), certificatePath))
        return {};
    QJsonObject object{{QStringLiteral("schemaVersion"), updateKey.isNull() ? 1 : 2},
                       {QStringLiteral("origin"), origin},
                       {QStringLiteral("caFile"), caFile}};
    if (!serverId.isNull())
        object.insert(QStringLiteral("serverId"), serverId);
    if (!updateKey.isNull())
        object.insert(QStringLiteral("updateSigningPublicKey"), updateKey);
    const QString path = directory.filePath(QStringLiteral("remote-server.json"));
    QFile output(path);
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(QJsonDocument(object).toJson()) < 1)
        return {};
    return path;
}

void ServerConfigurationTest::loadsStrictExternalBundle() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeBundle(directory, QStringLiteral("https://remote.example"));
    QVERIFY(!path.isEmpty());
    ServerConfiguration configuration;
    QString error;
    QVERIFY2(ServerConfigurationLoader::load(&configuration, &error, path),
             qPrintable(error));
    QCOMPARE(configuration.origin, QUrl(QStringLiteral("https://remote.example")));
    QCOMPARE(configuration.expectedServerId, QString(64, QLatin1Char('a')));
    QCOMPARE(configuration.updateSigningPublicKey, QByteArray(32, char(0xbb)));
    QVERIFY(!configuration.caCertificatePem.isEmpty());
    QCOMPARE(configuration.sourcePath, path);
}

void ServerConfigurationTest::rejectsUnsafeOrUntrustedInput() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ServerConfiguration configuration;
    QString error;
    QString path = writeBundle(directory, QStringLiteral("http://remote.example"));
    QVERIFY(!path.isEmpty());
    QVERIFY(!ServerConfigurationLoader::load(&configuration, &error, path));

    QFile::remove(path);
    path = writeBundle(directory, QStringLiteral("https://remote.example"),
                       QStringLiteral("ca.pem"), QString(64, QLatin1Char('a')),
                       QStringLiteral("bad-key"));
    QVERIFY(!path.isEmpty());
    QVERIFY(!ServerConfigurationLoader::load(&configuration, &error, path));
    QVERIFY(!error.isEmpty());

    QFile::remove(path);
    path = writeBundle(directory, QStringLiteral("https://remote.example"),
                       QStringLiteral("../ca.pem"));
    QVERIFY(!path.isEmpty());
    QVERIFY(!ServerConfigurationLoader::load(&configuration, &error, path));

    QFile certificate(directory.filePath(QStringLiteral("ca.pem")));
    QVERIFY(certificate.open(QIODevice::WriteOnly | QIODevice::Truncate));
    certificate.write("not a certificate");
    certificate.close();
    QFile::remove(path);
    path = writeBundle(directory, QStringLiteral("https://remote.example"));
    QVERIFY(!path.isEmpty());
    QVERIFY(!ServerConfigurationLoader::load(&configuration, &error, path));
}

void ServerConfigurationTest::installsNormalizedUserBundle() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeBundle(directory, QStringLiteral("https://new.example"));
    QString installed;
    QString error;
    QVERIFY2(ServerConfigurationLoader::installUserConfiguration(path, &installed, &error),
             qPrintable(error));
    QCOMPARE(installed, ServerConfigurationLoader::userConfigurationPath());

    ServerConfiguration configuration;
    QVERIFY2(ServerConfigurationLoader::load(&configuration, &error), qPrintable(error));
    QCOMPARE(configuration.origin, QUrl(QStringLiteral("https://new.example")));
    QCOMPARE(configuration.expectedServerId, QString(64, QLatin1Char('a')));
    QCOMPARE(configuration.updateSigningPublicKey, QByteArray(32, char(0xbb)));
    QVERIFY(configuration.sourcePath == installed);
}

void ServerConfigurationTest::legacyUserBundleInheritsMatchingPackagedReleaseKey() {
    QDir(QFileInfo(ServerConfigurationLoader::userConfigurationPath()).absolutePath())
        .removeRecursively();
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ServerConfiguration packaged;
    QString loadError;
    const QString bundle = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("remote-server.json"));
    QVERIFY2(ServerConfigurationLoader::load(&packaged, &loadError, bundle), qPrintable(loadError));
    QCOMPARE(packaged.updateSigningPublicKey.size(), 32);
    const QString path =
        writeBundle(directory, packaged.origin.toString(),
                    QStringLiteral("ca.pem"), QString{}, QString{});
    QVERIFY(!path.isEmpty());
    QString installed;
    QString error;
    QVERIFY2(ServerConfigurationLoader::installUserConfiguration(path, &installed, &error),
             qPrintable(error));

    ServerConfiguration configuration;
    QVERIFY2(ServerConfigurationLoader::load(&configuration, &error), qPrintable(error));
    QCOMPARE(configuration.sourcePath, installed);
    QCOMPARE(configuration.updateSigningPublicKey, packaged.updateSigningPublicKey);

    QDir(QFileInfo(ServerConfigurationLoader::userConfigurationPath()).absolutePath())
        .removeRecursively();
}

QTEST_MAIN(ServerConfigurationTest)
#include "tst_serverconfiguration.moc"
