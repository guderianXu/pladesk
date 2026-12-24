#include <QFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QTest>
#include "platform/WindowPresentationPolicy.h"
#include "platform/WaylandVulkanDevice.h"

#include <memory>

#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
#include <QtGui/qguiapplication_platform.h>
#include <xcb/xcb.h>
#include <cstdlib>
#include <cstring>

namespace {
xcb_atom_t testAtom(xcb_connection_t *connection, const char *name) {
    const auto cookie = xcb_intern_atom(connection, 0, std::strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(connection, cookie, nullptr);
    const xcb_atom_t atom = reply ? reply->atom : XCB_ATOM_NONE;
    std::free(reply);
    return atom;
}

xcb_atom_t windowType(xcb_connection_t *connection, xcb_window_t window) {
    const xcb_atom_t property = testAtom(connection, "_NET_WM_WINDOW_TYPE");
    const auto cookie = xcb_get_property(connection, 0, window, property, XCB_ATOM_ATOM, 0, 1);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(connection, cookie, nullptr);
    if (!reply || xcb_get_property_value_length(reply) < static_cast<int>(sizeof(xcb_atom_t))) {
        std::free(reply);
        return XCB_ATOM_NONE;
    }
    const xcb_atom_t type = *static_cast<xcb_atom_t *>(xcb_get_property_value(reply));
    std::free(reply);
    return type;
}
} // namespace
#endif

class FullScreenTest final : public QObject {
    Q_OBJECT

private slots:
    void xwaylandCustomChromeDoesNotLookLikeLegacyFullscreen()
    {
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
        if (QGuiApplication::platformName() != QStringLiteral("xcb"))
            QSKIP("X11 property test requires xcb");

        QWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.resize(640, 480);
        window.show();
        QTRY_VERIFY(window.isExposed());
        QVERIFY(remote::platform::markWindowClientSideDecorated(&window));

        auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
        QVERIFY(x11);
        xcb_connection_t *connection = x11->connection();
        QVERIFY(connection);
        constexpr char propertyName[] = "_GTK_FRAME_EXTENTS";
        const auto atomCookie = xcb_intern_atom(connection, 0, sizeof(propertyName) - 1,
                                                propertyName);
        xcb_intern_atom_reply_t *atom = xcb_intern_atom_reply(connection, atomCookie, nullptr);
        QVERIFY(atom);
        const auto propertyCookie = xcb_get_property(connection, 0,
                                                     static_cast<xcb_window_t>(window.winId()),
                                                     atom->atom, XCB_ATOM_CARDINAL, 0, 4);
        std::free(atom);
        xcb_get_property_reply_t *property =
            xcb_get_property_reply(connection, propertyCookie, nullptr);
        QVERIFY(property);
        QCOMPARE(property->type, XCB_ATOM_CARDINAL);
        QCOMPARE(property->format, 8 * static_cast<int>(sizeof(std::uint32_t)));
        QCOMPARE(xcb_get_property_value_length(property), 4 * static_cast<int>(sizeof(std::uint32_t)));
        const auto *extents = static_cast<const std::uint32_t *>(xcb_get_property_value(property));
        for (int index = 0; index < 4; ++index)
            QCOMPARE(extents[index], std::uint32_t{0});
        std::free(property);
#else
        QSKIP("X11 support is not built");
#endif
    }

    void xwaylandKeyboardGrabAdvertisesShortcutInhibition()
    {
        QFile source(QStringLiteral(REMOTE_KEYBOARD_CAPTURE_PATH));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray capture = source.readAll();
        const qsizetype authorization =
            capture.indexOf("_XWAYLAND_MAY_GRAB_KEYBOARD");
        const qsizetype clientMessage =
            capture.indexOf("xcb_send_event_checked", authorization);
        const qsizetype keyboardGrab = capture.indexOf("xcb_grab_keyboard", clientMessage);
        QVERIFY(authorization >= 0);
        QVERIFY(clientMessage > authorization);
        QVERIFY2(keyboardGrab > clientMessage,
                 "Mutter must receive XWayland shortcut authorization before XGrabKeyboard");

        const qsizetype filterStart =
            capture.indexOf("bool KeyboardCapture::eventFilter");
        const qsizetype filterEnd = capture.indexOf("void KeyboardCapture::setActive", filterStart);
        QVERIFY(filterStart >= 0 && filterEnd > filterStart);
        QVERIFY2(!capture.mid(filterStart, filterEnd - filterStart)
                      .contains("QEvent::WindowDeactivate"),
                 "A transient fullscreen deactivation must not silently drop the Win-key grab");
    }

    void returnDesktopControlAlwaysAvailable()
    {
        QFile source(QStringLiteral(REMOTE_RDP_FULLSCREEN_DOCK_PATH));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray dock = source.readAll();
        const qsizetype start = dock.indexOf("id: returnDesktopButton");
        const qsizetype end = dock.indexOf("id: exitFullScreenButton", start);
        QVERIFY(start >= 0 && end > start);
        const QByteArray button = dock.mid(start, end - start);
        QVERIFY(button.contains("objectName: \"returnDesktopButton\""));
        QVERIFY2(!button.contains("enabled: dock.controller.active"),
                 "Returning to the local desktop must work after a remote disconnect");
    }

    void multiMonitorAndHybridGpuUseOpenGl()
    {
        using remote::platform::shouldPreferVulkan;
        QVERIFY(shouldPreferVulkan(1, 1));
        QVERIFY(!shouldPreferVulkan(2, 1));
        QVERIFY(!shouldPreferVulkan(1, 2));
        QVERIFY(!shouldPreferVulkan(2, 2));
        QVERIFY(!shouldPreferVulkan(0, 1));
        QVERIFY(!shouldPreferVulkan(1, 0));

        using remote::platform::shouldUseXWaylandPresentation;
        QVERIFY(shouldUseXWaylandPresentation(true, true, true, 2, false));
        QVERIFY(!shouldUseXWaylandPresentation(true, true, true, 1, false));
        QVERIFY(!shouldUseXWaylandPresentation(true, true, false, 2, false));
        QVERIFY(!shouldUseXWaylandPresentation(true, false, true, 2, false));
        QVERIFY(!shouldUseXWaylandPresentation(false, true, true, 2, false));
        QVERIFY(!shouldUseXWaylandPresentation(true, true, true, 2, true));
    }

    void rdpFullScreenIgnoresBackgroundAgentChanges()
    {
        QFile source(QStringLiteral(REMOTE_MAIN_QML_PATH));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray main = source.readAll();
        const qsizetype start = main.indexOf("    function requestFullScreenPresentation() {");
        const qsizetype end = main.indexOf("    function clearSelectedProfile() {", start);
        QVERIFY(start >= 0 && end > start);

        // Execute the production QML transition methods on a real Qt Quick
        // window, without account/network dependencies or a remote server.
        const QByteArray qml = QByteArrayLiteral(R"(
import QtQuick
import QtQuick.Window
Window {
    id: window
    width: 900; height: 600; visible: true
    flags: Qt.Window | Qt.FramelessWindowHint
    property int fullScreenOwner: 0
    property int visibilityBeforeFullScreen: Window.Windowed
    property int agentVisibilityBeforeFullScreen: Window.Windowed
    property bool restoreFullScreenAfterMinimize: false
    property bool restoreAgentFullScreenAfterMinimize: false
    property bool desktopReturnInProgress: false
    property bool desktopReturnMinimized: false
    property double desktopReturnMinimizedAt: 0
    property bool desktopRestoreObserved: false
    property bool recaptureKeyboardAfterDesktopReturn: false
    property bool deferDesktopMinimize: !!remoteDeferDesktopMinimize
    property bool borderlessFullScreenEnabled: !!remoteBorderlessFullScreen
    readonly property var presentationController: windowPresentationController
    property bool borderlessFullScreen: false
    property rect geometryBeforeBorderlessFullScreen: Qt.rect(0, 0, 900, 600)
    property rect pendingBorderlessGeometry: Qt.rect(0, 0, 900, 600)
    property bool suspendAdaptiveRemoteResize: false
    property bool preservingRemoteDisplayAfterFullScreen: false
    property int selectedResolutionIndex: 0
    readonly property bool isFullScreen: borderlessFullScreen || visibility === Window.FullScreen
    property bool agentSessionVisible: true
    property QtObject sessionController: QtObject {
        property bool active: true
        property bool keyboardCaptured: true
        property int captureChanges: 0
        function setKeyboardCaptured(captured) {
            keyboardCaptured = captured
            captureChanges += 1
        }
    }
    property QtObject deviceSessionController: QtObject { property bool active: false }
    property QtObject agentRuntime: QtObject {
        property bool ready: false
        property int releaseAllCount: 0
        function sendReleaseAll() { releaseAllCount += 1; return true }
    }
    property QtObject keyboardCapture: QtObject {
        property int releaseCount: 0
        function release() { releaseCount += 1 }
    }
    QtObject { id: resolutionPopup; function close() {} }
    QtObject { id: remoteResizeDebounce; function stop() {} }
    QtObject { id: fullscreenExitResizeRelease; function stop() {} function restart() {} }
    QtObject { id: restoreResizeStabilizer; function stop() {} function restart() {} }
    QtObject { id: remoteFocusRestore; function restart() {} }
    Timer {
        id: borderlessGeometryApply
        interval: 0
        repeat: false
        onTriggered: {
            window.x = window.pendingBorderlessGeometry.x
            window.y = window.pendingBorderlessGeometry.y
            window.width = window.pendingBorderlessGeometry.width
            window.height = window.pendingBorderlessGeometry.height
        }
    }
    Timer {
        id: localDesktopMinimizeDeferred
        interval: 0
        repeat: false
        onTriggered: window.showMinimized()
    }
    Timer {
        id: keyboardRecaptureDeferred
        interval: 0
        repeat: false
        onTriggered: {
            if (window.visibility === Window.FullScreen
                    && !window.desktopReturnInProgress) {
                sessionController.setKeyboardCaptured(true)
                window.recaptureKeyboardAfterDesktopReturn = false
            }
        }
    }
    Timer {
        id: desktopReturnSettleDeferred
        interval: 180
        repeat: false
        onTriggered: {
            if (!window.desktopRestoreObserved) {
                if (window.visibility === Window.Minimized)
                    return
                window.desktopRestoreObserved = true
            }
            if (window.visibility === Window.Minimized) {
                window.showNormal()
                interval = 80
                restart()
            } else {
                fullscreenRestoreDeferred.restart()
            }
        }
    }
    function scheduleAdaptiveRemoteResize() {}
)") + main.mid(start, end - start) + "\n}";

        QQmlEngine engine;
        remote::platform::WindowPresentationController presentationController;
        engine.rootContext()->setContextProperty(
            QStringLiteral("remoteDeferDesktopMinimize"),
            QGuiApplication::platformName() == QStringLiteral("xcb"));
        engine.rootContext()->setContextProperty(QStringLiteral("remoteBorderlessFullScreen"),
                                                 false);
        engine.rootContext()->setContextProperty(QStringLiteral("windowPresentationController"),
                                                 &presentationController);
        QQmlComponent component(&engine);
        component.setData(qml, QUrl(QStringLiteral("file:///fullscreen-test.qml")));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        presentationController.setWindow(window);
        QTRY_VERIFY(window->isExposed());

        QVERIFY(QMetaObject::invokeMethod(window, "enterFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QCOMPARE(window->property("fullScreenOwner").toInt(), 1);
        QVERIFY(QMetaObject::invokeMethod(window, "reconcileAgentFullScreen"));
        QVERIFY(QMetaObject::invokeMethod(window, "leaveAgentFullScreen"));
        QTest::qWait(150);
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QCOMPARE(window->property("fullScreenOwner").toInt(), 1);
        if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
            QTRY_COMPARE(window->size(), window->screen()->geometry().size());

        QVERIFY(QMetaObject::invokeMethod(window, "returnToLocalDesktop"));
        QTRY_COMPARE(window->visibility(), QWindow::Minimized);
        QVERIFY(window->property("restoreFullScreenAfterMinimize").toBool());
        QTRY_VERIFY(!window->property("desktopReturnInProgress").toBool());
        auto *session = window->property("sessionController").value<QObject *>();
        auto *capture = window->property("keyboardCapture").value<QObject *>();
        QVERIFY(session);
        QVERIFY(capture);
        QCOMPARE(session->property("keyboardCaptured").toBool(), false);
        QVERIFY(capture->property("releaseCount").toInt() >= 1);
        QTest::qWait(220);
        window->showNormal();
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QTRY_VERIFY(!window->property("restoreFullScreenAfterMinimize").toBool());
        QTRY_VERIFY(session->property("keyboardCaptured").toBool());
        QCOMPARE(window->property("fullScreenOwner").toInt(), 1);

        QVERIFY(QMetaObject::invokeMethod(window, "leaveFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::Windowed);
        QTRY_VERIFY(!window->property("isFullScreen").toBool());
        QCOMPARE(window->property("fullScreenOwner").toInt(), 0);

        QVERIFY(QMetaObject::invokeMethod(window, "enterAgentFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QCOMPARE(window->property("fullScreenOwner").toInt(), 2);
        QVERIFY(QMetaObject::invokeMethod(window, "returnAgentToLocalDesktop"));
        QTRY_COMPARE(window->visibility(), QWindow::Minimized);
        auto *runtime = window->property("agentRuntime").value<QObject *>();
        QVERIFY(runtime);
        QCOMPARE(runtime->property("releaseAllCount").toInt(), 1);
        QTRY_VERIFY(!window->property("desktopReturnInProgress").toBool());
        QTest::qWait(220);
        window->showNormal();
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QVERIFY(QMetaObject::invokeMethod(window, "leaveFullScreen"));
        QCOMPARE(window->visibility(), QWindow::FullScreen);
        QVERIFY(QMetaObject::invokeMethod(window, "reconcileAgentFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::Windowed);
        QCOMPARE(window->property("fullScreenOwner").toInt(), 0);

        // NVIDIA multi-output Wayland runs the UI through XWayland, where a
        // native EWMH fullscreen transition can wedge Mutter's secondary
        // stage view. The compatibility mode must cover the selected screen
        // without ever entering QWindow::FullScreen.
        if (QGuiApplication::platformName() == QStringLiteral("xcb")) {
            QVERIFY(remote::platform::markWindowClientSideDecorated(window));
            window->setProperty("borderlessFullScreenEnabled", true);
            window->setGeometry(35, 45, 640, 520);
            QTRY_COMPARE(window->geometry(), QRect(35, 45, 640, 520));
            QTest::qWait(50);
            const QRect originalGeometry = window->geometry();
            QVERIFY(QMetaObject::invokeMethod(window, "enterFullScreen"));
            QTRY_VERIFY(window->property("isFullScreen").toBool());
            QCOMPARE(window->visibility(), QWindow::Windowed);
            QVERIFY(!window->flags().testFlag(Qt::X11BypassWindowManagerHint));
            QVERIFY(presentationController.dockPresentation());
            QTRY_COMPARE(window->geometry(), window->screen()->geometry());
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
            auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
            QVERIFY(x11);
            QTRY_COMPARE(windowType(x11->connection(), static_cast<xcb_window_t>(window->winId())),
                         testAtom(x11->connection(), "_NET_WM_WINDOW_TYPE_DOCK"));
            const auto attributesCookie = xcb_get_window_attributes(
                x11->connection(), static_cast<xcb_window_t>(window->winId()));
            xcb_get_window_attributes_reply_t *attributes =
                xcb_get_window_attributes_reply(x11->connection(), attributesCookie, nullptr);
            QVERIFY(attributes);
            QCOMPARE(attributes->override_redirect, std::uint8_t{0});
            std::free(attributes);
#endif
            QCOMPARE(window->property("fullScreenOwner").toInt(), 1);

            // Returning to the local desktop restores NORMAL before minimize;
            // reopening reapplies the managed, exact-screen DOCK type.
            QVERIFY(QMetaObject::invokeMethod(window, "returnToLocalDesktop"));
            QTRY_COMPARE(window->visibility(), QWindow::Minimized);
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
            QTRY_COMPARE(windowType(x11->connection(), static_cast<xcb_window_t>(window->winId())),
                         testAtom(x11->connection(), "_NET_WM_WINDOW_TYPE_NORMAL"));
#endif
            QVERIFY(!presentationController.dockPresentation());
            QTest::qWait(220);
            window->showNormal();
            QTRY_VERIFY(window->property("isFullScreen").toBool());
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
            QTRY_COMPARE(windowType(x11->connection(), static_cast<xcb_window_t>(window->winId())),
                         testAtom(x11->connection(), "_NET_WM_WINDOW_TYPE_DOCK"));
#endif
            QVERIFY(presentationController.dockPresentation());
            QTRY_COMPARE(window->geometry(), window->screen()->geometry());

            QVERIFY(QMetaObject::invokeMethod(window, "leaveFullScreen"));
            QTRY_VERIFY(!window->property("isFullScreen").toBool());
            QCOMPARE(window->visibility(), QWindow::Windowed);
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
            QTRY_COMPARE(windowType(x11->connection(), static_cast<xcb_window_t>(window->winId())),
                         testAtom(x11->connection(), "_NET_WM_WINDOW_TYPE_NORMAL"));
#endif
            QVERIFY(!presentationController.dockPresentation());
            QTRY_COMPARE(window->geometry(), originalGeometry);
            QCOMPARE(window->property("fullScreenOwner").toInt(), 0);
        }
    }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")) &&
        qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    remote::platform::selectCompositorVulkanDevice();
    remote::platform::prepareWindowPresentation();
    FullScreenTest tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_fullscreen.moc"
