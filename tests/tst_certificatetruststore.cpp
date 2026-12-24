#include "security/CertificateTrustStore.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

using remote::CertificateTrustStore;

namespace {

const QString fingerprintA = QStringLiteral(
    "03:0F:9B:D3:FB:1D:24:CC:6F:53:1F:8C:2E:51:4D:FA:81:54:AA:C1:74:D4:DF:7E:E0:EE:F7:61:6E:EB:57:27");
const QString fingerprintB = QStringLiteral(
    "13:0F:9B:D3:FB:1D:24:CC:6F:53:1F:8C:2E:51:4D:FA:81:54:AA:C1:74:D4:DF:7E:E0:EE:F7:61:6E:EB:57:27");

} // namespace

class CertificateTrustStoreTest final : public QObject {
    Q_OBJECT

private slots:
    void persistsAndMatchesCanonicalFingerprint();
    void isolatesMappedPortsAndHosts();
    void detectsChangesAndCanReplaceOrForget();
    void handlesBracketedIpv6Consistently();
};

void CertificateTrustStoreTest::persistsAndMatchesCanonicalFingerprint()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("trust.ini"));
    {
        QSettings settings(path, QSettings::IniFormat);
        CertificateTrustStore store(&settings);
        QCOMPARE(store.match(QStringLiteral("RDP.EXAMPLE.TEST"), 8888, fingerprintA),
                 CertificateTrustStore::Match::Unknown);
        QVERIFY(store.trust(QStringLiteral("RDP.EXAMPLE.TEST"), 8888, fingerprintA));
    }

    QSettings settings(path, QSettings::IniFormat);
    CertificateTrustStore reloaded(&settings);
    QCOMPARE(reloaded.match(QStringLiteral("rdp.example.test"), 8888,
                            fingerprintA.toLower().remove(QLatin1Char(':'))),
             CertificateTrustStore::Match::Trusted);
}

void CertificateTrustStoreTest::isolatesMappedPortsAndHosts()
{
    QTemporaryDir directory;
    QSettings settings(directory.filePath(QStringLiteral("trust.ini")), QSettings::IniFormat);
    CertificateTrustStore store(&settings);
    QVERIFY(store.trust(QStringLiteral("203.0.113.10"), 8888, fingerprintA));
    QCOMPARE(store.match(QStringLiteral("203.0.113.10"), 3389, fingerprintA),
             CertificateTrustStore::Match::Unknown);
    QCOMPARE(store.match(QStringLiteral("203.0.113.11"), 8888, fingerprintA),
             CertificateTrustStore::Match::Unknown);
}

void CertificateTrustStoreTest::detectsChangesAndCanReplaceOrForget()
{
    QTemporaryDir directory;
    QSettings settings(directory.filePath(QStringLiteral("trust.ini")), QSettings::IniFormat);
    CertificateTrustStore store(&settings);
    QVERIFY(store.trust(QStringLiteral("server.local"), 3389, fingerprintA));
    QCOMPARE(store.match(QStringLiteral("server.local"), 3389, fingerprintB),
             CertificateTrustStore::Match::Changed);
    QVERIFY(store.trust(QStringLiteral("server.local"), 3389, fingerprintB));
    QCOMPARE(store.match(QStringLiteral("server.local"), 3389, fingerprintB),
             CertificateTrustStore::Match::Trusted);
    QVERIFY(store.forget(QStringLiteral("server.local"), 3389));
    QCOMPARE(store.match(QStringLiteral("server.local"), 3389, fingerprintB),
             CertificateTrustStore::Match::Unknown);
}

void CertificateTrustStoreTest::handlesBracketedIpv6Consistently()
{
    QTemporaryDir directory;
    QSettings settings(directory.filePath(QStringLiteral("trust.ini")), QSettings::IniFormat);
    CertificateTrustStore store(&settings);
    QVERIFY(store.trust(QStringLiteral("[2001:DB8::42]"), 3391, fingerprintA));
    QCOMPARE(store.match(QStringLiteral("2001:db8::42"), 3391, fingerprintA),
             CertificateTrustStore::Match::Trusted);
}

QTEST_GUILESS_MAIN(CertificateTrustStoreTest)

#include "tst_certificatetruststore.moc"
