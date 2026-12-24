#include "agent/AgentProductionComponents.h"

#include "agent/AgentClipboardChannel.h"
#include "agent/AgentAudioSession.h"
#include "agent/AgentDesktopStream.h"
#include "agent/AgentGamepadChannel.h"
#include "agent/AgentRemoteRuntime.h"
#include "agent/AgentTransport.h"

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
#include "agent/AgentWaylandPortal.h"
#endif

#if defined(Q_OS_WIN)
#include "platform/WindowsVirtualDisplayClient.h"
#endif

#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace remote::agent {
namespace {

#if defined(Q_OS_WIN)
[[nodiscard]] QString windowsScreenFingerprint(const QScreen *screen) {
    if (!screen)
        return {};
    return QStringLiteral("%1|%2|%3|%4")
        .arg(screen->name(), screen->manufacturer(), screen->model(), screen->serialNumber())
        .toUpper();
}

[[nodiscard]] bool isRemoteVirtualScreen(const QScreen *screen) {
    const QString identity = windowsScreenFingerprint(screen);
    return identity.contains(QStringLiteral("REMOTE")) ||
           identity.contains(QStringLiteral("RMVD"));
}
#endif

class ProductionComponents final : public AgentRemoteRuntimeComponents {
  public:
    bool start(AgentTransport *transport, const AgentPeerRole role) override {
        stop();
        if (!transport)
            return false;
        m_transport = transport;

#if defined(Q_OS_WIN)
        if (role == AgentPeerRole::Controlled) {
            m_windowsVirtualDisplay =
                std::make_unique<remote::platform::WindowsVirtualDisplayClient>();
            m_windowsDisplayTimer.setInterval(100);
            m_windowsDisplayTimer.setSingleShot(false);
            m_windowsDisplayTimerConnection = QObject::connect(
                &m_windowsDisplayTimer, &QTimer::timeout,
                [this] { refreshWindowsDisplayBinding(); });
            if (auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
                m_windowsScreenAddedConnection = QObject::connect(
                    application, &QGuiApplication::screenAdded,
                    [this](QScreen *) { refreshWindowsDisplayBinding(); });
                m_windowsScreenRemovedConnection = QObject::connect(
                    application, &QGuiApplication::screenRemoved,
                    [this](QScreen *) { refreshWindowsDisplayBinding(); });
            }
        }
#endif

        std::shared_ptr<const AgentScreenCapture> capture;
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        m_usingWaylandPortal = role == AgentPeerRole::Controlled && AgentWaylandPortal::shouldUse();
        if (m_usingWaylandPortal) {
            auto &portal = AgentWaylandPortal::instance();
            m_portalDiagnosticConnection = QObject::connect(
                &portal, &AgentWaylandPortal::diagnostic, [this](const QString &message) {
                    if (m_diagnostic)
                        m_diagnostic(message);
                });
            m_portalStateConnection = QObject::connect(
                &portal, &AgentWaylandPortal::sourceStateChanged,
                [this](const bool ready, const bool virtualDisplay, const QString &error) {
                    if (ready) {
                        m_displayMode = virtualDisplay ? AgentSessionMode::VirtualDisplay
                                                       : AgentSessionMode::PhysicalMirror;
                    }
                    if (m_displayModeState) {
                        m_displayModeState(ready,
                                           virtualDisplay ? AgentSessionMode::VirtualDisplay
                                                          : AgentSessionMode::PhysicalMirror,
                                           error);
                    }
                });
            QString portalError;
            if (!portal.startAutomatic(QSize(1920, 1080), 60, &portalError) &&
                m_diagnostic)
                m_diagnostic(portalError);
            m_displayMode = portal.sourceMode() == AgentWaylandPortal::SourceMode::VirtualMonitor
                                ? AgentSessionMode::VirtualDisplay
                                : AgentSessionMode::PhysicalMirror;
            capture = createAgentWaylandPortalCapture();
        }
#endif
        m_stream = std::make_unique<AgentDesktopStream>(std::move(capture));
        auto nativeInjector =
            role == AgentPeerRole::Controlled ? AgentInputInjector::createNative() : nullptr;
        const bool nativeInputUnavailable = role == AgentPeerRole::Controlled && !nativeInjector;
        m_input = std::make_unique<AgentInputChannel>(role == AgentPeerRole::Controller
                                                          ? AgentInputChannelRole::Controller
                                                          : AgentInputChannelRole::Controlled,
                                                      std::move(nativeInjector));
        m_gamepad = std::make_unique<AgentGamepadChannel>(role);
        m_clipboard = std::make_unique<AgentClipboardChannel>();
        m_audio = std::make_unique<AgentAudioSession>();

        QObject::connect(m_stream.get(), &AgentDesktopStream::frameReceived,
                         [this](const QImage &image, const std::uint64_t frameId,
                                const std::uint64_t timestampMicros) {
                             if (m_frame)
                                 m_frame(image, frameId, timestampMicros);
                         });
        QObject::connect(m_stream.get(), &AgentDesktopStream::diagnostic,
                         [this](const QString &message) {
                             if (m_diagnostic)
                                 m_diagnostic(message);
                         });
        QObject::connect(m_stream.get(), &AgentDesktopStream::desktopStateChanged,
                         [this](const QString &state) {
                             if (m_desktopState)
                                 m_desktopState(state);
                         });
        const auto forwardDiagnostic = [this](const QString &message) {
            if (m_diagnostic)
                m_diagnostic(message);
        };
        QObject::connect(m_input.get(), &AgentInputChannel::diagnostic, forwardDiagnostic);
        QObject::connect(m_gamepad.get(), &AgentGamepadChannel::diagnostic, forwardDiagnostic);
        QObject::connect(m_clipboard.get(), &AgentClipboardChannel::diagnostic, forwardDiagnostic);
        QObject::connect(m_audio.get(), &AgentAudioSession::diagnostic, forwardDiagnostic);

        m_stateConnection = QObject::connect(
            transport, &AgentTransport::stateChanged, [this](const AgentTransport::State state) {
                if ((state == AgentTransport::State::Disconnected ||
                     state == AgentTransport::State::Failed ||
                     state == AgentTransport::State::Closed) &&
                    m_lifecycle)
                    m_lifecycle();
            });
        m_destroyedConnection = QObject::connect(transport, &QObject::destroyed, [this] {
            if (m_lifecycle)
                m_lifecycle();
        });

        const bool streamStarted = role == AgentPeerRole::Controller
                                       ? m_stream->startReceiver(transport)
                                       : m_stream->startSender(transport);
        if (!streamStarted) {
            stop();
            return false;
        }
        m_input->attachTransport(transport);
        if (!m_input->isAttached()) {
            stop();
            return false;
        }
        m_gamepad->attachTransport(transport);
        m_clipboard->attachTransport(transport);
        if (!m_clipboard->isAttached()) {
            stop();
            return false;
        }
        // Audio is an optional capability. A machine without an output device,
        // loopback capture, or Opus support must still keep video/input alive.
        static_cast<void>(m_audio->start(transport, role));
        if (nativeInputUnavailable && m_diagnostic)
            m_diagnostic(QStringLiteral("当前平台没有可用的原生输入注入后端。"));
        m_sending = role == AgentPeerRole::Controlled;
        m_receiving = role == AgentPeerRole::Controller;
        return true;
    }

    void stop() override {
        QObject::disconnect(m_stateConnection);
        QObject::disconnect(m_destroyedConnection);
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        QObject::disconnect(m_portalDiagnosticConnection);
        QObject::disconnect(m_portalStateConnection);
        m_portalDiagnosticConnection = {};
        m_portalStateConnection = {};
#endif
#if defined(Q_OS_WIN)
        m_windowsDisplayTimer.stop();
        QObject::disconnect(m_windowsDisplayTimerConnection);
        QObject::disconnect(m_windowsScreenAddedConnection);
        QObject::disconnect(m_windowsScreenRemovedConnection);
        m_windowsDisplayTimerConnection = {};
        m_windowsScreenAddedConnection = {};
        m_windowsScreenRemovedConnection = {};
        if (m_windowsVirtualDisplay && m_windowsOwnsVirtualDisplay)
            static_cast<void>(m_windowsVirtualDisplay->deactivate());
        m_windowsVirtualDisplay.reset();
        m_windowsDisplayPending = false;
        m_windowsOwnsVirtualDisplay = false;
        m_windowsDisplayAttempts = 0;
        m_windowsExpectedSize = {};
        m_windowsScreensBeforeActivation.clear();
#endif
        m_stateConnection = {};
        m_destroyedConnection = {};
        if (m_input)
            m_input->detachTransport();
        if (m_gamepad)
            m_gamepad->detachTransport();
        if (m_clipboard)
            m_clipboard->detachTransport();
        if (m_audio)
            m_audio->stop();
        if (m_stream)
            m_stream->stop();
        m_input.reset();
        m_gamepad.reset();
        m_clipboard.reset();
        m_audio.reset();
        m_stream.reset();
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        if (m_usingWaylandPortal)
            AgentWaylandPortal::instance().stop();
        m_usingWaylandPortal = false;
#endif
        m_transport = nullptr;
        m_displayMode = AgentSessionMode::PhysicalMirror;
        m_sending = false;
        m_receiving = false;
    }

    [[nodiscard]] bool isSending() const noexcept override { return m_sending; }
    [[nodiscard]] bool isReceiving() const noexcept override { return m_receiving; }
    [[nodiscard]] AgentMediaCodecStatus codecStatus() const override {
        return m_stream ? m_stream->codecStatus() : AgentMediaCodecStatus{};
    }
    [[nodiscard]] AgentTransport::Telemetry telemetry() const override {
        return m_transport ? m_transport->telemetry() : AgentTransport::Telemetry{};
    }
    [[nodiscard]] AgentDesktopStream::AdaptiveSettings effectiveSettings() const override {
        return m_stream ? m_stream->effectiveSettings() : AgentDesktopStream::AdaptiveSettings{};
    }
    [[nodiscard]] AgentDesktopStream::Telemetry streamTelemetry() const override {
        return m_stream ? m_stream->telemetry() : AgentDesktopStream::Telemetry{};
    }
    [[nodiscard]] bool nativeGamepadAvailable() const override {
        return m_gamepad && m_gamepad->available();
    }
    [[nodiscard]] QString nativeGamepadBackend() const override {
        return m_gamepad ? m_gamepad->backendName() : QString{};
    }
    [[nodiscard]] bool virtualDisplayAvailable() const noexcept override {
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        return m_usingWaylandPortal && AgentWaylandPortal::virtualDisplayAvailable();
#elif defined(Q_OS_WIN)
        return m_windowsVirtualDisplay && m_windowsVirtualDisplay->available();
#else
        return false;
#endif
    }
    bool setDisplayMode(const AgentSessionMode mode, QString *error) override {
        AgentSessionConfigure configuration;
        configuration.mode = mode;
        configuration.width = 1920;
        configuration.height = 1080;
        configuration.dpiScale = 100;
        configuration.maxFps = 60;
        return setDisplayConfiguration(configuration, error);
    }
    bool setDisplayConfiguration(const AgentSessionConfigure &configuration,
                                 QString *error) override {
        const AgentSessionMode mode = configuration.mode;
        if (mode == AgentSessionMode::StreamScale) {
            if (error)
                *error = QStringLiteral("stream-scale-unavailable");
            return false;
        }
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        if (m_usingWaylandPortal) {
            if (mode == AgentSessionMode::VirtualDisplay && !virtualDisplayAvailable()) {
                if (error)
                    *error = QStringLiteral("virtual-display-unavailable");
                return false;
            }
            const QSize requestedSize = mode == AgentSessionMode::VirtualDisplay
                                            ? QSize(configuration.width, configuration.height)
                                            : QSize(1920, 1080);
            QString portalError;
            const bool started = mode == AgentSessionMode::VirtualDisplay
                ? AgentWaylandPortal::instance().start(
                      AgentWaylandPortal::SourceMode::VirtualMonitor, requestedSize,
                      configuration.maxFps, &portalError)
                : AgentWaylandPortal::instance().startAutomatic(
                      requestedSize, configuration.maxFps, &portalError);
            if (!started) {
                if (error)
                    *error = QStringLiteral("display-mode-apply-failed");
                if (m_diagnostic && !portalError.isEmpty())
                    m_diagnostic(portalError);
                return false;
            }
            m_displayMode = AgentWaylandPortal::instance().sourceMode() ==
                                    AgentWaylandPortal::SourceMode::VirtualMonitor
                                ? AgentSessionMode::VirtualDisplay
                                : AgentSessionMode::PhysicalMirror;
            return true;
        }
#endif
#if defined(Q_OS_WIN)
        if (m_windowsVirtualDisplay) {
            if (mode == AgentSessionMode::PhysicalMirror) {
                m_windowsDisplayTimer.stop();
                m_windowsDisplayPending = false;
                m_windowsDisplayAttempts = 0;
                if (m_windowsOwnsVirtualDisplay && !m_windowsVirtualDisplay->deactivate()) {
                    if (error)
                        *error = QStringLiteral("display-mode-apply-failed");
                    return false;
                }
                m_windowsOwnsVirtualDisplay = false;
                setWindowsCaptureScreen(0);
                m_displayMode = mode;
                return true;
            }
            if (mode != AgentSessionMode::VirtualDisplay ||
                !m_windowsVirtualDisplay->refresh()) {
                if (error)
                    *error = QStringLiteral("virtual-display-unavailable");
                return false;
            }
            const auto selected = m_windowsVirtualDisplay->selectMode(
                configuration.width, configuration.height, configuration.dpiScale,
                configuration.maxFps);
            if (!selected) {
                if (error)
                    *error = QStringLiteral("virtual-display-mode-unavailable");
                return false;
            }
            m_windowsScreensBeforeActivation.clear();
            for (const QScreen *screen : QGuiApplication::screens())
                m_windowsScreensBeforeActivation.insert(windowsScreenFingerprint(screen));
            if (!m_windowsVirtualDisplay->activate(*selected)) {
                if (error)
                    *error = QStringLiteral("display-mode-apply-failed");
                return false;
            }
            m_windowsExpectedSize = QSize(static_cast<int>(selected->width),
                                          static_cast<int>(selected->height));
            m_windowsOwnsVirtualDisplay = true;
            m_windowsDisplayPending = true;
            m_windowsDisplayAttempts = 0;
            m_displayMode = mode;
            m_windowsDisplayTimer.start();
            return true;
        }
#endif
        if (mode != AgentSessionMode::PhysicalMirror) {
            if (error)
                *error = QStringLiteral("virtual-display-unavailable");
            return false;
        }
        m_displayMode = mode;
        return true;
    }
    [[nodiscard]] AgentSessionMode displayMode() const noexcept override {
        return m_displayMode;
    }
    [[nodiscard]] bool displayModeReady() const noexcept override {
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        if (m_usingWaylandPortal)
            return AgentWaylandPortal::instance().active();
#endif
#if defined(Q_OS_WIN)
        if (m_displayMode == AgentSessionMode::VirtualDisplay)
            return m_windowsVirtualDisplay && !m_windowsDisplayPending &&
                   m_windowsVirtualDisplay->activeMode().has_value();
#endif
        return true;
    }
    [[nodiscard]] QSize desktopSize() const override {
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        if (m_usingWaylandPortal)
            return AgentWaylandPortal::instance().streamSize();
#endif
#if defined(Q_OS_WIN)
        if (m_displayMode == AgentSessionMode::VirtualDisplay && m_windowsVirtualDisplay)
            return m_windowsVirtualDisplay->activeSize();
        if (m_stream) {
            const auto screens = QGuiApplication::screens();
            const int index = m_stream->settings().screenIndex;
            if (index >= 0 && index < screens.size())
                return screens.at(index)->size();
        }
#endif
        return {};
    }
    [[nodiscard]] QString captureBackend() const override {
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
        if (m_usingWaylandPortal) {
            return m_displayMode == AgentSessionMode::VirtualDisplay
                       ? QStringLiteral("wayland-portal-virtual")
                       : QStringLiteral("wayland-portal");
        }
#endif
#if defined(Q_OS_WIN)
        return m_displayMode == AgentSessionMode::VirtualDisplay
                   ? QStringLiteral("windows-idd-dxgi")
                   : QStringLiteral("windows-dxgi");
#endif
        return QStringLiteral("qt-desktop-capture");
    }
    bool sendPointerMove(const std::uint16_t x, const std::uint16_t y) override {
        return m_input && m_input->sendPointerMove(x, y);
    }
    bool sendPointerButton(const AgentPointerButton button, const AgentButtonAction action,
                           const std::uint8_t buttons, const std::uint16_t x,
                           const std::uint16_t y) override {
        return m_input && m_input->sendPointerButton(button, action, buttons, x, y);
    }
    bool sendWheel(const std::int16_t horizontal, const std::int16_t vertical,
                   const std::uint16_t x, const std::uint16_t y) override {
        return m_input && m_input->sendWheel(horizontal, vertical, x, y);
    }
    bool sendKey(const std::uint16_t usage, const std::uint16_t modifiers,
                 const AgentKeyAction action) override {
        return m_input && m_input->sendKey(usage, modifiers, action);
    }
    bool sendText(QByteArray utf8) override {
        return m_input && m_input->sendText(std::move(utf8));
    }
    bool sendReleaseAll() override { return m_input && m_input->sendReleaseAll(); }

    void setCallbacks(FrameCallback frame, DiagnosticCallback diagnostic,
                      DesktopStateCallback desktopState, LifecycleCallback lifecycle,
                      DisplayModeCallback displayMode) override {
        m_frame = std::move(frame);
        m_diagnostic = std::move(diagnostic);
        m_desktopState = std::move(desktopState);
        m_lifecycle = std::move(lifecycle);
        m_displayModeState = std::move(displayMode);
    }

  private:
#if defined(Q_OS_WIN)
    void setWindowsCaptureScreen(const int index) {
        if (!m_stream)
            return;
        auto settings = m_stream->settings();
        settings.screenIndex = std::max(0, index);
        static_cast<void>(m_stream->setSettings(settings));
    }

    [[nodiscard]] int findWindowsVirtualScreen() const {
        if (!m_windowsExpectedSize.isValid())
            return -1;
        const auto screens = QGuiApplication::screens();
        int bestIndex = -1;
        int bestScore = 0;
        for (int index = 0; index < screens.size(); ++index) {
            const QScreen *screen = screens.at(index);
            if (!screen || screen->size() != m_windowsExpectedSize)
                continue;
            int score = 0;
            const QString fingerprint = windowsScreenFingerprint(screen);
            if (!m_windowsScreensBeforeActivation.contains(fingerprint))
                score += 100;
            if (isRemoteVirtualScreen(screen))
                score += 50;
            if (score > bestScore) {
                bestScore = score;
                bestIndex = index;
            }
        }
        return bestIndex;
    }

    void refreshWindowsDisplayBinding() {
        if (!m_windowsDisplayPending || !m_windowsVirtualDisplay)
            return;
        ++m_windowsDisplayAttempts;
        const bool active = m_windowsVirtualDisplay->refresh() &&
                            m_windowsVirtualDisplay->activeMode().has_value();
        const int screenIndex = active ? findWindowsVirtualScreen() : -1;
        if (screenIndex >= 0) {
            setWindowsCaptureScreen(screenIndex);
            m_windowsDisplayPending = false;
            m_windowsDisplayTimer.stop();
            if (m_displayModeState)
                m_displayModeState(true, AgentSessionMode::VirtualDisplay, {});
            return;
        }
        if (m_windowsDisplayAttempts < 50)
            return;
        m_windowsDisplayPending = false;
        m_windowsDisplayTimer.stop();
        static_cast<void>(m_windowsVirtualDisplay->deactivate());
        m_windowsOwnsVirtualDisplay = false;
        m_displayMode = AgentSessionMode::PhysicalMirror;
        setWindowsCaptureScreen(0);
        if (m_displayModeState) {
            m_displayModeState(false, AgentSessionMode::VirtualDisplay,
                               QStringLiteral("Windows 已启用虚拟显示设备，但系统未在 5 秒内"
                                              "枚举 PlaDesk 虚拟屏。"));
        }
    }
#endif

    std::unique_ptr<AgentDesktopStream> m_stream;
    std::unique_ptr<AgentInputChannel> m_input;
    std::unique_ptr<AgentGamepadChannel> m_gamepad;
    std::unique_ptr<AgentClipboardChannel> m_clipboard;
    std::unique_ptr<AgentAudioSession> m_audio;
    QPointer<AgentTransport> m_transport;
    QMetaObject::Connection m_stateConnection;
    QMetaObject::Connection m_destroyedConnection;
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
    QMetaObject::Connection m_portalDiagnosticConnection;
    QMetaObject::Connection m_portalStateConnection;
    bool m_usingWaylandPortal = false;
#endif
#if defined(Q_OS_WIN)
    std::unique_ptr<remote::platform::WindowsVirtualDisplayClient> m_windowsVirtualDisplay;
    QTimer m_windowsDisplayTimer;
    QMetaObject::Connection m_windowsDisplayTimerConnection;
    QMetaObject::Connection m_windowsScreenAddedConnection;
    QMetaObject::Connection m_windowsScreenRemovedConnection;
    QSet<QString> m_windowsScreensBeforeActivation;
    QSize m_windowsExpectedSize;
    int m_windowsDisplayAttempts = 0;
    bool m_windowsDisplayPending = false;
    bool m_windowsOwnsVirtualDisplay = false;
#endif
    FrameCallback m_frame;
    DiagnosticCallback m_diagnostic;
    DesktopStateCallback m_desktopState;
    LifecycleCallback m_lifecycle;
    DisplayModeCallback m_displayModeState;
    bool m_sending = false;
    bool m_receiving = false;
    AgentSessionMode m_displayMode = AgentSessionMode::PhysicalMirror;
};

} // namespace

std::unique_ptr<AgentRemoteRuntimeComponents> createAgentProductionComponents() {
    return std::make_unique<ProductionComponents>();
}

} // namespace remote::agent
