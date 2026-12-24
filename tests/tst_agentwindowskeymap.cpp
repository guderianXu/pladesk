#include "agent/AgentWindowsKeyMap.h"

#include <QtTest>

#include <iterator>

using namespace remote::agent;

class AgentWindowsKeyMapTest final : public QObject {
    Q_OBJECT
  private slots:
    void mapsPhysicalKeys_data();
    void mapsPhysicalKeys();
    void rejectsUnsupportedUsages();
};

void AgentWindowsKeyMapTest::mapsPhysicalKeys_data() {
    QTest::addColumn<quint16>("usage");
    QTest::addColumn<quint16>("scanCode");
    QTest::addColumn<bool>("extended");

    const auto row = [](const char *name, quint16 usage, quint16 scanCode, bool extended = false) {
        QTest::newRow(name) << usage << scanCode << extended;
    };
    row("a", 0x04, 0x1e);
    row("z", 0x1d, 0x2c);
    row("one", 0x1e, 0x02);
    row("zero", 0x27, 0x0b);
    row("return", 0x28, 0x1c);
    row("escape", 0x29, 0x01);
    row("backspace", 0x2a, 0x0e);
    row("tab", 0x2b, 0x0f);
    row("space", 0x2c, 0x39);
    row("minus", 0x2d, 0x0c);
    row("equals", 0x2e, 0x0d);
    row("left-bracket", 0x2f, 0x1a);
    row("right-bracket", 0x30, 0x1b);
    row("backslash", 0x31, 0x2b);
    row("non-us-hash", 0x32, 0x2b);
    row("semicolon", 0x33, 0x27);
    row("apostrophe", 0x34, 0x28);
    row("grave", 0x35, 0x29);
    row("comma", 0x36, 0x33);
    row("period", 0x37, 0x34);
    row("slash", 0x38, 0x35);
    row("caps-lock", 0x39, 0x3a);
    const quint16 functionScans[]{0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40,
                                  0x41, 0x42, 0x43, 0x44, 0x57, 0x58,
                                  0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
                                  0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x76};
    for (quint16 index = 0; index < std::size(functionScans); ++index) {
        const QByteArray name = "f" + QByteArray::number(index + 1);
        row(name.constData(), index < 12 ? 0x3a + index : 0x68 + index - 12,
            functionScans[index]);
    }
    row("print-screen", 0x46, 0x37, true);
    row("scroll-lock", 0x47, 0x46);
    row("insert", 0x49, 0x52, true);
    row("home", 0x4a, 0x47, true);
    row("page-up", 0x4b, 0x49, true);
    row("delete", 0x4c, 0x53, true);
    row("end", 0x4d, 0x4f, true);
    row("page-down", 0x4e, 0x51, true);
    row("right", 0x4f, 0x4d, true);
    row("left", 0x50, 0x4b, true);
    row("down", 0x51, 0x50, true);
    row("up", 0x52, 0x48, true);
    row("num-lock", 0x53, 0x45, true);
    row("keypad-divide", 0x54, 0x35, true);
    row("keypad-multiply", 0x55, 0x37);
    row("keypad-subtract", 0x56, 0x4a);
    row("keypad-add", 0x57, 0x4e);
    row("keypad-enter", 0x58, 0x1c, true);
    row("keypad-1", 0x59, 0x4f);
    row("keypad-2", 0x5a, 0x50);
    row("keypad-3", 0x5b, 0x51);
    row("keypad-4", 0x5c, 0x4b);
    row("keypad-5", 0x5d, 0x4c);
    row("keypad-6", 0x5e, 0x4d);
    row("keypad-7", 0x5f, 0x47);
    row("keypad-8", 0x60, 0x48);
    row("keypad-9", 0x61, 0x49);
    row("keypad-0", 0x62, 0x52);
    row("keypad-decimal", 0x63, 0x53);
    row("non-us-backslash", 0x64, 0x56);
    row("application", 0x65, 0x5d, true);
    row("keypad-equals", 0x67, 0x59);
    row("left-control", 0xe0, 0x1d);
    row("left-shift", 0xe1, 0x2a);
    row("left-alt", 0xe2, 0x38);
    row("left-windows", 0xe3, 0x5b, true);
    row("right-control", 0xe4, 0x1d, true);
    row("right-shift", 0xe5, 0x36);
    row("right-alt", 0xe6, 0x38, true);
    row("right-windows", 0xe7, 0x5c, true);
}

void AgentWindowsKeyMapTest::mapsPhysicalKeys() {
    QFETCH(quint16, usage);
    QFETCH(quint16, scanCode);
    QFETCH(bool, extended);

    const auto press = AgentWindowsKeyMap::keyInput(usage, false);
    const auto release = AgentWindowsKeyMap::keyInput(usage, true);
    QVERIFY(press.has_value());
    QVERIFY(release.has_value());
    QCOMPARE(press->scanCode, scanCode);
    QCOMPARE(press->extended, extended);
    QVERIFY(!press->keyUp);
    QCOMPARE(release->scanCode, press->scanCode);
    QCOMPARE(release->extended, press->extended);
    QVERIFY(release->keyUp);
}

void AgentWindowsKeyMapTest::rejectsUnsupportedUsages() {
    // Error usages, E1 Pause, unsupported keys and out-of-page values must not
    // become unrelated keys or truncate into a supported low-byte usage.
    for (const quint16 usage : {0x00, 0x01, 0x02, 0x03, 0x48, 0x66, 0x74, 0xff, 0x104, 0xffff}) {
        QVERIFY(!AgentWindowsKeyMap::keyInput(usage, false));
        QVERIFY(!AgentWindowsKeyMap::keyInput(usage, true));
    }
}

QTEST_APPLESS_MAIN(AgentWindowsKeyMapTest)
#include "tst_agentwindowskeymap.moc"
