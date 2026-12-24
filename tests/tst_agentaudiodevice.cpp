#include "agent/AgentAudioDevice.h"

#include <QSignalSpy>
#include <QtTest>

using remote::agent::AgentAudioCaptureDevice;
using remote::agent::AgentAudioPlaybackDevice;

class AgentAudioDeviceTest final : public QObject {
    Q_OBJECT

  private slots:
    void reportsCompiledBackends();
    void startsLivePipeWireMonitorWhenRequested();
};

void AgentAudioDeviceTest::reportsCompiledBackends() {
#if defined(Q_OS_WIN) || (defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO))
    QVERIFY(AgentAudioCaptureDevice::supported());
#else
    QVERIFY(!AgentAudioCaptureDevice::supported());
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID) || \
    (defined(Q_OS_LINUX) && defined(REMOTE_HAS_ALSA_AUDIO))
    QVERIFY(AgentAudioPlaybackDevice::supported());
#else
    QVERIFY(!AgentAudioPlaybackDevice::supported());
#endif
}

void AgentAudioDeviceTest::startsLivePipeWireMonitorWhenRequested() {
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO)
    if (!qEnvironmentVariableIsSet("REMOTE_TEST_PIPEWIRE_AUDIO"))
        QSKIP("Set REMOTE_TEST_PIPEWIRE_AUDIO=1 inside a desktop session for live validation.");
    AgentAudioCaptureDevice capture;
    QSignalSpy pcmSpy(&capture, &AgentAudioCaptureDevice::pcmReady);
    QVERIFY2(capture.start(), qPrintable(capture.errorMessage()));
    QVERIFY(capture.active());
    QTest::qWait(100);
    capture.stop();
    QVERIFY(!capture.active());
    QVERIFY(pcmSpy.isValid());
#else
    QSKIP("PipeWire monitor capture is not compiled for this platform.");
#endif
}

QTEST_MAIN(AgentAudioDeviceTest)
#include "tst_agentaudiodevice.moc"
