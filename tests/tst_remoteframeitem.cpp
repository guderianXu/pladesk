#include "agent/AgentRemoteRuntime.h"
#include "core/SessionController.h"
#include "render/RemoteFrameItem.h"
#include "render/RemoteFrameGeometry.h"
#include "platform/WindowPresentationPolicy.h"
#include "platform/WindowPresentationGuard.h"
#include "platform/WaylandVulkanDevice.h"

#include <QCoreApplication>
#include <QImage>
#include <QMetaObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QPainter>
#include <QTimer>

#include <QFocusEvent>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>

#if defined(REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY)
#include <private/qguiapplication_p.h>
#include <qpa/qwindowsysteminterface_p.h>
#endif

namespace {

class TestRemoteFrameItem final : public remote::RemoteFrameItem {
  public:
    QSGNode *renderWithoutWindow(QSGNode *oldNode = nullptr) {
        return updatePaintNode(oldNode, nullptr);
    }
    void hover(QHoverEvent *event) {
        hoverMoveEvent(event);
    }
    void press(QMouseEvent *event) {
        mousePressEvent(event);
    }
    void release(QMouseEvent *event) {
        mouseReleaseEvent(event);
    }
    void wheel(QWheelEvent *event) {
        wheelEvent(event);
    }
    void keyPress(QKeyEvent *event) {
        keyPressEvent(event);
    }
    void keyRelease(QKeyEvent *event) {
        keyReleaseEvent(event);
    }
    void inputMethod(QInputMethodEvent *event) {
        inputMethodEvent(event);
    }
    void focusOut(QFocusEvent *event) {
        focusOutEvent(event);
    }
};

class AgentComponents final : public remote::agent::AgentRemoteRuntimeComponents {
  public:
    bool start(remote::agent::AgentTransport *, remote::agent::AgentPeerRole) override {
        return true;
    }
    void stop() override {}
    bool isSending() const noexcept override {
        return false;
    }
    bool isReceiving() const noexcept override {
        return true;
    }
    remote::agent::AgentMediaCodecStatus codecStatus() const override {
        return {};
    }
    bool sendPointerMove(std::uint16_t x, std::uint16_t y) override {
        moves.append({x, y});
        return true;
    }
    bool sendPointerButton(remote::agent::AgentPointerButton b, remote::agent::AgentButtonAction,
                           std::uint8_t mask, std::uint16_t x, std::uint16_t y) override {
        buttons.append({int(b), mask});
        buttonPositions.append({x, y});
        return true;
    }
    bool sendWheel(std::int16_t h, std::int16_t v, std::uint16_t, std::uint16_t) override {
        wheels.append({h, v});
        return true;
    }
    bool sendKey(std::uint16_t u, std::uint16_t, remote::agent::AgentKeyAction action) override {
        keys.append(u);
        keyActions.append({u, int(action)});
        return true;
    }
    bool sendText(QByteArray text) override {
        texts.append(text);
        return true;
    }
    bool sendReleaseAll() override {
        ++releases;
        return true;
    }
    void setCallbacks(FrameCallback f, DiagnosticCallback, DesktopStateCallback,
                      LifecycleCallback, DisplayModeCallback) override {
        frame = std::move(f);
    }
    void publish(const QImage &image) {
        frame(image, 1, 1);
    }
    FrameCallback frame;
    QList<QPoint> moves, buttons, wheels;
    QList<QPoint> buttonPositions;
    QList<quint16> keys;
    QList<QPair<quint16, int>> keyActions;
    QList<QByteArray> texts;
    int releases = 0;
};

bool publishFrame(remote::SessionController &controller, const QImage &frame) {
    return QMetaObject::invokeMethod(&controller, "frameReady", Qt::DirectConnection,
                                     Q_ARG(QImage, frame));
}

bool publishStateChange(remote::SessionController &controller) {
    return QMetaObject::invokeMethod(&controller, "stateChanged", Qt::DirectConnection);
}

bool publishAgentFrame(remote::agent::AgentRemoteRuntime &runtime, const QImage &frame) {
    return QMetaObject::invokeMethod(&runtime, "frameReady", Qt::DirectConnection,
                                     Q_ARG(QImage, frame));
}

} // namespace

class RemoteFrameItemTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void agentSuperShortcutForwardsPressAndRelease();
    void switchingSessionClearsOldFrame();
    void nonConnectedStateChangeClearsFrame();
    void noFrameProducesNoSceneGraphNode();
    void appliesRemoteCursorStates();
    void switchingAgentSourceClearsOldFrame();
    void agentInputMapsContentAndReleasesOnce();
    void fullScreenRetainsRenderedFrame();
    void fullScreenExposureRecoveryIsBounded();
    void pointerDeliveryMatchesRenderedContent();
    void clientChromeHasNoNativeInputMargins();

  private:
    QTemporaryDir m_settingsDirectory;
};

void RemoteFrameItemTest::pointerDeliveryMatchesRenderedContent() {
    auto components = std::make_unique<AgentComponents>();
    auto *capture = components.get();
    remote::agent::AgentRemoteRuntime runtime(nullptr, std::move(components));
    remote::agent::AgentTransport transport(remote::agent::AgentPeerRole::Controller);
    QVERIFY(runtime.handoff(&transport, remote::agent::AgentPeerRole::Controller, 1));
    QQuickWindow window;
    if (remote::platform::usesClientWindowChrome())
        window.setFlag(Qt::FramelessWindowHint);
    window.resize(900, 700);
    window.setColor(Qt::black);
    remote::RemoteFrameItem item(window.contentItem());
    item.setPosition({80, 52}); // Include the toolbar and a nonzero parent offset.
    item.setSize({700, 500});
    item.setAgentRuntime(&runtime);
    window.show();
    QTRY_VERIFY(window.isExposed());
    if (remote::platform::usesClientWindowChrome())
        QCOMPARE(window.frameMargins(), QMargins());
    for (const QSize frameSize : {QSize(1600, 900), QSize(3840, 2160), QSize(900, 1600)}) {
        window.resize(frameSize.width() == 3840 ? QSize(1100, 800) : QSize(900, 700));
        item.setPosition(frameSize.width() == 3840 ? QPointF(34, 102) : QPointF(80, 52));
        item.setSize(frameSize.width() == 3840 ? QSizeF(930, 620) : QSizeF(700, 500));
        QImage frame(frameSize, QImage::Format_RGB32);
        frame.fill(Qt::darkGray);
        const QPoint remoteTarget(frameSize.width() * 3 / 4, frameSize.height() * 2 / 3);
        QPainter painter(&frame);
        painter.fillRect(QRect(remoteTarget - QPoint(30, 30), QSize(61, 61)), Qt::blue);
        painter.end();
        capture->publish(frame);
        const QRectF fitted = remote::render::fittedFrameRect(item.size(), frameSize);
        const QPointF localTarget = fitted.topLeft() + QPointF(
            (remoteTarget.x() + 0.5) * fitted.width() / frameSize.width(),
            (remoteTarget.y() + 0.5) * fitted.height() / frameSize.height());
        const QPoint sceneTarget = item.mapToScene(localTarget).toPoint();
        const auto markerVisible = [&] {
            const QImage rendered = window.grabWindow();
            const QPoint pixel = sceneTarget * window.effectiveDevicePixelRatio();
            return !rendered.isNull() && rendered.size() == window.size() * window.effectiveDevicePixelRatio()
                && rendered.rect().contains(pixel)
                && rendered.pixelColor(pixel) == QColor(Qt::blue);
        };
        QTRY_VERIFY(markerVisible());
        const int count = capture->buttonPositions.size();
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, sceneTarget);
        QTRY_COMPARE(capture->buttonPositions.size(), count + 2);
        const QPoint normalized = capture->buttonPositions.at(count);
        const QPoint injected(qRound(normalized.x() * (frameSize.width() - 1) / 65535.0),
                              qRound(normalized.y() * (frameSize.height() - 1) / 65535.0));
        QVERIFY2((injected - remoteTarget).manhattanLength() <= 10,
                 qPrintable(QStringLiteral("Rendered target %1,%2 but received %3,%4; DPR=%5")
                    .arg(remoteTarget.x()).arg(remoteTarget.y()).arg(injected.x())
                    .arg(injected.y()).arg(window.effectiveDevicePixelRatio())));
    }
}

void RemoteFrameItemTest::clientChromeHasNoNativeInputMargins() {
    if (remote::platform::usesClientWindowChrome()) {
        // Diagnose the previous presentation path independently of the remote
        // protocol. Quick paints at (0,0), although QtWayland's decorated
        // input path subtracts the reported native margins from wl_surface.
        QQuickWindow legacy;
        legacy.resize(400, 300);
        legacy.setColor(QColor("#305e91"));
        legacy.show();
        QTRY_VERIFY(legacy.isExposed());
        const QMargins margins = legacy.frameMargins();
        qInfo() << "Legacy Vulkan native margins:" << margins;
        const QImage image = legacy.grabWindow();
        QVERIFY(!image.isNull());
        QCOMPARE(image.pixelColor(0, 0), QColor("#305e91"));
        legacy.close();
    }
    QQmlEngine engine;
    QQmlComponent component(&engine);
    const QUrl chromeUrl = QUrl::fromLocalFile(QStringLiteral(REMOTE_WINDOW_CHROME_PATH));
    const QByteArray qml = QByteArrayLiteral(R"(
import QtQuick
import QtQuick.Controls
import QtQuick.Window
import ")") + chromeUrl.adjusted(QUrl::RemoveFilename).toEncoded() + QByteArrayLiteral(R"("
ApplicationWindow {
    id: owner
    width: 900; height: 700; visible: true
    flags: Qt.Window | Qt.FramelessWindowHint
    title: "PlaDesk input regression"
    header: WindowChrome {
        objectName: "chrome"
        targetWindow: owner
        z: 100
        visible: owner.visibility !== Window.FullScreen
        height: visible ? implicitHeight : 0
    }
    Rectangle { objectName: "content"; anchors.fill: parent; color: "#305e91" }
}
)");
    component.setData(qml, chromeUrl.resolved(QUrl(QStringLiteral("chrome-test.qml"))));
    std::unique_ptr<QObject> root(component.create());
    QVERIFY2(root, qPrintable(component.errorString()));
    auto *window = qobject_cast<QQuickWindow *>(root.get());
    QVERIFY(window);
    QTRY_VERIFY(window->isExposed());
    QCOMPARE(window->frameMargins(), QMargins());
    const auto findVisualItem = [](auto &&self, QQuickItem *item, const QString &name) -> QQuickItem * {
        if (item->objectName() == name)
            return item;
        for (auto *child : item->childItems())
            if (auto *found = self(self, child, name))
                return found;
        return nullptr;
    };
    auto *chrome = findVisualItem(findVisualItem, window->contentItem(), QStringLiteral("chrome"));
    auto *content = findVisualItem(findVisualItem, window->contentItem(), QStringLiteral("content"));
    auto *maximize = findVisualItem(findVisualItem, window->contentItem(), QStringLiteral("window-maximize"));
    QVERIFY(chrome && content && maximize);
    QCOMPARE(content->mapToScene(QPointF()).y(), chrome->height());
    auto *bottomEdge = findVisualItem(findVisualItem, window->contentItem(),
                                     QStringLiteral("window-resize-%1").arg(int(Qt::BottomEdge)));
    QVERIFY(bottomEdge);
    QTest::mouseMove(window, QPoint(window->width() / 2, window->height() - 2));
    QTRY_VERIFY(bottomEdge->property("containsMouse").toBool());
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        QImage image;
        const auto contentVisible = [&] {
            image = window->grabWindow();
            const QPoint pixel = QPoint(10, 80) * window->effectiveDevicePixelRatio();
            return !image.isNull() && image.size() == window->size() * window->effectiveDevicePixelRatio()
                   && image.rect().contains(pixel) &&
                   image.pixelColor(pixel) == QColor("#305e91") &&
                   image.pixelColor(QPoint(5, 10) * window->effectiveDevicePixelRatio()) == QColor("#121925");
        };
        QTRY_VERIFY(contentVisible());
        QVERIFY(image.save(QStringLiteral("/tmp/remote-window-chrome-0718.png")));
    }
    const QPoint buttonCenter = maximize->mapToScene(
        QPointF(maximize->width() / 2, maximize->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, buttonCenter);
    QTRY_COMPARE(window->visibility(), QWindow::Maximized);
    QCOMPARE(window->frameMargins(), QMargins());
    window->showFullScreen();
    QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
    QTRY_COMPARE(chrome->height(), 0.0);
    QTRY_COMPARE(content->mapToScene(QPointF()).y(), 0.0);
    window->showNormal();
    QTRY_COMPARE(window->visibility(), QWindow::Windowed);
    QTRY_COMPARE(chrome->height(), 36.0);
    QTRY_VERIFY(chrome->isVisible());
    QTRY_COMPARE(content->mapToScene(QPointF()).y(), chrome->height());
    QCOMPARE(window->frameMargins(), QMargins());
}

void RemoteFrameItemTest::fullScreenRetainsRenderedFrame() {
    if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
        QSKIP("Requires a native compositor and real swapchain, not offscreen state checks");
    QFile source(QStringLiteral(REMOTE_MAIN_QML_PATH));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QByteArray main = source.readAll();
    const qsizetype start = main.indexOf("    function requestFullScreenPresentation() {");
    const qsizetype end = main.indexOf("    function clearSelectedProfile() {", start);
    QVERIFY(start >= 0 && end > start);
    qmlRegisterType<remote::RemoteFrameItem>("RemoteRenderTest", 1, 0, "RemoteFrame");
    const QUrl chromeUrl = QUrl::fromLocalFile(QStringLiteral(REMOTE_WINDOW_CHROME_PATH));
    const QByteArray qml = QByteArrayLiteral(R"(
import QtQuick
import QtQuick.Controls
import QtQuick.Window
import RemoteRenderTest 1.0
import ")") + chromeUrl.adjusted(QUrl::RemoveFilename).toEncoded() + QByteArrayLiteral(R"("
ApplicationWindow {
    id: window
    width: 900; height: 600; visible: true; color: "#05070b"
    flags: Qt.Window | Qt.FramelessWindowHint
    property int fullScreenOwner: 0
    property bool fullscreenGeometryRecovery: false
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
    property int presentationClicks: 0
    header: WindowChrome {
        objectName: "fullscreenChrome"
        targetWindow: window
        visible: !window.isFullScreen
        height: visible ? implicitHeight : 0
        z: 100
    }
    property bool agentSessionVisible: true
    property QtObject sessionController: QtObject {
        property bool active: true
        property bool keyboardCaptured: true
        function setKeyboardCaptured(captured) { keyboardCaptured = captured }
    }
    property QtObject deviceSessionController: QtObject { property bool active: true }
    property QtObject agentRuntime: QtObject {
        property bool ready: true
        function sendReleaseAll() { return true }
    }
    property QtObject keyboardCapture: QtObject { function release() {} }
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
    RemoteFrame { objectName: "frame"; anchors.fill: parent }
    Rectangle {
        objectName: "fullscreenOverlay"
        x: 8; y: 72; width: 44; height: 44; z: 20; color: "#23c9df"
        MouseArea { anchors.fill: parent; onClicked: window.presentationClicks += 1 }
    }
)") + main.mid(start, end - start) + "\n}";
    QQmlEngine engine;
    remote::platform::WindowPresentationController presentationController;
    engine.rootContext()->setContextProperty(
        QStringLiteral("remoteDeferDesktopMinimize"),
        QGuiApplication::platformName() == QStringLiteral("xcb"));
    engine.rootContext()->setContextProperty(QStringLiteral("remoteBorderlessFullScreen"), false);
    engine.rootContext()->setContextProperty(QStringLiteral("windowPresentationController"),
                                             &presentationController);
    QQmlComponent component(&engine);
    component.setData(qml, chromeUrl.resolved(QUrl(QStringLiteral("frame-fullscreen-test.qml"))));
    std::unique_ptr<QObject> root(component.create());
    QVERIFY2(root, qPrintable(component.errorString()));
    auto *window = qobject_cast<QQuickWindow *>(root.get());
    QVERIFY(window);
    presentationController.setWindow(window);
    if (qEnvironmentVariableIsSet("REMOTE_RENDER_TEST_SCREEN_INDEX")) {
        bool valid = false;
        const int screenIndex = qEnvironmentVariableIntValue(
            "REMOTE_RENDER_TEST_SCREEN_INDEX", &valid);
        QVERIFY(valid && screenIndex >= 0 && screenIndex < QGuiApplication::screens().size());
        QScreen *screen = QGuiApplication::screens().at(screenIndex);
        window->setScreen(screen);
        if (QGuiApplication::platformName() == QStringLiteral("xcb")) {
            window->setPosition(screen->geometry().topLeft() + QPoint(40, 40));
            QTRY_COMPARE(window->screen(), screen);
        }
    }
    new remote::platform::WindowPresentationGuard(window);
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        QVERIFY(window->requestedFormat().alphaBufferSize() > 0);
        QVERIFY(remote::platform::keepWindowComposited(window));
    }
    auto *item = root->findChild<remote::RemoteFrameItem *>(QStringLiteral("frame"));
    QVERIFY(item);
    auto *overlay = root->findChild<QQuickItem *>(QStringLiteral("fullscreenOverlay"));
    QVERIFY(overlay);
    QImage frame(800, 600, QImage::Format_RGB32);
    frame.fill(QColor("#cc4030"));
    QPainter painter(&frame);
    painter.fillRect(400, 0, 400, 600, QColor("#35a060"));
    painter.end();
    QVERIFY(QMetaObject::invokeMethod(item, "setFrame", Q_ARG(QImage, frame)));
    // Real remote sessions keep delivering frames during native configure and
    // minimize events. Exercise that path, not only a static texture.
    QTimer incomingFrames;
    connect(&incomingFrames, &QTimer::timeout, item, [item, frame] {
        QMetaObject::invokeMethod(item, "setFrame", Q_ARG(QImage, frame));
    });
    incomingFrames.start(16);
    QImage captured;
    const auto pixelFailure = [&] {
        captured.save(QStringLiteral("/tmp/remote-frame-render-failure.png"));
        return QStringLiteral("Window=%1x%2 item=%3x%4 image=%5x%6 DPR=%7 exposed=%8")
            .arg(window->width()).arg(window->height()).arg(item->width()).arg(item->height())
            .arg(captured.width()).arg(captured.height()).arg(window->effectiveDevicePixelRatio())
            .arg(window->isExposed());
    };
    const auto pixelsPresent = [&] {
        captured = window->grabWindow();
        if (captured.isNull())
            return false;
        // Native geometry changes before the render thread has resized its
        // swapchain. Do not accept an old-size readback as a completed resize.
        const QSize expectedPixels = window->size() * window->effectiveDevicePixelRatio();
        if (captured.size() != expectedPixels || !window->isExposed())
            return false;
        // Check the real RemoteFrame GPU texture and a separate UI overlay.
        const QColor left = captured.pixelColor(captured.width() * 2 / 5, captured.height() / 2);
        const QColor right = captured.pixelColor(captured.width() * 3 / 5, captured.height() / 2);
        const QPoint overlayPixel = overlay->mapToScene(QPointF(12, 13)).toPoint()
                                    * window->effectiveDevicePixelRatio();
        const QColor headerPixel = window->visibility() == QWindow::FullScreen
            ? QColor("#05070b") : QColor("#121925");
        return left == QColor("#cc4030") && right == QColor("#35a060")
            && captured.rect().contains(overlayPixel)
            && captured.pixelColor(overlayPixel) == QColor("#23c9df")
            && captured.pixelColor(QPoint(5, 10) * window->effectiveDevicePixelRatio()) == headerPixel;
    };
    QTRY_VERIFY(window->isExposed());
    QTRY_VERIFY2(pixelsPresent(), qPrintable(pixelFailure()));
    const auto clickOverlay = [&] {
        const int count = window->property("presentationClicks").toInt();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                         overlay->mapToScene(QPointF(22, 22)).toPoint());
        return window->property("presentationClicks").toInt() == count + 1;
    };
    for (int cycle = 0; cycle < 4; ++cycle) {
        const auto restoredVisibility = cycle == 3 ? QWindow::Maximized : QWindow::Windowed;
        if (cycle == 3) {
            window->showMaximized();
            QTRY_COMPARE(window->visibility(), QWindow::Maximized);
            QTRY_VERIFY2(pixelsPresent(), qPrintable(pixelFailure()));
        }
        qInfo("Rendering fullscreen/restore cycle %d", cycle + 1);
        QVERIFY(QMetaObject::invokeMethod(window, "enterFullScreen"));
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
            QTRY_COMPARE(window->size(), window->screen()->geometry().size());
        QTRY_VERIFY2(pixelsPresent(), qPrintable(pixelFailure()));
        QVERIFY2(clickOverlay(), "Fullscreen UI no longer receives clicks");
        if (cycle == 0 && qEnvironmentVariableIsSet("REMOTE_RENDER_TEST_SCREENSHOT"))
            QVERIFY(captured.save(qEnvironmentVariable("REMOTE_RENDER_TEST_SCREENSHOT")));
        QVERIFY(QMetaObject::invokeMethod(window, "returnToLocalDesktop"));
        QTRY_COMPARE(window->visibility(), QWindow::Minimized);
        QTRY_VERIFY(!window->property("desktopReturnInProgress").toBool());
        QTest::qWait(220);
        window->showNormal();
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QTRY_VERIFY(window->isExposed());
        if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
            QTRY_COMPARE(window->size(), window->screen()->geometry().size());
        QTRY_VERIFY2(pixelsPresent(), qPrintable(pixelFailure()));
        QVERIFY2(clickOverlay(), "Restored fullscreen UI no longer receives clicks");
        QVERIFY(QMetaObject::invokeMethod(window, "leaveFullScreen"));
        QTRY_COMPARE(window->visibility(), restoredVisibility);
        if (restoredVisibility == QWindow::Windowed
            && QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
            QTRY_VERIFY(window->width() < window->screen()->geometry().width());
        QTRY_VERIFY2(pixelsPresent(), qPrintable(pixelFailure()));
        QVERIFY2(clickOverlay(), "Windowed UI no longer receives clicks");
    }
    // Match the application's persistent graphics policy. Qt 6.4/NVIDIA's
    // force-destroyed Vulkan context path can reuse invalid Wayland feedback
    // objects; ordinary fullscreen/desktop transitions must not exercise it.
    QVERIFY(window->isPersistentGraphics());
    QVERIFY(window->isPersistentSceneGraph());
    window->hide();
    QTest::qWait(150);
    window->show();
    QTRY_VERIFY(window->isExposed());
    QTRY_VERIFY2(pixelsPresent(), qPrintable(pixelFailure()));
}

void RemoteFrameItemTest::fullScreenExposureRecoveryIsBounded() {
    if (!remote::platform::WindowPresentationGuard::supportsRecovery())
        QSKIP("Recovery applies only to Qt 6.4 native Wayland/Vulkan");
#if defined(REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY)
    QQuickWindow window;
    window.setFlags(Qt::Window | Qt::FramelessWindowHint);
    window.resize(900, 600);
    window.setColor(QColor("#305e91"));
    remote::platform::WindowPresentationGuard guard(&window);
    QSignalSpy recoveries(&guard, &remote::platform::WindowPresentationGuard::recoveryRequested);
    const auto injectExposure = [&window](bool exposed) {
        QWindowSystemInterfacePrivate::ExposeEvent event(
            &window, exposed ? QRegion(QRect(QPoint(), window.size())) : QRegion());
        event.isExposed = exposed;
        QGuiApplicationPrivate::processExposeEvent(&event);
    };
    window.show();
    QTRY_VERIFY(window.isExposed());
    // The headless compositor has no physical keyboard seat. Supply the Qt
    // activation event as part of fault injection, not hardware-input proof.
    QWindowSystemInterface::handleWindowActivated(&window);
    QTRY_VERIFY(window.isActive());
    QTest::qWait(250); // Drain initial configure/frame callbacks before injection.
    injectExposure(false);
    QTRY_VERIFY(!window.isExposed());
    QTest::qWait(1100);
    QCOMPARE(recoveries.count(), 0); // Never force exposure for an ordinary window.
    injectExposure(true);
    QTRY_VERIFY(window.isExposed());

    window.showFullScreen();
    QTRY_COMPARE(window.visibility(), QWindow::FullScreen);
    QWindowSystemInterface::handleWindowActivated(&window);
    QTRY_VERIFY(window.isActive());
    QTRY_VERIFY(window.isExposed());
    QTest::qWait(250);
    QWindowSystemInterface::handleWindowActivated(nullptr);
    QTRY_VERIFY(!window.isActive());
    injectExposure(false);
    QTRY_VERIFY(!window.isExposed());
    QTest::qWait(1100);
    QCOMPARE(recoveries.count(), 0); // Background fullscreen must stay obscured.
    injectExposure(true);
    QTRY_VERIFY(window.isExposed());
    QWindowSystemInterface::handleWindowActivated(&window);
    QTRY_VERIFY(window.isActive());
    for (int attempt = 1; attempt <= 2; ++attempt) {
        injectExposure(false);
        QTRY_VERIFY(!window.isExposed());
        QTRY_COMPARE(recoveries.count(), attempt);
        QTRY_VERIFY(window.isExposed());
        QImage image;
        const auto presented = [&] {
            image = window.grabWindow();
            return !image.isNull() && image.size() == window.size() * window.effectiveDevicePixelRatio()
                && image.pixelColor(image.width() / 2, image.height() / 2) == QColor("#305e91");
        };
        QTRY_VERIFY(presented());
        QCOMPARE(window.visibility(), QWindow::FullScreen);
    }
    // A repeated failure must not start an endless exposure/rendering loop.
    injectExposure(false);
    QTRY_VERIFY(!window.isExposed());
    QTest::qWait(1600);
    QCOMPARE(recoveries.count(), 2);
    QVERIFY(!window.isExposed());
    injectExposure(true);
    QTRY_VERIFY(window.isExposed());
    window.showMinimized();
    QTRY_COMPARE(window.visibility(), QWindow::Minimized);
    QTest::qWait(1100);
    QCOMPARE(recoveries.count(), 2);
#endif
}

void RemoteFrameItemTest::initTestCase() {
    QVERIFY(m_settingsDirectory.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("RemoteFrameItemTests"));
    QCoreApplication::setApplicationName(QStringLiteral("lifecycle"));
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_settingsDirectory.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
}

void RemoteFrameItemTest::agentInputMapsContentAndReleasesOnce() {
    auto components = std::make_unique<AgentComponents>();
    AgentComponents *capture = components.get();
    remote::agent::AgentRemoteRuntime runtime(nullptr, std::move(components));
    remote::agent::AgentTransport transport(remote::agent::AgentPeerRole::Controller);
    QVERIFY(runtime.handoff(&transport, remote::agent::AgentPeerRole::Controller, 1));
    TestRemoteFrameItem item;
    item.setWidth(200);
    item.setHeight(100);
    item.setAgentRuntime(&runtime);
    capture->publish(QImage(100, 100, QImage::Format_RGB32));
    QTRY_VERIFY(item.hasFrame());

    QHoverEvent hover(QEvent::HoverMove, QPointF(100, 50), QPointF(100, 50), QPointF(100, 50));
    item.hover(&hover);
    QCOMPARE(capture->moves.last(), QPoint(32768, 32768));
    QHoverEvent black(QEvent::HoverMove, QPointF(10, 50), QPointF(10, 50), QPointF(10, 50));
    item.hover(&black);
    QCOMPARE(capture->moves.size(), 1);
    QMouseEvent left(QEvent::MouseButtonPress, QPointF(100, 50), QPointF(100, 50), QPointF(100, 50),
                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    item.press(&left);
    QCOMPARE(capture->buttons.last(), QPoint(1, 1));
    QMouseEvent right(QEvent::MouseButtonPress, QPointF(100, 50), QPointF(100, 50),
                      QPointF(100, 50), Qt::RightButton, Qt::LeftButton | Qt::RightButton,
                      Qt::NoModifier);
    item.press(&right);
    QCOMPARE(capture->buttons.last(), QPoint(3, 5));
    QVERIFY(QMetaObject::invokeMethod(&item, "refreshPresentation"));
    QVERIFY(item.hasFrame());
    QCOMPARE(capture->releases, 0);
    QWheelEvent wheel(QPointF(100, 50), QPointF(100, 50), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    item.wheel(&wheel);
    QVERIFY(!capture->wheels.isEmpty());
    QKeyEvent known(QEvent::KeyPress, Qt::Key_D, Qt::MetaModifier, QStringLiteral("d"));
    item.keyPress(&known);
    QVERIFY(capture->keys.contains(0x07));
    QCOMPARE(capture->texts.size(), 0);
    QInputMethodEvent committed;
    committed.setCommitString(QStringLiteral("中文输入"));
    item.inputMethod(&committed);
    QCOMPARE(capture->texts, QList<QByteArray>{QStringLiteral("中文输入").toUtf8()});
    QVERIFY(committed.isAccepted());
    QFocusEvent loss(QEvent::FocusOut);
    item.focusOut(&loss);
    QCOMPARE(capture->releases, 1);
    capture->publish({});
    QCOMPARE(capture->releases, 1);
}

void RemoteFrameItemTest::agentSuperShortcutForwardsPressAndRelease() {
    auto components = std::make_unique<AgentComponents>();
    auto *capture = components.get();
    remote::agent::AgentRemoteRuntime runtime(nullptr, std::move(components));
    remote::agent::AgentTransport transport(remote::agent::AgentPeerRole::Controller);
    QVERIFY(runtime.handoff(&transport, remote::agent::AgentPeerRole::Controller, 1));
    TestRemoteFrameItem item;
    item.setSize({200, 100});
    item.setAgentRuntime(&runtime);
    QImage frame(200, 100, QImage::Format_RGB32);
    frame.fill(Qt::black);
    capture->publish(frame);
    QTRY_VERIFY(item.hasFrame());
    for (const int key : {int(Qt::Key_Super_L), int(Qt::Key_Super_R)}) {
        capture->keyActions.clear();
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
        QKeyEvent dDown(QEvent::KeyPress, Qt::Key_D, Qt::MetaModifier, QStringLiteral("d"));
        QKeyEvent dUp(QEvent::KeyRelease, Qt::Key_D, Qt::MetaModifier);
        QKeyEvent up(QEvent::KeyRelease, key, Qt::NoModifier);
        item.keyPress(&down);
        item.keyPress(&dDown);
        item.keyRelease(&dUp);
        item.keyRelease(&up);
        const quint16 usage = key == Qt::Key_Super_L ? 0xe3 : 0xe7;
        using remote::agent::AgentKeyAction;
        const QList<QPair<quint16, int>> expected = {
            {usage, int(AgentKeyAction::Press)}, {0x07, int(AgentKeyAction::Press)},
            {0x07, int(AgentKeyAction::Release)}, {usage, int(AgentKeyAction::Release)}};
        QCOMPARE(capture->keyActions, expected);
        QVERIFY(down.isAccepted());
        QVERIFY(up.isAccepted());
        QVERIFY(capture->texts.isEmpty());
    }
    QFocusEvent loss(QEvent::FocusOut);
    item.focusOut(&loss);
    QCOMPARE(capture->releases, 1);
}

void RemoteFrameItemTest::switchingAgentSourceClearsOldFrame() {
    remote::agent::AgentRemoteRuntime runtime(nullptr);
    remote::RemoteFrameItem item;
    item.setAgentRuntime(&runtime);
    QVERIFY(item.session() == nullptr);
    QVERIFY(item.agentRuntime() == &runtime);
    QVERIFY(item.metaObject()->indexOfProperty("agentRuntime") >= 0);

    const QImage frame(32, 18, QImage::Format_RGB32);
    QVERIFY(publishAgentFrame(runtime, frame));
    QVERIFY(item.hasFrame());

    remote::SessionController session;
    item.setSession(&session);
    QVERIFY(item.agentRuntime() == nullptr);
    QVERIFY(!item.hasFrame());
    QVERIFY(publishAgentFrame(runtime, frame));
    QVERIFY(!item.hasFrame());
}

void RemoteFrameItemTest::switchingSessionClearsOldFrame() {
    remote::SessionController firstSession;
    remote::SessionController secondSession;
    remote::RemoteFrameItem item;
    item.setSession(&firstSession);

    QSignalSpy framePresenceSpy(&item, &remote::RemoteFrameItem::hasFrameChanged);
    const QImage oldFrame(32, 18, QImage::Format_RGB32);
    QVERIFY(publishFrame(firstSession, oldFrame));
    QVERIFY(item.hasFrame());
    QCOMPARE(framePresenceSpy.count(), 1);

    framePresenceSpy.clear();
    item.setSession(&secondSession);

    QVERIFY(!item.hasFrame());
    QCOMPARE(framePresenceSpy.count(), 1);

    // A queued frame from the detached session must not revive stale content.
    QVERIFY(publishFrame(firstSession, oldFrame));
    QVERIFY(!item.hasFrame());
    QCOMPARE(framePresenceSpy.count(), 1);
}

void RemoteFrameItemTest::nonConnectedStateChangeClearsFrame() {
    remote::SessionController session;
    remote::RemoteFrameItem item;
    item.setSession(&session);

    const QImage frame(32, 18, QImage::Format_RGB32);
    QVERIFY(publishFrame(session, frame));
    QVERIFY(item.hasFrame());
    QCOMPARE(session.state(), remote::SessionController::State::Idle);

    QSignalSpy framePresenceSpy(&item, &remote::RemoteFrameItem::hasFrameChanged);
    QVERIFY(publishStateChange(session));

    QVERIFY(!item.hasFrame());
    QCOMPARE(framePresenceSpy.count(), 1);

    // Repeated non-connected states are idempotent for the hasFrame property.
    QVERIFY(publishStateChange(session));
    QCOMPARE(framePresenceSpy.count(), 1);
}

void RemoteFrameItemTest::noFrameProducesNoSceneGraphNode() {
    TestRemoteFrameItem item;
    QVERIFY(!item.hasFrame());
    QCOMPARE(item.renderWithoutWindow(), nullptr);
}

void RemoteFrameItemTest::appliesRemoteCursorStates() {
    remote::SessionController session;
    remote::RemoteFrameItem item;
    item.setSession(&session);

    QImage cursorImage(7, 5, QImage::Format_ARGB32);
    cursorImage.fill(Qt::red);
    emit session.remoteCursorImage(cursorImage, 3, 2);
    QCOMPARE(item.cursor().hotSpot(), QPoint(3, 2));
    QCOMPARE(item.cursor().pixmap().size(), QSize(7, 5));

    emit session.remoteCursorHidden();
    QCOMPARE(item.cursor().shape(), Qt::BlankCursor);

    emit session.remoteCursorDefault();
    QCOMPARE(item.cursor().shape(), Qt::ArrowCursor);
}

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))
        && qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    remote::platform::selectCompositorVulkanDevice();
    remote::platform::prepareWindowPresentation();
    RemoteFrameItemTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_remoteframeitem.moc"
