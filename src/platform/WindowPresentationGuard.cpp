#include "platform/WindowPresentationGuard.h"

#include <QDebug>
#include <QEvent>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QScreen>
#include <QVariant>

#if defined(REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY)
#include <private/qguiapplication_p.h>
#include <qpa/qwindowsysteminterface_p.h>
#endif

namespace remote::platform {

WindowPresentationGuard::WindowPresentationGuard(QQuickWindow *window)
    : QObject(window), m_window(window) {
    setObjectName(QStringLiteral("windowPresentationGuard"));
    if (!window)
        return;
    m_timer.setInterval(200);
    connect(&m_timer, &QTimer::timeout, this, &WindowPresentationGuard::inspect);
    connect(window, &QWindow::visibilityChanged, this, [this] { arm(); });
    connect(window, &QWindow::screenChanged, this, [this] { arm(); });
    window->installEventFilter(this);
    arm();
}

bool WindowPresentationGuard::supportsRecovery() {
#if defined(REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY) && QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::platformName().startsWith(QStringLiteral("wayland")) &&
           QQuickWindow::graphicsApi() == QSGRendererInterface::Vulkan;
#else
    return false;
#endif
}

void WindowPresentationGuard::arm() {
    m_attempts = 0;
    m_unexposed.invalidate();
    if (!m_geometryRecoveryPending) {
        m_geometryAttempts = 0;
        m_geometryMismatch.invalidate();
    }
    m_transition.start();
    m_timer.start();
    QTimer::singleShot(0, this, [this] { report("transition"); });
}

bool WindowPresentationGuard::eventFilter(QObject *object, QEvent *event) {
    if (object == m_window) {
        if (event->type() == QEvent::WindowActivate)
            arm();
        else if (event->type() == QEvent::Expose || event->type() == QEvent::WindowStateChange ||
                 event->type() == QEvent::Resize)
            QTimer::singleShot(0, this, [this] { report("native-event"); });
    }
    return QObject::eventFilter(object, event);
}

void WindowPresentationGuard::report(const char *reason) const {
    if (!m_window)
        return;
    qInfo().nospace() << "remote.presentation: " << reason
        << " visibility=" << int(m_window->visibility())
        << " exposed=" << m_window->isExposed()
        << " active=" << m_window->isActive()
        << " geometry=" << m_window->geometry()
        << " DPR=" << m_window->effectiveDevicePixelRatio()
        << " owner=" << m_window->property("fullScreenOwner").toInt()
        << " attempts=" << m_attempts;
}

void WindowPresentationGuard::inspect() {
    if (!m_window || m_transition.elapsed() > 10'000) {
        m_timer.stop();
        return;
    }
    if (!supportsRecovery()) {
        m_timer.stop();
        return;
    }

    // QtWayland 6.4 can accept a stale maximized/windowed configure after
    // QWindow has already reported FullScreen. The state then says fullscreen
    // while the wl_surface has the old size, leaving the UI stuck and pointer
    // coordinates wrong. Only repair PlaDesk-owned fullscreen windows, wait for
    // normal configure settling, and perform at most one state round-trip.
    const bool ownsFullScreen = m_window->property("fullScreenOwner").toInt() != 0;
    if (!ownsFullScreen && m_geometryRecoveryPending) {
        m_geometryRecoveryPending = false;
        m_geometryAttempts = 0;
        m_geometryMismatch.invalidate();
        m_window->setProperty("fullscreenGeometryRecovery", false);
    }
    const QSize expectedSize = m_window->screen() ? m_window->screen()->geometry().size() : QSize{};
    const bool geometryMismatch = m_window->visibility() == QWindow::FullScreen &&
                                  m_window->isVisible() && ownsFullScreen &&
                                  !expectedSize.isEmpty() && m_window->size() != expectedSize;
    if (!geometryMismatch) {
        m_geometryMismatch.invalidate();
        if (m_window->visibility() == QWindow::FullScreen && m_window->size() == expectedSize) {
            m_geometryAttempts = 0;
            m_geometryRecoveryPending = false;
        }
    } else if (!m_geometryMismatch.isValid()) {
        m_geometryMismatch.start();
    } else if (m_geometryMismatch.elapsed() >= 350 && m_geometryAttempts < 1 &&
               !m_geometryRecoveryPending) {
        ++m_geometryAttempts;
        m_geometryRecoveryPending = true;
        report("recover-fullscreen-geometry");
        m_window->setProperty("fullscreenGeometryRecovery", true);
        m_window->showNormal();
        QTimer::singleShot(50, this, [this] {
            if (!m_window)
                return;
            m_window->setProperty("fullscreenGeometryRecovery", false);
            if (m_window->property("fullScreenOwner").toInt() == 0) {
                m_geometryRecoveryPending = false;
                m_geometryAttempts = 0;
                return;
            }
            m_window->showFullScreen();
            m_window->requestUpdate();
            emit recoveryRequested();
        });
    }

    if (m_window->visibility() != QWindow::FullScreen || !m_window->isVisible() ||
        !m_window->isActive() || m_window->isExposed()) {
        m_unexposed.invalidate();
        return;
    }
    if (!m_unexposed.isValid()) {
        m_unexposed.start();
        return;
    }
    if (m_unexposed.elapsed() < 750 || m_attempts >= 2)
        return;

#if defined(REMOTE_HAS_WAYLAND_PRESENTATION_RECOVERY)
    ++m_attempts;
    m_unexposed.restart();
    report("recover-fullscreen-exposure");
    // QtWayland 6.4's missing frame callback marks the QWindow inexposed and
    // Quick stops rendering; requestUpdate alone remains gated behind that
    // callback. Kick one exposure so the retained scene can present a new
    // buffer/callback. Keep wl_surface, swapchain, vsync and remote input state.
    // Do not force a graphics-context reset (unsafe on this NVIDIA driver).
    // handleExposeEvent samples QPlatformWindow::isExposed(), which is still
    // false after the timeout. Explicitly override the Qt exposure event once;
    // a successful presentation must restore the real Wayland frame callback.
    QWindowSystemInterfacePrivate::ExposeEvent event(
        m_window, QRegion(QRect(QPoint(), m_window->size())));
    event.isExposed = true;
    QGuiApplicationPrivate::processExposeEvent(&event); // GUI-thread timer only.
    m_window->update();
    emit recoveryRequested();
#endif
}

} // namespace remote::platform
