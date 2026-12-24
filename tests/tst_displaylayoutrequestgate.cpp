#include "rdp/DisplayLayoutRequestGate.h"

#include <QtTest/QTest>

namespace remote {

class DisplayLayoutRequestGateTest final : public QObject {
    Q_OBJECT

private slots:
    void capabilitiesDoNotResendInitialLayout();
    void repeatedCapabilitiesDoNotResendRequest();
    void serverClampDoesNotCreateRetryLoop();
    void aNewUserTargetCanBeSent();
    void pendingRequestCanResumeAfterTransportReset();
};

void DisplayLayoutRequestGateTest::capabilitiesDoNotResendInitialLayout()
{
    DisplayLayoutRequestGate gate;
    gate.initialize({1920, 1080, 100});
    QVERIFY(!gate.shouldTransmit());
}

void DisplayLayoutRequestGateTest::repeatedCapabilitiesDoNotResendRequest()
{
    DisplayLayoutRequestGate gate;
    gate.initialize({1920, 1080, 100});
    gate.request({2560, 1440, 150});
    QVERIFY(gate.shouldTransmit());
    gate.markTransmitted();
    QVERIFY(!gate.shouldTransmit());
    QVERIFY(!gate.shouldTransmit());
}

void DisplayLayoutRequestGateTest::serverClampDoesNotCreateRetryLoop()
{
    DisplayLayoutRequestGate gate;
    gate.initialize({1920, 1080, 100});
    gate.request({3840, 2160, 200});
    gate.markTransmitted();
    gate.markApplied({2560, 1440, 200});
    QVERIFY(!gate.shouldTransmit());
}

void DisplayLayoutRequestGateTest::aNewUserTargetCanBeSent()
{
    DisplayLayoutRequestGate gate;
    gate.initialize({1920, 1080, 100});
    gate.request({2560, 1440, 150});
    gate.markTransmitted();
    gate.markApplied({2560, 1440, 150});
    gate.request({1920, 1080, 125});
    QVERIFY(gate.shouldTransmit());
}

void DisplayLayoutRequestGateTest::pendingRequestCanResumeAfterTransportReset()
{
    DisplayLayoutRequestGate gate;
    gate.initialize({1920, 1080, 100});
    gate.request({2560, 1440, 150});
    gate.markTransmitted();
    gate.resetTransport();
    QVERIFY(gate.shouldTransmit());
}

} // namespace remote

QTEST_GUILESS_MAIN(remote::DisplayLayoutRequestGateTest)

#include "tst_displaylayoutrequestgate.moc"
