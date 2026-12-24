#include "agent/AgentGamepadBackend.h"

#include <QtTest>

#include <algorithm>

using namespace remote::agent;

class AgentGamepadBackendTest final : public QObject {
    Q_OBJECT

  private slots:
    void nativeBackendReportsTruthfully();
    void linuxUinputEvdevLoopback();
};

void AgentGamepadBackendTest::nativeBackendReportsTruthfully() {
    const auto source = AgentGamepadSource::createNative();
    const auto sink = AgentGamepadSink::createNative();
    QVERIFY(source);
    QVERIFY(sink);
    QVERIFY(!source->info().name.isEmpty());
    QVERIFY(!sink->info().name.isEmpty());
    if (!sink->info().available)
        QVERIFY(!sink->info().error.isEmpty());
}

void AgentGamepadBackendTest::linuxUinputEvdevLoopback() {
#ifndef Q_OS_LINUX
    QSKIP("Linux uinput/evdev loopback test");
#else
    auto sink = AgentGamepadSink::createNative();
    if (!sink->info().available)
        QSKIP(qPrintable(sink->info().error));

    AgentGamepadState state;
    state.slot = 0;
    state.connected = true;
    state.buttons = 0x1000U | 0x0100U;
    state.leftTrigger = 91;
    state.rightTrigger = 203;
    state.leftX = -12000;
    state.leftY = 21000;
    state.rightX = 7000;
    state.rightY = -9000;
    QString error;
    QVERIFY2(sink->apply(state, &error), qPrintable(error));
    QTest::qWait(150);
    // A newly created uinput device becomes visible asynchronously. Production
    // repeats the latest state as a bounded keepalive; emulate that second report.
    QVERIFY2(sink->apply(state, &error), qPrintable(error));
    QTest::qWait(30);

    auto source = AgentGamepadSource::createNative();
    if (!source->info().available)
        QSKIP(qPrintable(source->info().error));
    bool matched = false;
    for (int attempt = 0; attempt < 20 && !matched; ++attempt) {
        const auto states = source->poll();
        matched = std::any_of(states.cbegin(), states.cend(), [](const auto &candidate) {
            return candidate && candidate->connected &&
                   (candidate->buttons & (0x1000U | 0x0100U)) == (0x1000U | 0x0100U) &&
                   candidate->leftTrigger >= 88 && candidate->leftTrigger <= 94 &&
                   candidate->rightTrigger >= 200 && candidate->rightTrigger <= 206;
        });
        if (!matched)
            QTest::qWait(20);
    }
    sink->releaseAll();
    QVERIFY2(matched, "uinput state was not observed through evdev");
#endif
}

QTEST_MAIN(AgentGamepadBackendTest)
#include "tst_agentgamepadbackend.moc"
