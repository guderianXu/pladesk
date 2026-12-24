#include "platform/WindowsVirtualDisplayProtocol.h"

#include <QtTest>

using namespace remote::platform;

class WindowsVirtualDisplayProtocolTest final : public QObject {
    Q_OBJECT
  private slots:
    void validatesBoundedModes();
    void validatesStrictCapabilities();
    void selectsHighestBoundedExactMode();
};

void WindowsVirtualDisplayProtocolTest::validatesBoundedModes() {
    QVERIFY(validWindowsVirtualDisplayMode({1920, 1080, 60, 100}));
    QVERIFY(validWindowsVirtualDisplayMode({3840, 2160, 120, 200}));
    QVERIFY(!validWindowsVirtualDisplayMode({0, 1080, 60, 100}));
    QVERIFY(!validWindowsVirtualDisplayMode({7681, 4320, 60, 100}));
    QVERIFY(!validWindowsVirtualDisplayMode({1920, 1080, 0, 100}));
    QVERIFY(!validWindowsVirtualDisplayMode({1920, 1080, 60, 400}));
}

void WindowsVirtualDisplayProtocolTest::validatesStrictCapabilities() {
    WindowsVirtualDisplayCapabilitiesWire value;
    value.magic = WindowsVirtualDisplayMagic;
    value.version = WindowsVirtualDisplayProtocolVersion;
    value.modeCount = 2;
    value.modes[0] = {1920, 1080, 60, 100};
    value.modes[1] = {2560, 1440, 60, 150};
    QVERIFY(validWindowsVirtualDisplayCapabilities(value));
    value.active = 1;
    value.activeMode = value.modes[1];
    QVERIFY(validWindowsVirtualDisplayCapabilities(value));
    value.version = 2;
    QVERIFY(!validWindowsVirtualDisplayCapabilities(value));
    value.version = WindowsVirtualDisplayProtocolVersion;
    value.modeCount = WindowsVirtualDisplayMaximumModes + 1;
    QVERIFY(!validWindowsVirtualDisplayCapabilities(value));
}

void WindowsVirtualDisplayProtocolTest::selectsHighestBoundedExactMode() {
    WindowsVirtualDisplayCapabilitiesWire value;
    value.magic = WindowsVirtualDisplayMagic;
    value.version = WindowsVirtualDisplayProtocolVersion;
    value.modeCount = 5;
    value.modes[0] = {1920, 1080, 60, 100};
    value.modes[1] = {2560, 1440, 60, 150};
    value.modes[2] = {2560, 1440, 120, 150};
    value.modes[3] = {2560, 1440, 30, 150};
    value.modes[4] = {3840, 2160, 60, 200};

    const auto sixty = selectWindowsVirtualDisplayMode(value, 2560, 1440, 150, 60);
    QVERIFY(sixty.has_value());
    QCOMPARE(sixty->refreshHz, 60U);
    const auto oneTwenty = selectWindowsVirtualDisplayMode(value, 2560, 1440, 150, 144);
    QVERIFY(oneTwenty.has_value());
    QCOMPARE(oneTwenty->refreshHz, 120U);
    QVERIFY(!selectWindowsVirtualDisplayMode(value, 2560, 1440, 100, 120));
    QVERIFY(!selectWindowsVirtualDisplayMode(value, 3840, 2160, 200, 30));
}

QTEST_GUILESS_MAIN(WindowsVirtualDisplayProtocolTest)
#include "tst_windowsvirtualdisplayprotocol.moc"
