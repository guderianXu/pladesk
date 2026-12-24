#define REMOTE_UPDATER_UNIT_TEST
#include "../src/update/WindowsUpdateHelper.cpp"
#include "../src/update/WindowsUpdateTarget.h"

#include <QtTest>

class WindowsUpdateHelperTest final : public QObject {
    Q_OBJECT

  private slots:
    void acceptsOnlySiblingPlaDeskUpdate();
    void acceptsOnlyVersionedRuntimeArchive();
    void rejectsTraversalAndOtherExecutables();
    void requiresStrictHelperProtocol();
    void choosesRollbackAndRebootFallbacks();
    void usesConnectableScmAccess();
    void requiresUniqueSafeRollbackBackupPaths();
    void routesPortableGuiToProtectedRuntime();
    void parsesServiceExecutableSafely();
    void retriesOnlyTransientMoveFailures();
};

void WindowsUpdateHelperTest::acceptsOnlySiblingPlaDeskUpdate() {
    using remote::update::helper::isSafeUpdatePaths;
    QVERIFY(isSafeUpdatePaths(L"C:\\Program Files\\PlaDesk\\pladesk.exe.update",
                              L"C:\\Program Files\\PlaDesk\\pladesk.exe"));
    QVERIFY(isSafeUpdatePaths(L"C:\\PLADESK\\pladesk.exe.update", L"c:\\pladesk\\PLADESK.EXE"));
}

void WindowsUpdateHelperTest::acceptsOnlyVersionedRuntimeArchive() {
    using remote::update::helper::isSafeRuntimeUpdatePaths;
    QVERIFY(isSafeRuntimeUpdatePaths(
        L"C:\\Users\\user\\AppData\\Local\\Temp\\PlaDesk\\updates\\remote-runtime-0.6.5.zip.update",
        L"C:\\Program Files\\PlaDesk Host"));
    QVERIFY(!isSafeRuntimeUpdatePaths(
        L"C:\\Users\\user\\AppData\\Local\\Temp\\PlaDesk\\updates\\payload.zip.update",
        L"C:\\Program Files\\PlaDesk Host"));
    QVERIFY(!isSafeRuntimeUpdatePaths(
        L"C:\\Users\\user\\AppData\\Local\\Temp\\PlaDesk\\updates\\remote-runtime-0.6.zip.update",
        L"C:\\Program Files\\PlaDesk Host"));
    QVERIFY(!isSafeRuntimeUpdatePaths(
        L"C:\\Users\\user\\AppData\\Local\\Temp\\PlaDesk\\..\\remote-runtime-0.6.5.zip.update",
        L"C:\\Program Files\\PlaDesk Host"));
}

void WindowsUpdateHelperTest::rejectsTraversalAndOtherExecutables() {
    using remote::update::helper::isSafeUpdatePaths;
    QVERIFY(!isSafeUpdatePaths(L"C:\\Program Files\\PlaDesk\\pladesk.exe.update",
                               L"C:\\Program Files\\PlaDesk\\agent.exe"));
    QVERIFY(!isSafeUpdatePaths(L"C:\\Program Files\\PlaDesk\\evilpladesk.exe.update",
                               L"C:\\Program Files\\PlaDesk\\evilpladesk.exe"));
    QVERIFY(!isSafeUpdatePaths(L"C:\\Program Files\\PlaDesk\\child\\pladesk.exe.update",
                               L"C:\\Program Files\\PlaDesk\\pladesk.exe"));
    QVERIFY(!isSafeUpdatePaths(L"C:\\Program Files\\PlaDesk\\..\\PlaDesk\\pladesk.exe.update",
                               L"C:\\Program Files\\PlaDesk\\pladesk.exe"));
}

void WindowsUpdateHelperTest::requiresStrictHelperProtocol() {
    using remote::update::helper::hasStrictCommandShape;
    QVERIFY(hasStrictCommandShape(5));
    QVERIFY(!hasStrictCommandShape(4));
    QVERIFY(!hasStrictCommandShape(6));
    QVERIFY(remote::update::helper::hasStrictApplyCommandShape(6));
    QVERIFY(!remote::update::helper::hasStrictApplyCommandShape(5));
}

void WindowsUpdateHelperTest::choosesRollbackAndRebootFallbacks() {
    using remote::update::helper::ReplacementDecision;
    using remote::update::helper::replacementDecision;
    QCOMPARE(replacementDecision(true, true, true), ReplacementDecision::LaunchNew);
    QCOMPARE(replacementDecision(true, false, false), ReplacementDecision::RestoreBackup);
    QCOMPARE(replacementDecision(false, false, true), ReplacementDecision::ScheduleReboot);
    QCOMPARE(replacementDecision(false, false, false), ReplacementDecision::Abort);
}

void WindowsUpdateHelperTest::usesConnectableScmAccess() {
    constexpr unsigned long ScManagerConnect = 0x0001u;
    constexpr unsigned long ScManagerEnumerateService = 0x0004u;
    const auto access = remote::update::helper::ServiceManagerAccessMask;
    QVERIFY((access & ScManagerConnect) != 0);
    QVERIFY((access & ScManagerEnumerateService) != 0);
}

void WindowsUpdateHelperTest::requiresUniqueSafeRollbackBackupPaths() {
    using remote::update::helper::isSafeRollbackBackupPath;
    using remote::update::helper::rollbackBackupPath;
    const std::wstring target = L"C:\\Program Files\\PlaDesk\\pladesk.exe";
    const std::wstring first = rollbackBackupPath(target, L"0123456789abcdef0123456789abcdef");
    const std::wstring second = rollbackBackupPath(target, L"fedcba9876543210fedcba9876543210");
    QVERIFY(!first.empty());
    QVERIFY(first != second);
    QVERIFY(isSafeRollbackBackupPath(first, target));
    QVERIFY(!isSafeRollbackBackupPath(target + L".previous", target));
    QVERIFY(!isSafeRollbackBackupPath(
        L"C:\\elsewhere\\pladesk.exe.rollback-0123456789abcdef0123456789abcdef", target));
}

void WindowsUpdateHelperTest::routesPortableGuiToProtectedRuntime() {
    using remote::update::target::chooseRuntimeRoot;
    using remote::update::target::RuntimeRootSource;
    const std::wstring programFiles = L"C:\\Program Files";
    const std::wstring installed = L"C:\\Program Files\\PlaDesk Host";
    auto selected = chooseRuntimeRoot(L"C:\\Users\\user\\Desktop\\PlaDesk", true, installed, true,
                                      installed, true, programFiles);
    QCOMPARE(selected.path, installed);
    QCOMPARE(selected.source, RuntimeRootSource::HostService);

    selected = chooseRuntimeRoot(installed, true, {}, false, installed, true, programFiles);
    QCOMPARE(selected.path, installed);
    QCOMPARE(selected.source, RuntimeRootSource::CurrentProcess);

    selected = chooseRuntimeRoot(L"C:\\Users\\user\\Desktop\\PlaDesk", true, {}, false,
                                 L"C:\\Program Files (x86)\\PlaDesk Host", true, programFiles);
    QVERIFY(selected.path.empty());
    QCOMPARE(selected.source, RuntimeRootSource::None);
}

void WindowsUpdateHelperTest::parsesServiceExecutableSafely() {
    using remote::update::target::executableFromServiceCommand;
    QCOMPARE(executableFromServiceCommand(
                 L"\"C:\\Program Files\\PlaDesk Host\\pladesk-host-service.exe\" --service"),
             std::wstring(L"C:\\Program Files\\PlaDesk Host\\pladesk-host-service.exe"));
    QCOMPARE(executableFromServiceCommand(L"C:\\PlaDesk\\host.exe --service"),
             std::wstring(L"C:\\PlaDesk\\host.exe"));
    QVERIFY(executableFromServiceCommand(L"\"unterminated").empty());
}

void WindowsUpdateHelperTest::retriesOnlyTransientMoveFailures() {
    using remote::update::helper::isRetryableMoveError;
    QVERIFY(isRetryableMoveError(5));
    QVERIFY(isRetryableMoveError(32));
    QVERIFY(isRetryableMoveError(33));
    QVERIFY(!isRetryableMoveError(2));
    QVERIFY(!isRetryableMoveError(87));
}

QTEST_GUILESS_MAIN(WindowsUpdateHelperTest)
#include "tst_windowsupdatehelper.moc"
