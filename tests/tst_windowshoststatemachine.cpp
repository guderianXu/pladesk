#include "host/WindowsHostStateMachine.h"

#include <QtTest>

class WindowsHostStateMachineTest : public QObject {
    Q_OBJECT

  private slots:
    void lockUnlockRebuildsSessionHostWhileServiceStaysOnline();
    void sessionSwitchAndLogoffCleanUpCorrectly();
    void disconnectedSessionRequiresActiveSessionRecovery();
    void inactiveConsoleLockDoesNotReplaceActiveRdp();
    void repeatedLockUnlockKeepsInteractiveHostAndRestoresSecureBridge();
};

void WindowsHostStateMachineTest::lockUnlockRebuildsSessionHostWhileServiceStaysOnline() {
    remote::host::WindowsHostStateMachine stateMachine;
    const auto initial = stateMachine.snapshot();
    QCOMPARE(initial.state, remote::host::WindowsHostSessionState::NoSession);
    QVERIFY(!initial.activeSessionId);
    QVERIFY(initial.serviceOnline);
    auto transition =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 4);
    QCOMPARE(transition.state, remote::host::WindowsHostSessionState::Interactive);
    QCOMPARE(transition.sessionHostAction, remote::host::WindowsHostSessionHostAction::Start);
    QVERIFY(transition.serviceOnline);

    transition = stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionLocked, 4);
    QCOMPARE(transition.state, remote::host::WindowsHostSessionState::Locked);
    QCOMPARE(transition.sessionHostAction, remote::host::WindowsHostSessionHostAction::None);
    QCOMPARE(transition.secureHostAction, remote::host::WindowsHostSessionHostAction::Start);
    QVERIFY(transition.serviceOnline);
    QVERIFY(!transition.sessionHostInteractive);
    QCOMPARE(transition.desktop, remote::host::WindowsHostDesktopKind::Winlogon);

    transition = stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionUnlocked, 4);
    QCOMPARE(transition.state, remote::host::WindowsHostSessionState::Interactive);
    QCOMPARE(transition.sessionHostAction, remote::host::WindowsHostSessionHostAction::None);
    QCOMPARE(transition.secureHostAction, remote::host::WindowsHostSessionHostAction::Stop);
    QCOMPARE(transition.desktop, remote::host::WindowsHostDesktopKind::Default);
}

void WindowsHostStateMachineTest::sessionSwitchAndLogoffCleanUpCorrectly() {
    remote::host::WindowsHostStateMachine stateMachine;
    const auto started =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 4);
    QCOMPARE(started.sessionHostAction, remote::host::WindowsHostSessionHostAction::Start);
    const auto switched =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 9);
    QCOMPARE(switched.state, remote::host::WindowsHostSessionState::Interactive);
    QCOMPARE(switched.activeSessionId, std::optional<std::uint32_t>{9});
    QCOMPARE(switched.sessionHostAction, remote::host::WindowsHostSessionHostAction::Rebuild);

    const auto loggedOff = stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionLogoff, 9);
    QCOMPARE(loggedOff.state, remote::host::WindowsHostSessionState::NoSession);
    QVERIFY(!loggedOff.activeSessionId);
    QCOMPARE(loggedOff.sessionHostAction, remote::host::WindowsHostSessionHostAction::Stop);
}

void WindowsHostStateMachineTest::disconnectedSessionRequiresActiveSessionRecovery() {
    remote::host::WindowsHostStateMachine stateMachine;
    const auto started =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 3);
    QCOMPARE(started.sessionHostAction, remote::host::WindowsHostSessionHostAction::Start);
    const auto disconnected =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionDisconnected, 3);
    QCOMPARE(disconnected.state, remote::host::WindowsHostSessionState::Disconnected);
    QCOMPARE(disconnected.sessionHostAction, remote::host::WindowsHostSessionHostAction::Stop);

    const auto recovered =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 3);
    QCOMPARE(recovered.state, remote::host::WindowsHostSessionState::Interactive);
    QCOMPARE(recovered.sessionHostAction, remote::host::WindowsHostSessionHostAction::Rebuild);
}

void WindowsHostStateMachineTest::inactiveConsoleLockDoesNotReplaceActiveRdp() {
    remote::host::WindowsHostStateMachine stateMachine;
    static_cast<void>(
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 1));
    const auto rdp = stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 4);
    QCOMPARE(rdp.activeSessionId, std::optional<std::uint32_t>{4});
    QCOMPARE(rdp.state, remote::host::WindowsHostSessionState::Interactive);

    const auto consoleLocked =
        stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionLocked, 1);
    QCOMPARE(consoleLocked.activeSessionId, std::optional<std::uint32_t>{4});
    QCOMPARE(consoleLocked.state, remote::host::WindowsHostSessionState::Interactive);
    QCOMPARE(consoleLocked.sessionHostAction, remote::host::WindowsHostSessionHostAction::None);
    QCOMPARE(consoleLocked.secureHostAction, remote::host::WindowsHostSessionHostAction::None);
}

void WindowsHostStateMachineTest::repeatedLockUnlockKeepsInteractiveHostAndRestoresSecureBridge() {
    remote::host::WindowsHostStateMachine stateMachine;
    static_cast<void>(
        stateMachine.apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, 7));

    for (int cycle = 0; cycle < 3; ++cycle) {
        const auto locked = stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionLocked, 7);
        QCOMPARE(locked.state, remote::host::WindowsHostSessionState::Locked);
        QCOMPARE(locked.sessionHostAction, remote::host::WindowsHostSessionHostAction::None);
        QCOMPARE(locked.secureHostAction, remote::host::WindowsHostSessionHostAction::Start);
        QCOMPARE(locked.desktop, remote::host::WindowsHostDesktopKind::Winlogon);

        const auto unlocked =
            stateMachine.apply(remote::host::WindowsHostWtsEvent::SessionUnlocked, 7);
        QCOMPARE(unlocked.state, remote::host::WindowsHostSessionState::Interactive);
        QCOMPARE(unlocked.sessionHostAction, remote::host::WindowsHostSessionHostAction::None);
        QCOMPARE(unlocked.secureHostAction, remote::host::WindowsHostSessionHostAction::Stop);
        QCOMPARE(unlocked.desktop, remote::host::WindowsHostDesktopKind::Default);
    }
}

QTEST_MAIN(WindowsHostStateMachineTest)
#include "tst_windowshoststatemachine.moc"
