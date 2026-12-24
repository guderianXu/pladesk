#include "rdp/RdpInputFocus.h"

#include <QTest>

namespace {

rdpInput *lastInput = nullptr;
UINT16 lastToggleStates = 0;
int sendCount = 0;
BOOL senderResult = TRUE;

BOOL fakeFocusSender(rdpInput *input, const UINT16 toggleStates)
{
    lastInput = input;
    lastToggleStates = toggleStates;
    ++sendCount;
    return senderResult;
}

void resetFake()
{
    lastInput = nullptr;
    lastToggleStates = 0;
    sendCount = 0;
    senderResult = TRUE;
}

} // namespace

class RdpInputFocusTest final : public QObject {
    Q_OBJECT

private slots:
    void rejectsMissingInputOrSender();
    void forwardsEverySessionRestore();
    void propagatesTransportFailure();
};

void RdpInputFocusTest::rejectsMissingInputOrSender()
{
    resetFake();
    QVERIFY(!remote::restoreRdpInputFocusWith(nullptr, 0, &fakeFocusSender));

    rdpInput input{};
    QVERIFY(!remote::restoreRdpInputFocusWith(&input, 0, nullptr));
    QCOMPARE(sendCount, 0);
}

void RdpInputFocusTest::forwardsEverySessionRestore()
{
    resetFake();
    rdpInput input{};

    QVERIFY(remote::restoreRdpInputFocusWith(&input, KBD_SYNC_CAPS_LOCK,
                                             &fakeFocusSender));
    QVERIFY(remote::restoreRdpInputFocusWith(&input, 0, &fakeFocusSender));

    QCOMPARE(sendCount, 2);
    QCOMPARE(lastInput, &input);
    QCOMPARE(lastToggleStates, UINT16{0});
}

void RdpInputFocusTest::propagatesTransportFailure()
{
    resetFake();
    senderResult = FALSE;
    rdpInput input{};

    QVERIFY(!remote::restoreRdpInputFocusWith(&input, 0, &fakeFocusSender));
    QCOMPARE(sendCount, 1);
}

QTEST_GUILESS_MAIN(RdpInputFocusTest)

#include "tst_rdpinputfocus.moc"
