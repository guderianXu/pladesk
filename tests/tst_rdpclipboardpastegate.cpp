#include "rdp/RdpClipboardPasteGate.h"

#include <QTest>

namespace remote {

class RdpClipboardPasteGateTest final : public QObject {
    Q_OBJECT

  private slots:
    void waitsForClipboardAcknowledgement();
    void releasesOnDeadlineAndDoesNotHoldKeysForever();
    void ignoresPlainVAndCanResetOnReconnect();
};

void RdpClipboardPasteGateTest::waitsForClipboardAcknowledgement() {
    RdpClipboardPasteGate gate;
    const auto start = RdpClipboardPasteGate::TimePoint{};
    gate.noteKey(Qt::Key_Control, true, true, start);
    QVERIFY(!gate.waiting());
    gate.noteKey(Qt::Key_V, true, true, start);
    QVERIFY(gate.waiting());
    QVERIFY(!gate.releaseIfReady(true, start + std::chrono::milliseconds(100)));
    QVERIFY(gate.releaseIfReady(false, start + std::chrono::milliseconds(101)));
    QVERIFY(!gate.waiting());
}

void RdpClipboardPasteGateTest::releasesOnDeadlineAndDoesNotHoldKeysForever() {
    RdpClipboardPasteGate gate;
    const auto start = RdpClipboardPasteGate::TimePoint{};
    gate.noteKey(Qt::Key_Control, true, true, start);
    gate.noteKey(Qt::Key_V, true, true, start);
    gate.noteKey(Qt::Key_V, false, true, start);
    gate.noteKey(Qt::Key_Control, false, true, start);
    QVERIFY(!gate.releaseIfReady(true, start + RdpClipboardPasteGate::maximumWait -
                                           std::chrono::milliseconds(1)));
    QVERIFY(gate.releaseIfReady(true, start + RdpClipboardPasteGate::maximumWait));
    QVERIFY(!gate.waiting());
}

void RdpClipboardPasteGateTest::ignoresPlainVAndCanResetOnReconnect() {
    RdpClipboardPasteGate gate;
    const auto start = RdpClipboardPasteGate::TimePoint{};
    gate.noteKey(Qt::Key_V, true, true, start);
    QVERIFY(!gate.waiting());
    gate.noteKey(Qt::Key_Control, true, false, start);
    gate.noteKey(Qt::Key_V, true, false, start);
    QVERIFY(!gate.waiting());
    gate.noteKey(Qt::Key_V, true, true, start);
    QVERIFY(gate.waiting());
    gate.reset();
    QVERIFY(!gate.waiting());
    gate.noteKey(Qt::Key_V, true, true, start);
    QVERIFY(!gate.waiting());
}

} // namespace remote

QTEST_GUILESS_MAIN(remote::RdpClipboardPasteGateTest)

#include "tst_rdpclipboardpastegate.moc"
