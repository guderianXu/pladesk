#include "core/NetworkQualityMonitor.h"

#include <QTest>

namespace remote {

class NetworkQualityMonitorTest final : public QObject {
    Q_OBJECT
private slots:
    void requiresConsecutiveBadSamples();
    void distinguishesSevereConditions();
    void recoveryUsesHysteresis();
};

void NetworkQualityMonitorTest::requiresConsecutiveBadSamples()
{
    NetworkQualityMonitor monitor;
    QVERIFY(!monitor.addSample({220, 8000}));
    QCOMPARE(monitor.level(), NetworkQualityMonitor::Level::Stable);
    QVERIFY(monitor.addSample({220, 8000}));
    QCOMPARE(monitor.level(), NetworkQualityMonitor::Level::Degraded);
}

void NetworkQualityMonitorTest::distinguishesSevereConditions()
{
    NetworkQualityMonitor monitor;
    QVERIFY(!monitor.addSample({420, 12000}));
    QVERIFY(monitor.addSample({400, 12000}));
    QCOMPARE(monitor.level(), NetworkQualityMonitor::Level::QualityReduced);
}

void NetworkQualityMonitorTest::recoveryUsesHysteresis()
{
    NetworkQualityMonitor monitor;
    QVERIFY(!monitor.addSample({0, 1200}));
    QVERIFY(monitor.addSample({0, 1200}));
    QCOMPARE(monitor.level(), NetworkQualityMonitor::Level::QualityReduced);
    QVERIFY(!monitor.addSample({80, 12000}));
    QVERIFY(!monitor.addSample({80, 12000}));
    QVERIFY(monitor.addSample({80, 12000}));
    QCOMPARE(monitor.level(), NetworkQualityMonitor::Level::Stable);
}

} // namespace remote

QTEST_GUILESS_MAIN(remote::NetworkQualityMonitorTest)
#include "tst_networkqualitymonitor.moc"
