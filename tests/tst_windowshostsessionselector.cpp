#include "host/WindowsHostSessionSelector.h"

#include <QtTest>

class WindowsHostSessionSelectorTest : public QObject {
    Q_OBJECT

  private slots:
    void prefersActiveRdpOverConsole();
    void honorsMostRecentActiveEvent();
    void rejectsInactiveAndZeroSessions();
};

void WindowsHostSessionSelectorTest::prefersActiveRdpOverConsole() {
    const std::vector<remote::host::WindowsHostSessionCandidate> sessions{
        {1, true, false}, {3, true, true}, {2, false, true}};
    QCOMPARE(remote::host::WindowsHostSessionSelector::select(sessions),
             std::optional<std::uint32_t>{3});
}

void WindowsHostSessionSelectorTest::honorsMostRecentActiveEvent() {
    const std::vector<remote::host::WindowsHostSessionCandidate> sessions{
        {1, true, false}, {3, true, true}, {7, true, true}};
    QCOMPARE(remote::host::WindowsHostSessionSelector::select(sessions, 3),
             std::optional<std::uint32_t>{3});
    QCOMPARE(remote::host::WindowsHostSessionSelector::select(sessions, 99),
             std::optional<std::uint32_t>{7});
}

void WindowsHostSessionSelectorTest::rejectsInactiveAndZeroSessions() {
    const std::vector<remote::host::WindowsHostSessionCandidate> sessions{{0, true, false},
                                                                          {4, false, true}};
    QVERIFY(!remote::host::WindowsHostSessionSelector::select(sessions));
}

QTEST_MAIN(WindowsHostSessionSelectorTest)
#include "tst_windowshostsessionselector.moc"
