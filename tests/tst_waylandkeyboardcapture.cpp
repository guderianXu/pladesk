#include "platform/KeyboardCapture.h"

#include <QGuiApplication>
#include <QTest>
#include <QWindow>

class WaylandKeyboardCaptureTest final : public QObject {
    Q_OBJECT

private slots:
    void focusedWindowInhibitsCompositorShortcuts()
    {
        if (!QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
            QSKIP("This integration test requires a Wayland compositor.");

        remote::KeyboardCapture capture;
        QVERIFY(capture.supported());

        QWindow window;
        window.setTitle(QStringLiteral("PlaDesk Wayland keyboard capture test"));
        window.resize(320, 160);
        window.show();
        window.requestActivate();
        QVERIFY2(capture.capture(&window), qPrintable(capture.error()));

        // Wayland intentionally prevents background test processes from
        // stealing focus. The protocol object can still be verified, while
        // compositor activation is asserted only when focus was granted.
        QTest::qWait(250);
        if (!window.isActive())
            QSKIP("The compositor did not grant focus to the integration-test window.");
        QTRY_VERIFY_WITH_TIMEOUT(capture.active(), 3000);

        capture.release();
        QVERIFY(!capture.active());
    }
};

QTEST_MAIN(WaylandKeyboardCaptureTest)
#include "tst_waylandkeyboardcapture.moc"
