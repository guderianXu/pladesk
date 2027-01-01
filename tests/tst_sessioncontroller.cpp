#include "core/SessionController.h"

#include <QCoreApplication>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <freerdp/scancode.h>

namespace remote {

namespace {

int focusRestoreCount = 0;

BOOL countFocusRestore(rdpInput *, UINT16)
{
    ++focusRestoreCount;
    return TRUE;
}

} // namespace

class SessionControllerTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void reconnectsAndRestoresConnectedState();
    void ignoresStaleReconnectSignals();
    void cancellationReturnsToIdle();
    void certificateDecisionSurvivesReconnectState();
    void networkQualityUsesTelemetryAndIgnoresStaleAttempts();
    void cursorSignalsIgnoreStaleAttempts();
    void restoresInputFocusForEveryConnectionGeneration();
    void stoppedWorkerRejectsActivationAndReleasesPendingIo();
    void queuesRemoteScaleWithDisplayResize();
    void passwordWriteFailureIsVisible();
    void credentialRemovalCanRetry();
    void forwardsCapsLockOnce();
    void mapsAndReleasesBothWindowsKeys();

private:
    void makeConnected(SessionController &controller, quint64 attemptId);

    QTemporaryDir m_settingsDirectory;
};

void SessionControllerTest::initTestCase()
{
    QVERIFY(m_settingsDirectory.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("SessionControllerTests"));
    QCoreApplication::setApplicationName(QStringLiteral("reconnect"));
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope,
                       m_settingsDirectory.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       m_settingsDirectory.path());
}

void SessionControllerTest::makeConnected(SessionController &controller,
                                          const quint64 attemptId)
{
    controller.m_currentAttemptId = attemptId;
    controller.setActiveHost(QStringLiteral("rdp.example.test"));
    controller.m_framePacer.start(attemptId);
    controller.setState(SessionController::State::Connected);
}

void SessionControllerTest::credentialRemovalCanRetry()
{
    SessionController controller;
    ConnectionProfile profile;
    profile.host = QStringLiteral("delete.example.test");
    profile.username = QStringLiteral("fixture");
    const auto id = controller.m_profiles.upsert(profile);
    controller.m_profiles.setHasStoredPassword(id, true);
    controller.removeProfile(id);
    QVERIFY(controller.credentialBusy());
    emit controller.m_credentials.removeFinished(id, controller.m_nextCredentialOperationId,
                                                 {CredentialStatus::Unavailable, {}, {}});
    QVERIFY(!controller.credentialBusy());
    QVERIFY(controller.m_profiles.profile(id)->hasStoredPassword);
    controller.removeProfile(id);
    emit controller.m_credentials.removeFinished(id, controller.m_nextCredentialOperationId,
                                                 {CredentialStatus::Ok, {}, {}});
    QVERIFY(!controller.credentialBusy());
    QVERIFY(!controller.m_profiles.profile(id).has_value());
}

void SessionControllerTest::passwordWriteFailureIsVisible()
{
    SessionController controller;
    makeConnected(controller, 1);
    ConnectionProfile profile;
    profile.host = QStringLiteral("rdp.example.test");
    profile.username = QStringLiteral("test");
    const auto id = controller.m_profiles.upsert(profile);
    controller.m_pendingCredentialWrites.insert(15, {id});
    QSignalSpy warning(&controller, &SessionController::passwordSaveFailed);
    const CredentialResult failure{CredentialStatus::AccessDenied, {}, {}};
    emit controller.m_credentials.writeFinished(id, 14, failure);
    QCOMPARE(warning.size(), 0);
    emit controller.m_credentials.writeFinished(id, 15, failure);
    QCOMPARE(warning.size(), 1);
    QVERIFY(controller.storageMessage().contains(QStringLiteral("解锁")));
    QVERIFY(!controller.m_profiles.profile(id)->hasStoredPassword);
    QVERIFY(controller.active());
}

void SessionControllerTest::reconnectsAndRestoresConnectedState()
{
    SessionController controller;
    makeConnected(controller, 42);
    QSignalSpy stateSpy(&controller, &SessionController::stateChanged);

    emit controller.m_backend.reconnecting(42, 1, 5);
    QCOMPARE(controller.state(), SessionController::State::Reconnecting);
    QVERIFY(controller.sessionVisible());
    QVERIFY(!controller.active());
    QCOMPARE(controller.stateLabel(), QStringLiteral("正在重连（1/5）"));

    emit controller.m_backend.reconnecting(42, 2, 5);
    QCOMPARE(controller.stateLabel(), QStringLiteral("正在重连（2/5）"));
    QCOMPARE(stateSpy.count(), 2);

    emit controller.m_backend.reconnected(42);
    QCOMPARE(controller.state(), SessionController::State::Connected);
    QVERIFY(controller.sessionVisible());
    QVERIFY(controller.active());
    QCOMPARE(controller.stateLabel(), QStringLiteral("已连接"));
}

void SessionControllerTest::ignoresStaleReconnectSignals()
{
    SessionController controller;
    makeConnected(controller, 9);
    QSignalSpy stateSpy(&controller, &SessionController::stateChanged);

    emit controller.m_backend.reconnecting(8, 1, 5);
    emit controller.m_backend.reconnected(8);

    QCOMPARE(controller.state(), SessionController::State::Connected);
    QCOMPARE(stateSpy.count(), 0);
}

void SessionControllerTest::cancellationReturnsToIdle()
{
    SessionController controller;
    makeConnected(controller, 73);
    emit controller.m_backend.reconnecting(73, 1, 5);

    controller.disconnectFromHost();

    QCOMPARE(controller.state(), SessionController::State::Idle);
    QVERIFY(!controller.sessionVisible());
    QVERIFY(!controller.active());
}

void SessionControllerTest::certificateDecisionSurvivesReconnectState()
{
    {
        SessionController controller;
        makeConnected(controller, 88);
        emit controller.m_backend.reconnecting(88, 1, 5);
        emit controller.m_backend.certificateRequested(
            88, QStringLiteral("accept.example.test"), 3389,
            QStringLiteral("AA:BB:CC"), true);

        QCOMPARE(controller.state(), SessionController::State::CertificateReview);
        QVERIFY(controller.sessionVisible());
        controller.respondToCertificate(true);
        QCOMPARE(controller.state(), SessionController::State::Connecting);
        QVERIFY(controller.sessionVisible());

        emit controller.m_backend.reconnected(88);
        QCOMPARE(controller.state(), SessionController::State::Connected);
        QVERIFY(controller.active());
    }

    {
        SessionController controller;
        makeConnected(controller, 89);
        emit controller.m_backend.reconnecting(89, 1, 5);
        emit controller.m_backend.certificateRequested(
            89, QStringLiteral("reject.example.test"), 3389,
            QStringLiteral("DD:EE:FF"), true);

        QCOMPARE(controller.state(), SessionController::State::CertificateReview);
        controller.respondToCertificate(false);
        QCOMPARE(controller.state(), SessionController::State::Idle);
        QVERIFY(!controller.sessionVisible());
    }
}

void SessionControllerTest::networkQualityUsesTelemetryAndIgnoresStaleAttempts()
{
    SessionController controller;
    makeConnected(controller, 101);
    QSignalSpy messageSpy(&controller, &SessionController::networkMessageChanged);

    emit controller.m_backend.networkMetrics(100, 500, 800);
    QVERIFY(controller.networkMessage().isEmpty());

    emit controller.m_backend.networkMetrics(101, 410, 1500);
    QVERIFY(controller.networkMessage().isEmpty());
    emit controller.m_backend.networkMetrics(101, 390, 1700);
    QCOMPARE(controller.networkMessage(), QStringLiteral("网络较差，正在自适应画质"));
    QCOMPARE(messageSpy.count(), 1);

    for (int i = 0; i < 3; ++i)
        emit controller.m_backend.networkMetrics(101, 60, 12000);
    QVERIFY(controller.networkMessage().isEmpty());
    QCOMPARE(messageSpy.count(), 2);
}

void SessionControllerTest::cursorSignalsIgnoreStaleAttempts()
{
    SessionController controller;
    makeConnected(controller, 202);
    QSignalSpy cursorSpy(&controller, &SessionController::remoteCursorImage);
    QSignalSpy hiddenSpy(&controller, &SessionController::remoteCursorHidden);
    const QImage image(4, 3, QImage::Format_ARGB32);

    emit controller.m_backend.remoteCursorImage(201, image, 1, 2);
    emit controller.m_backend.remoteCursorHidden(201);
    QCOMPARE(cursorSpy.count(), 0);
    QCOMPARE(hiddenSpy.count(), 0);

    emit controller.m_backend.remoteCursorImage(202, image, 1, 2);
    emit controller.m_backend.remoteCursorHidden(202);
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(hiddenSpy.count(), 1);
}

void SessionControllerTest::restoresInputFocusForEveryConnectionGeneration()
{
    SessionController controller;
    FreeRdpBackend &backend = controller.m_backend;
    backend.m_focusInSender = &countFocusRestore;
    focusRestoreCount = 0;
    rdpInput input{};

    QVERIFY(backend.activateInputSession(&input, 301));
    QCOMPARE(focusRestoreCount, 1);
    QCOMPARE(backend.m_inputAttemptId.load(), quint64{301});
    QVERIFY(backend.m_acceptingInput.load());

    backend.m_acceptingInput = false;
    backend.m_inputAttemptId = 0;
    QVERIFY(backend.activateInputSession(&input, 302));
    QCOMPARE(focusRestoreCount, 2);
    QCOMPARE(backend.m_inputAttemptId.load(), quint64{302});
    QVERIFY(backend.m_acceptingInput.load());
}

void SessionControllerTest::stoppedWorkerRejectsActivationAndReleasesPendingIo()
{
    FreeRdpBackend backend;
    backend.m_focusInSender = &countFocusRestore;
    backend.m_running = true;
    backend.m_inputAttemptId = 303;
    backend.m_inputQueue.emplace_back();
    backend.m_deferredPasteInput.emplace_back();
    backend.m_latestFrame = QImage(4, 4, QImage::Format_ARGB32);
    backend.m_frameNotificationPending = true;
    QSignalSpy failed(&backend, &FreeRdpBackend::failed);
    QSignalSpy disconnected(&backend, &FreeRdpBackend::disconnected);
    backend.disconnectFromHost();
    rdpInput input{};
    QVERIFY(!backend.activateInputSession(&input, 303));
    QVERIFY(!backend.m_acceptingInput.load());
    QVERIFY(!backend.m_acceptingFrames.load());
    backend.finishWorker(303, QStringLiteral("cancelled"));
    QVERIFY(!backend.running());
    QVERIFY(backend.m_inputQueue.empty());
    QVERIFY(backend.m_deferredPasteInput.empty());
    QVERIFY(backend.m_latestFrame.isNull());
    QVERIFY(!backend.m_frameNotificationPending);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(disconnected.count(), 1);
}

void SessionControllerTest::queuesRemoteScaleWithDisplayResize()
{
    SessionController controller;
    makeConnected(controller, 404);
    controller.m_remoteWidth = 3840;
    controller.m_remoteHeight = 2160;
    controller.m_remoteScaleFactor = 100;

    FreeRdpBackend &backend = controller.m_backend;
    backend.m_inputAttemptId = 404;
    backend.m_acceptingInput = true;

    controller.requestRemoteDisplay(3840, 2160, 200);

    QVERIFY(controller.resizePending());
    QCOMPARE(controller.m_requestedRemoteScaleFactor, 200);
    QVERIFY(!controller.m_scaleChangePending);
    {
        std::lock_guard lock(backend.m_inputMutex);
        QCOMPARE(backend.m_inputQueue.size(), qsizetype(1));
        const auto &event = backend.m_inputQueue.front();
        QCOMPARE(event.kind, FreeRdpBackend::InputKind::Resize);
        QCOMPARE(event.width, quint32(1920));
        QCOMPARE(event.height, quint32(1080));
        QCOMPARE(event.desktopScaleFactor, quint32(100));
        QCOMPARE(event.attemptId, quint64(404));
        backend.m_inputQueue.clear();
    }
    backend.m_acceptingInput = false;
    backend.m_inputAttemptId = 0;
}

void SessionControllerTest::forwardsCapsLockOnce()
{
    QCOMPARE(FreeRdpBackend::scanCodeForQtKey(Qt::Key_CapsLock), quint32(RDP_SCANCODE_CAPSLOCK));
    SessionController controller;
    makeConnected(controller, 506);
    auto &backend = controller.m_backend;
    backend.m_inputAttemptId = 506;
    backend.m_acceptingInput = true;
    controller.sendKey(Qt::Key_CapsLock, true, false, {});
    controller.sendKey(Qt::Key_CapsLock, false, true, {});
    controller.sendKey(Qt::Key_CapsLock, true, true, {});
    controller.sendKey(Qt::Key_CapsLock, false, false, {});
    std::lock_guard lock(backend.m_inputMutex);
    QCOMPARE(backend.m_inputQueue.size(), size_t(2));
    QVERIFY(backend.m_inputQueue.front().pressed);
    QVERIFY(!backend.m_inputQueue.back().pressed);
}

void SessionControllerTest::mapsAndReleasesBothWindowsKeys()
{
    QCOMPARE(FreeRdpBackend::scanCodeForQtKey(Qt::Key_Meta), quint32(RDP_SCANCODE_LWIN));
    QCOMPARE(FreeRdpBackend::scanCodeForQtKey(Qt::Key_Super_L), quint32(RDP_SCANCODE_LWIN));
    QCOMPARE(FreeRdpBackend::scanCodeForQtKey(Qt::Key_Super_R), quint32(RDP_SCANCODE_RWIN));

    SessionController controller;
    makeConnected(controller, 505);
    FreeRdpBackend &backend = controller.m_backend;
    backend.m_inputAttemptId = 505;
    backend.m_acceptingInput = true;
    controller.sendKey(Qt::Key_Super_L, true, false, {});
    controller.sendKey(Qt::Key_D, true, false, QStringLiteral("d"));
    controller.sendKey(Qt::Key_D, false, false, {});
    controller.sendKey(Qt::Key_Super_L, false, false, {});
    {
        std::lock_guard lock(backend.m_inputMutex);
        QCOMPARE(backend.m_inputQueue.size(), size_t(4));
        const quint32 expected[] = {RDP_SCANCODE_LWIN, RDP_SCANCODE_KEY_D,
                                    RDP_SCANCODE_KEY_D, RDP_SCANCODE_LWIN};
        for (size_t i = 0; i < 4; ++i) {
            const auto &event = backend.m_inputQueue[i];
            QCOMPARE(FreeRdpBackend::scanCodeForQtKey(event.qtKey), expected[i]);
            QCOMPARE(event.pressed, i < 2);
            QCOMPARE(event.attemptId, quint64(505));
        }
        backend.m_inputQueue.clear();
    }
    controller.sendKey(Qt::Key_Super_R, true, false, {});
    controller.setKeyboardCaptured(false);
    {
        std::lock_guard lock(backend.m_inputMutex);
        bool leftReleased = false, rightReleased = false;
        for (const auto &event : backend.m_inputQueue) {
            if (!event.pressed) {
                const auto scan = FreeRdpBackend::scanCodeForQtKey(event.qtKey);
                leftReleased |= scan == RDP_SCANCODE_LWIN;
                rightReleased |= scan == RDP_SCANCODE_RWIN;
            }
        }
        QVERIFY(leftReleased);
        QVERIFY(rightReleased); // Capture release must not leave right Win held.
        backend.m_inputQueue.clear();
    }
    backend.m_acceptingInput = false;
    backend.m_inputAttemptId = 0;
}

} // namespace remote

QTEST_GUILESS_MAIN(remote::SessionControllerTest)

#include "tst_sessioncontroller.moc"
