#include "agent/AgentAccountController.h"
#include "agent/AgentApiClient.h"
#include "agent/AgentFileTransferController.h"
#include "agent/AgentQtInputMapper.h"
#include "agent/AgentRemoteRuntime.h"
#include "agent/AgentSessionController.h"
#include "config/ApplicationIdentity.h"
#include "config/ServerConfiguration.h"
#include "core/SessionController.h"
#include "diagnostics/BenchmarkRunner.h"
#include "platform/KeyboardCapture.h"
#include "platform/WindowPresentationPolicy.h"
#include "platform/WindowPresentationGuard.h"
#include "platform/WaylandVulkanDevice.h"
#include "render/RemoteFrameItem.h"
#include "ui/ApplicationIcon.h"
#include "update/UpdateController.h"
#if defined(Q_OS_WIN)
#include "host/WindowsHostPresence.h"
#include "ui/WindowsTrayController.h"
#endif

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QTimer>

#if defined(Q_OS_WIN)
#include <QApplication>
#else
#include <QGuiApplication>
#endif

#include <memory>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QVulkanFunctions>
#include <QVulkanInstance>

#include <algorithm>
#include <vector>
#endif

#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
#include <wayland-client.h>

#include <cstring>
#endif

namespace {

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
int waylandOutputCount() {
    wl_display *display = wl_display_connect(nullptr);
    if (!display)
        return 0;
    wl_registry *registry = wl_display_get_registry(display);
    if (!registry) {
        wl_display_disconnect(display);
        return 0;
    }
    int outputs = 0;
    const wl_registry_listener listener = {
        [](void *data, wl_registry *, uint32_t, const char *interface, uint32_t) {
            if (std::strcmp(interface, wl_output_interface.name) == 0)
                ++*static_cast<int *>(data);
        },
        [](void *, wl_registry *, uint32_t) {}
    };
    wl_registry_add_listener(registry, &listener, &outputs);
    if (wl_display_roundtrip(display) < 0)
        outputs = 0;
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return outputs;
}
#endif

bool chooseLinuxPresentationPlatform(int argc, char *argv[]) {
#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
    for (int index = 1; index < argc; ++index) {
        const QString argument = QString::fromLocal8Bit(argv[index]);
        if (argument == QStringLiteral("--mobile-preview") ||
            argument.startsWith(QStringLiteral("--mobile-preview-screenshot")))
            return false;
    }
    const bool waylandSession = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") &&
                                qEnvironmentVariable("XDG_SESSION_TYPE") ==
                                    QStringLiteral("wayland");
    const bool userOverride = qEnvironmentVariableIsSet("QT_QPA_PLATFORM") ||
                              qEnvironmentVariableIsSet("QSG_RHI_BACKEND") ||
                              qEnvironmentVariableIsSet("REMOTE_FORCE_NATIVE_WAYLAND");
    if (!waylandSession || userOverride)
        return false;
    const int outputs = waylandOutputCount();
    if (!remote::platform::shouldUseXWaylandPresentation(
            waylandSession, !qEnvironmentVariableIsEmpty("DISPLAY"),
            QFileInfo::exists(QStringLiteral("/proc/driver/nvidia/version")),
            outputs, userOverride))
        return false;
    // Qt 6.4 Wayland/OpenGL can produce a black fullscreen surface on this
    // multi-output NVIDIA path. XWayland/GLX keeps GPU rendering and passed
    // actual pixel readback across both monitors and repeated transitions.
    qputenv("QT_QPA_PLATFORM", "xcb");
    if (!qEnvironmentVariableIsSet("__GLX_VENDOR_LIBRARY_NAME"))
        qputenv("__GLX_VENDOR_LIBRARY_NAME", "nvidia");
    qInfo("NVIDIA Wayland with %d outputs: using GPU XWayland/OpenGL presentation", outputs);
    return true;
#else
    Q_UNUSED(argc)
    Q_UNUSED(argv)
    return false;
#endif
}

std::size_t hardwareVulkanDeviceCount() {
#if QT_CONFIG(vulkan)
    QVulkanInstance instance;
    instance.setApiVersion(QVersionNumber(1, 0));
    if (!instance.create())
        return 0;

    QVulkanFunctions *functions = instance.functions();
    if (!functions)
        return 0;

    uint32_t deviceCount = 0;
    if (functions->vkEnumeratePhysicalDevices(instance.vkInstance(), &deviceCount, nullptr) !=
            VK_SUCCESS ||
        deviceCount == 0) {
        return 0;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    if (functions->vkEnumeratePhysicalDevices(instance.vkInstance(), &deviceCount,
                                              devices.data()) != VK_SUCCESS) {
        return 0;
    }
    devices.resize(deviceCount);
    return static_cast<std::size_t>(
        std::count_if(devices.cbegin(), devices.cend(), [functions](VkPhysicalDevice device) {
            VkPhysicalDeviceProperties properties{};
            functions->vkGetPhysicalDeviceProperties(device, &properties);
            return properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                   properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ||
                   properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU;
        }));
#else
    return 0;
#endif
}
#endif

} // namespace

int main(int argc, char *argv[]) {
    bool xwaylandPresentation = false;
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    xwaylandPresentation = chooseLinuxPresentationPlatform(argc, argv);
#endif
#if defined(Q_OS_WIN)
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
#else
    QGuiApplication app(argc, argv);
#endif
    QCoreApplication::setApplicationName(QStringLiteral("PlaDesk"));
    QCoreApplication::setApplicationVersion(QStringLiteral(REMOTE_APP_VERSION));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("PlaDesk"));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.remote.rdp"));
    QGuiApplication::setWindowIcon(remote::ui::applicationIcon());

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("PlaDesk RDP and Agent client"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption benchmarkProfile(
        QStringLiteral("benchmark-profile"),
        QStringLiteral("Run a headless benchmark using a saved profile UUID."),
        QStringLiteral("uuid"));
    const QCommandLineOption listProfiles(
        QStringLiteral("list-profiles"),
        QStringLiteral("List saved profile UUIDs for headless benchmarks."));
    const QCommandLineOption benchmarkWidth(QStringLiteral("benchmark-width"),
                                            QStringLiteral("Benchmark desktop width."),
                                            QStringLiteral("pixels"), QStringLiteral("1920"));
    const QCommandLineOption benchmarkHeight(QStringLiteral("benchmark-height"),
                                             QStringLiteral("Benchmark desktop height."),
                                             QStringLiteral("pixels"), QStringLiteral("1080"));
    const QCommandLineOption benchmarkSeconds(QStringLiteral("benchmark-seconds"),
                                              QStringLiteral("Benchmark duration."),
                                              QStringLiteral("seconds"), QStringLiteral("20"));
    const QCommandLineOption mobilePreview(
        QStringLiteral("mobile-preview"),
        QStringLiteral("Preview the Android Qt Quick shell on a desktop build."));
    const QCommandLineOption mobilePreviewScreenshot(
        QStringLiteral("mobile-preview-screenshot"),
        QStringLiteral("Save an Android shell preview and exit."), QStringLiteral("path"));
    const QCommandLineOption mobilePreviewSize(
        QStringLiteral("mobile-preview-size"),
        QStringLiteral("Android shell preview size as WIDTHxHEIGHT."),
        QStringLiteral("size"), QStringLiteral("412x820"));
    const QCommandLineOption updateUiPreview(
        QStringLiteral("update-ui-preview"),
        QStringLiteral("Preview the Windows update card for visual validation."));
    const QCommandLineOption installServerConfiguration(
        QStringLiteral("install-server-config"),
        QStringLiteral("Validate and install a PlaDesk server trust bundle."),
        QStringLiteral("remote-server.json"));
    parser.addOptions({listProfiles, benchmarkProfile, benchmarkWidth, benchmarkHeight,
                       benchmarkSeconds, mobilePreview, mobilePreviewScreenshot,
                       mobilePreviewSize, updateUiPreview,
                       installServerConfiguration});
    parser.process(app);
    // Resolve legacy storage after --help and --version have used the product name.
    remote::config::setApplicationIdentity();

    const bool mobilePreviewRequested =
        parser.isSet(mobilePreview) || parser.isSet(mobilePreviewScreenshot);
    QSize mobilePreviewWindowSize(412, 820);
    if (mobilePreviewRequested) {
        const QStringList parts = parser.value(mobilePreviewSize).toLower().split(QLatin1Char('x'));
        bool widthOk = false;
        bool heightOk = false;
        const int width = parts.size() == 2 ? parts.at(0).toInt(&widthOk) : 0;
        const int height = parts.size() == 2 ? parts.at(1).toInt(&heightOk) : 0;
        if (!widthOk || !heightOk || width < 320 || height < 320 || width > 2048 ||
            height > 2048) {
            qCritical("Invalid mobile preview size; expected WIDTHxHEIGHT between 320 and 2048");
            return EXIT_FAILURE;
        }
        mobilePreviewWindowSize = QSize(width, height);
    }

    if (parser.isSet(installServerConfiguration)) {
        QString installedPath;
        QString configurationError;
        if (!remote::config::ServerConfigurationLoader::installUserConfiguration(
                parser.value(installServerConfiguration), &installedPath, &configurationError)) {
            qCritical().noquote() << configurationError;
            return EXIT_FAILURE;
        }
        qInfo().noquote() << QStringLiteral("服务器配置已安装到 %1；请重新启动 PlaDesk。")
                                 .arg(installedPath);
        return EXIT_SUCCESS;
    }

    if (parser.isSet(listProfiles))
        return remote::listBenchmarkProfiles();

    if (parser.isSet(benchmarkProfile)) {
        bool widthOk = false;
        bool heightOk = false;
        bool secondsOk = false;
        const int width = parser.value(benchmarkWidth).toInt(&widthOk);
        const int height = parser.value(benchmarkHeight).toInt(&heightOk);
        const int seconds = parser.value(benchmarkSeconds).toInt(&secondsOk);
        if (!widthOk || !heightOk || !secondsOk || width < 640 || width > 8192 || height < 480 ||
            height > 8192 || seconds < 1 || seconds > 3600) {
            qCritical("Invalid benchmark dimensions or duration");
            return EXIT_FAILURE;
        }
        return remote::runBenchmark(app, {parser.value(benchmarkProfile), width, height, seconds});
    }

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (mobilePreviewRequested && qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND")) {
        // The desktop mobile shell is a deterministic layout/interaction
        // preview. Software rendering lets CI/Xvfb capture it without changing
        // the GPU-accelerated production desktop or Android paths.
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        qInfo("Using software rendering for the Android shell preview");
    } else if (xwaylandPresentation) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    } else if (qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND")) {
        const std::size_t hardwareGpuCount = hardwareVulkanDeviceCount();
        const qsizetype screenCount = QGuiApplication::screens().size();
        if (remote::platform::shouldPreferVulkan(screenCount, hardwareGpuCount)) {
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
            qInfo("Using Vulkan for Qt Quick presentation");
        } else if (screenCount > 1 || hardwareGpuCount > 1) {
            // Never force Vulkan across a multi-monitor/hybrid-GPU desktop.
            // The compositor's EGL vendor is selected below so OpenGL does not
            // silently fall back to llvmpipe on an NVIDIA Wayland session.
            QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
            qInfo("Multiple screens or GPUs detected; using OpenGL for Qt Quick presentation");
        }
    }
#endif
    if (QQuickWindow::graphicsApi() == QSGRendererInterface::Vulkan)
        remote::platform::selectCompositorVulkanDevice();
    else if (QQuickWindow::graphicsApi() == QSGRendererInterface::OpenGL)
        remote::platform::selectCompositorOpenGlVendor();
    remote::platform::prepareWindowPresentation();
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    remote::SessionController sessionController;
    remote::KeyboardCapture keyboardCapture;
    remote::agent::AgentApiClient agentApiClient;
    remote::update::UpdateController updateController;
    remote::config::ServerConfiguration serverConfiguration;
    QString trustError;
    if (!remote::config::ServerConfigurationLoader::load(&serverConfiguration, &trustError) ||
        !agentApiClient.setEndpoint(serverConfiguration.origin, &trustError) ||
        !agentApiClient.setTrustedCaCertificate(serverConfiguration.caCertificatePem,
                                                &trustError) ||
        !updateController.setOrigin(serverConfiguration.origin, &trustError) ||
        !updateController.setTrustedCaCertificate(serverConfiguration.caCertificatePem,
                                                  &trustError)) {
        serverConfiguration.caCertificatePem.fill('\0');
        qCritical().noquote() << trustError;
        return EXIT_FAILURE;
    }
    if (!updateController.setReleaseSigningPublicKey(
            serverConfiguration.updateSigningPublicKey, &trustError)) {
        qWarning().noquote() << trustError;
    }
    serverConfiguration.caCertificatePem.fill('\0');
    qInfo().noquote() << QStringLiteral("Loaded server trust configuration from %1")
                             .arg(serverConfiguration.sourcePath);
    if (parser.isSet(updateUiPreview))
        updateController.showUiPreview();
    QSettings agentAccountSettings;
    if (!serverConfiguration.expectedServerId.isEmpty())
        agentAccountSettings.setValue(QStringLiteral("agent/account/serverId"),
                                      serverConfiguration.expectedServerId);
    remote::agent::AgentAccountController agentAccountController(
        &agentApiClient, nullptr, &agentAccountSettings);
    remote::agent::AgentSessionController agentSessionController(&agentAccountController);
#if defined(Q_OS_WIN)
    QTimer agentHostPresenceTimer;
    QElapsedTimer agentHostStartupGrace;
    bool hostServiceWasRunning = false;
    const auto updateIncomingOwnership = [&agentSessionController, &agentHostStartupGrace,
                                          &hostServiceWasRunning] {
        const bool agentReady = remote::host::WindowsAgentHostPresence::isRunning();
        const bool serviceRunning = remote::host::WindowsAgentHostPresence::isServiceRunning();
        if (serviceRunning && !hostServiceWasRunning)
            agentHostStartupGrace.restart();
        hostServiceWasRunning = serviceRunning;
        const bool waitingForAgent = serviceRunning && agentHostStartupGrace.isValid() &&
                                     agentHostStartupGrace.elapsed() < 10'000;
        agentSessionController.setIncomingPollingEnabled(!agentReady && !waitingForAgent);
    };
    QObject::connect(&agentHostPresenceTimer, &QTimer::timeout, &app, updateIncomingOwnership);
    updateIncomingOwnership();
    agentHostPresenceTimer.start(500);
#endif
    remote::agent::AgentRemoteRuntime agentRemoteRuntime(&agentSessionController);
    remote::agent::AgentFileTransferController agentFileTransfer(&agentSessionController);
    remote::platform::WindowPresentationController windowPresentationController;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("sessionController"),
                                             &sessionController);
    engine.rootContext()->setContextProperty(QStringLiteral("keyboardCapture"), &keyboardCapture);
    engine.rootContext()->setContextProperty(QStringLiteral("agentAccountController"),
                                             &agentAccountController);
    engine.rootContext()->setContextProperty(QStringLiteral("agentSessionController"),
                                             &agentSessionController);
    engine.rootContext()->setContextProperty(QStringLiteral("agentRemoteRuntime"),
                                             &agentRemoteRuntime);
    engine.rootContext()->setContextProperty(QStringLiteral("agentFileTransfer"),
                                             &agentFileTransfer);
    engine.rootContext()->setContextProperty(QStringLiteral("updateController"), &updateController);
    engine.rootContext()->setContextProperty(QStringLiteral("remoteAppVersion"),
                                             QCoreApplication::applicationVersion());
    engine.rootContext()->setContextProperty(QStringLiteral("remoteClientWindowChrome"),
                                             remote::platform::usesClientWindowChrome() ||
                                                 xwaylandPresentation);
    engine.rootContext()->setContextProperty(QStringLiteral("remoteDeferDesktopMinimize"),
                                             xwaylandPresentation);
    engine.rootContext()->setContextProperty(QStringLiteral("remoteBorderlessFullScreen"),
                                             xwaylandPresentation);
    engine.rootContext()->setContextProperty(QStringLiteral("windowPresentationController"),
                                             &windowPresentationController);
    QObject::connect(
        &keyboardCapture, &remote::KeyboardCapture::keyEvent, &app,
        [&sessionController, &agentSessionController, &agentRemoteRuntime](
            const int qtKey, const bool pressed, const bool autoRepeat, const QString &text) {
            if (sessionController.active()) {
                sessionController.sendKey(qtKey, pressed, autoRepeat, text);
                return;
            }
            if (!agentSessionController.active() || !agentRemoteRuntime.ready() ||
                !agentRemoteRuntime.receiving()) {
                return;
            }
            const auto input = remote::agent::AgentQtInputMapper::keyInput(qtKey, Qt::NoModifier, 0,
                                                                           pressed, autoRepeat);
            if (input) {
                static_cast<void>(agentRemoteRuntime.sendUsbHidKey(
                    input->usage, input->modifiers, static_cast<int>(input->action)));
            } else if (pressed && !autoRepeat) {
                const auto committed = remote::agent::AgentQtInputMapper::committedText(text);
                if (committed)
                    static_cast<void>(agentRemoteRuntime.sendText(text));
            }
        });
    QObject::connect(
        &keyboardCapture, &remote::KeyboardCapture::releaseShortcutTriggered, &app,
        [&sessionController, &agentSessionController, &agentRemoteRuntime, &keyboardCapture] {
            if (sessionController.active())
                sessionController.setKeyboardCaptured(false);
            if (agentSessionController.active() && agentRemoteRuntime.ready() &&
                agentRemoteRuntime.receiving()) {
                static_cast<void>(agentRemoteRuntime.sendReleaseAll());
            }
            keyboardCapture.release();
        });

    const auto agentOwnsKeyboard = [&agentSessionController, &agentRemoteRuntime] {
        return agentSessionController.active() && agentRemoteRuntime.ready() &&
               agentRemoteRuntime.receiving();
    };
    const auto updateKeyboardCapture = [&sessionController, &keyboardCapture, &engine,
                                        &agentOwnsKeyboard] {
        if (engine.rootObjects().isEmpty())
            return;
        auto *window = qobject_cast<QWindow *>(engine.rootObjects().constFirst());
        const bool rdpOwnsKeyboard =
            sessionController.active() && sessionController.keyboardCaptured();
        if ((rdpOwnsKeyboard || agentOwnsKeyboard()) && QGuiApplication::focusWindow() == window)
            static_cast<void>(keyboardCapture.capture(window));
        else
            keyboardCapture.release();
    };
    QObject::connect(&sessionController, &remote::SessionController::stateChanged, &keyboardCapture,
                     updateKeyboardCapture);
    QObject::connect(&sessionController, &remote::SessionController::keyboardCapturedChanged,
                     &keyboardCapture, updateKeyboardCapture);
    QObject::connect(&agentSessionController, &remote::agent::AgentSessionController::stateChanged,
                     &keyboardCapture, updateKeyboardCapture);
    QObject::connect(&agentRemoteRuntime, &remote::agent::AgentRemoteRuntime::readyChanged,
                     &keyboardCapture, updateKeyboardCapture);
    QObject::connect(&agentRemoteRuntime, &remote::agent::AgentRemoteRuntime::receivingChanged,
                     &keyboardCapture, updateKeyboardCapture);
    QObject::connect(&app, &QGuiApplication::focusWindowChanged, &keyboardCapture,
                     [&sessionController, &agentOwnsKeyboard, &agentRemoteRuntime, &keyboardCapture,
                      &engine](QWindow *focusedWindow) {
                         if (engine.rootObjects().isEmpty())
                             return;
                         auto *window = qobject_cast<QWindow *>(engine.rootObjects().constFirst());
                         if (sessionController.active() && focusedWindow == window) {
                             sessionController.restoreInputFocus();
                             if (sessionController.keyboardCaptured())
                                 static_cast<void>(keyboardCapture.capture(window));
                             else
                                 keyboardCapture.release();
                         } else if (agentOwnsKeyboard() && focusedWindow == window) {
                             static_cast<void>(keyboardCapture.capture(window));
                         } else {
                             if (agentOwnsKeyboard())
                                 static_cast<void>(agentRemoteRuntime.sendReleaseAll());
                             keyboardCapture.release();
                         }
                     });
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        [] { QCoreApplication::exit(EXIT_FAILURE); }, Qt::QueuedConnection);
    const bool useMobileShell =
#if defined(Q_OS_ANDROID)
        true;
#else
        mobilePreviewRequested;
#endif
    engine.load(QUrl(useMobileShell ? QStringLiteral("qrc:/PlaDesk/qml/AndroidMain.qml")
                                    : QStringLiteral("qrc:/PlaDesk/qml/Main.qml")));
    if (updateController.enabled())
        QTimer::singleShot(2500, &updateController,
                           &remote::update::UpdateController::checkForUpdates);
    if (!engine.rootObjects().isEmpty()) {
        if (auto *window = qobject_cast<QWindow *>(engine.rootObjects().constFirst())) {
            windowPresentationController.setWindow(window);
            if (mobilePreviewRequested)
                window->resize(mobilePreviewWindowSize);
            if (auto *quickWindow = qobject_cast<QQuickWindow *>(window)) {
                // Keep graphics across fullscreen/desktop transitions. Do not
                // force-destroy a live Wayland Vulkan context to fix a redraw.
                quickWindow->setPersistentGraphics(true);
                quickWindow->setPersistentSceneGraph(true);
                new remote::platform::WindowPresentationGuard(quickWindow);
                if (parser.isSet(mobilePreviewScreenshot)) {
                    const QString screenshotPath = parser.value(mobilePreviewScreenshot);
                    QTimer::singleShot(750, quickWindow, [quickWindow, screenshotPath] {
                        const QImage preview = quickWindow->grabWindow();
                        if (preview.isNull() || !preview.save(screenshotPath)) {
                            qCritical().noquote()
                                << QStringLiteral("Failed to save mobile preview to %1")
                                       .arg(screenshotPath);
                            QCoreApplication::exit(EXIT_FAILURE);
                            return;
                        }
                        qInfo().noquote()
                            << QStringLiteral("Saved mobile preview to %1").arg(screenshotPath);
                        QCoreApplication::quit();
                    });
                }
            }
            remote::platform::keepWindowComposited(window);
            if (xwaylandPresentation &&
                !remote::platform::markWindowClientSideDecorated(window))
                qWarning("Could not mark the XWayland window as client-side decorated");
            QObject::connect(window, &QWindow::visibilityChanged, window,
                             [window, xwaylandPresentation](QWindow::Visibility visibility) {
                                 if (visibility == QWindow::Hidden ||
                                     visibility == QWindow::Minimized) {
                                     return;
                                 }
                                 // EWMH permits the window manager to remove
                                 // client hints while a window is withdrawn.
                                 // Reapply after a restore/full-screen remap.
                                 QTimer::singleShot(0, window, [window, xwaylandPresentation] {
                                     remote::platform::keepWindowComposited(window);
                                     if (xwaylandPresentation)
                                         remote::platform::markWindowClientSideDecorated(window);
                                 });
                             });
        }
    }
#if defined(Q_OS_WIN)
    std::unique_ptr<remote::ui::WindowsTrayController> tray;
    if (!engine.rootObjects().isEmpty()) {
        if (auto *window = qobject_cast<QWindow *>(engine.rootObjects().constFirst())) {
            tray = std::make_unique<remote::ui::WindowsTrayController>(window, &updateController,
                                                                       &app);
            const auto updateTrayStatus = [&tray] {
                if (tray)
                    tray->setReceiverReady(remote::host::WindowsAgentHostPresence::isRunning());
            };
            QObject::connect(&agentHostPresenceTimer, &QTimer::timeout, &app, updateTrayStatus);
            updateTrayStatus();
        }
    }
#endif
    return app.exec();
}
