#include "agent/AgentLinuxInputCodes.h"

#include <QTest>

#include <linux/input-event-codes.h>

using namespace remote::agent;

class AgentLinuxInputCodesTest final : public QObject {
    Q_OBJECT

  private slots:
    void mapsUsbHidKeys();
    void mapsPointerButtons();
};

void AgentLinuxInputCodesTest::mapsUsbHidKeys() {
    QCOMPARE(agentLinuxKeyCode(0x04), uint(KEY_A));
    QCOMPARE(agentLinuxKeyCode(0x1d), uint(KEY_Z));
    QCOMPARE(agentLinuxKeyCode(0x28), uint(KEY_ENTER));
    QCOMPARE(agentLinuxKeyCode(0xe3), uint(KEY_LEFTMETA));
    QCOMPARE(agentLinuxKeyCode(0xe7), uint(KEY_RIGHTMETA));
    QCOMPARE(agentLinuxKeyCode(0xffff), 0U);
}

void AgentLinuxInputCodesTest::mapsPointerButtons() {
    QCOMPARE(agentLinuxButtonCode(AgentPointerButton::Primary), uint(BTN_LEFT));
    QCOMPARE(agentLinuxButtonCode(AgentPointerButton::Middle), uint(BTN_MIDDLE));
    QCOMPARE(agentLinuxButtonCode(AgentPointerButton::Secondary), uint(BTN_RIGHT));
    QCOMPARE(agentLinuxButtonCode(AgentPointerButton::Back), uint(BTN_SIDE));
    QCOMPARE(agentLinuxButtonCode(AgentPointerButton::Forward), uint(BTN_EXTRA));
}

QTEST_MAIN(AgentLinuxInputCodesTest)

#include "tst_agentlinuxinputcodes.moc"
