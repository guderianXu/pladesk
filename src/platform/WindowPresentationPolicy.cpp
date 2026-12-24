#include "platform/WindowPresentationPolicy.h"

#include <QGuiApplication>
#include <QTimer>
#include <QWindow>
#include <QQuickWindow>
#include <QSurfaceFormat>

#include <cstdint>

#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
#include <QtGui/qguiapplication_platform.h>

#include <xcb/xcb.h>

#include <cstdlib>
#endif

namespace remote::platform {

#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
namespace {

xcb_atom_t internAtom(xcb_connection_t *connection, const char *name, std::uint16_t length) {
    xcb_generic_error_t *error = nullptr;
    const xcb_intern_atom_cookie_t cookie = xcb_intern_atom(connection, 0, length, name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(connection, cookie, &error);
    if (error || !reply) {
        std::free(error);
        std::free(reply);
        return XCB_ATOM_NONE;
    }
    const xcb_atom_t atom = reply->atom;
    std::free(reply);
    return atom;
}

} // namespace
#endif

bool shouldPreferVulkan(int screenCount, std::size_t hardwareGpuCount) {
    return screenCount == 1 && hardwareGpuCount == 1;
}

bool shouldUseXWaylandPresentation(bool isWaylandSession, bool hasXWaylandDisplay,
                                  bool hasNvidiaDriver, int outputCount,
                                  bool hasGraphicsOverride) {
    return isWaylandSession && hasXWaylandDisplay && hasNvidiaDriver &&
           outputCount > 1 && !hasGraphicsOverride;
}

bool usesClientWindowChrome() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    return QGuiApplication::platformName().startsWith(QStringLiteral("wayland")) &&
           QQuickWindow::graphicsApi() == QSGRendererInterface::Vulkan;
#else
    return false;
#endif
}

void prepareWindowPresentation() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        // QtWayland 6.4 derives wl_surface's opaque region from the requested
        // alpha buffer, not the QML overlay opacity. Request it before the
        // surface is created; changing formats while fullscreen is too late.
        QQuickWindow::setDefaultAlphaBuffer(true);
        qInfo("Wayland fullscreen surfaces will remain compositor-managed");
    }
#endif
}

bool keepWindowComposited(QWindow *window) {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
        return window && window->requestedFormat().alphaBufferSize() > 0;
#endif
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
    if (!window || !qGuiApp || QGuiApplication::platformName() != QStringLiteral("xcb")) {
        return false;
    }

    auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    xcb_connection_t *connection = x11 ? x11->connection() : nullptr;
    if (!connection || xcb_connection_has_error(connection))
        return false;

    constexpr char propertyName[] = "_NET_WM_BYPASS_COMPOSITOR";
    xcb_generic_error_t *error = nullptr;
    const xcb_intern_atom_cookie_t atomCookie =
        xcb_intern_atom(connection, 0, sizeof(propertyName) - 1, propertyName);
    xcb_intern_atom_reply_t *atomReply = xcb_intern_atom_reply(connection, atomCookie, &error);
    if (error || !atomReply) {
        std::free(error);
        std::free(atomReply);
        return false;
    }

    const xcb_atom_t property = atomReply->atom;
    std::free(atomReply);
    constexpr std::uint32_t keepComposited = 2;
    const xcb_void_cookie_t changeCookie = xcb_change_property_checked(
        connection, XCB_PROP_MODE_REPLACE, static_cast<xcb_window_t>(window->winId()), property,
        XCB_ATOM_CARDINAL, 32, 1, &keepComposited);
    error = xcb_request_check(connection, changeCookie);
    if (error) {
        std::free(error);
        return false;
    }
    xcb_flush(connection);
    return true;
#else
    Q_UNUSED(window)
    return false;
#endif
}

bool markWindowClientSideDecorated(QWindow *window) {
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
    if (!window || !qGuiApp || QGuiApplication::platformName() != QStringLiteral("xcb"))
        return false;

    auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    xcb_connection_t *connection = x11 ? x11->connection() : nullptr;
    if (!connection || xcb_connection_has_error(connection))
        return false;

    constexpr char propertyName[] = "_GTK_FRAME_EXTENTS";
    xcb_generic_error_t *error = nullptr;
    const xcb_intern_atom_cookie_t atomCookie =
        xcb_intern_atom(connection, 0, sizeof(propertyName) - 1, propertyName);
    xcb_intern_atom_reply_t *atomReply = xcb_intern_atom_reply(connection, atomCookie, &error);
    if (error || !atomReply) {
        std::free(error);
        std::free(atomReply);
        return false;
    }

    const xcb_atom_t property = atomReply->atom;
    std::free(atomReply);
    // Four zero extents identify a client-side-decorated frameless window
    // without shifting its input or content coordinates.
    constexpr std::uint32_t frameExtents[4] = {0, 0, 0, 0};
    const xcb_void_cookie_t changeCookie = xcb_change_property_checked(
        connection, XCB_PROP_MODE_REPLACE, static_cast<xcb_window_t>(window->winId()), property,
        XCB_ATOM_CARDINAL, 32, 4, frameExtents);
    error = xcb_request_check(connection, changeCookie);
    if (error) {
        std::free(error);
        return false;
    }
    xcb_flush(connection);
    return true;
#else
    Q_UNUSED(window)
    return false;
#endif
}

WindowPresentationController::WindowPresentationController(QObject *parent)
    : QObject(parent) {}

void WindowPresentationController::setWindow(QWindow *window) {
    if (window_ == window)
        return;
    if (window_)
        disconnect(window_, nullptr, this, nullptr);
    window_ = window;
    if (!window_)
        return;

    connect(window_, &QWindow::visibilityChanged, this,
            [this](QWindow::Visibility visibility) {
                if (!dockPresentation_ || visibility == QWindow::Hidden ||
                    visibility == QWindow::Minimized) {
                    return;
                }
                // A withdrawn X11 window can lose its EWMH type. Reapply it
                // after Qt has completed the native remap.
                QTimer::singleShot(0, this,
                                   [this] { static_cast<void>(applyDockPresentation()); });
            });
}

QWindow *WindowPresentationController::window() const {
    return window_.data();
}

bool WindowPresentationController::setDockPresentation(bool enabled) {
    dockPresentation_ = enabled;
    return applyDockPresentation();
}

bool WindowPresentationController::dockPresentation() const {
    return dockPresentation_;
}

bool WindowPresentationController::applyDockPresentation() {
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
    if (!window_ || !qGuiApp || QGuiApplication::platformName() != QStringLiteral("xcb"))
        return false;

    auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    xcb_connection_t *connection = x11 ? x11->connection() : nullptr;
    if (!connection || xcb_connection_has_error(connection))
        return false;

    constexpr char typePropertyName[] = "_NET_WM_WINDOW_TYPE";
    constexpr char dockTypeName[] = "_NET_WM_WINDOW_TYPE_DOCK";
    constexpr char normalTypeName[] = "_NET_WM_WINDOW_TYPE_NORMAL";
    const xcb_atom_t typeProperty =
        internAtom(connection, typePropertyName, sizeof(typePropertyName) - 1);
    const xcb_atom_t requestedType = dockPresentation_
        ? internAtom(connection, dockTypeName, sizeof(dockTypeName) - 1)
        : internAtom(connection, normalTypeName, sizeof(normalTypeName) - 1);
    if (typeProperty == XCB_ATOM_NONE || requestedType == XCB_ATOM_NONE)
        return false;

    const xcb_void_cookie_t changeCookie = xcb_change_property_checked(
        connection, XCB_PROP_MODE_REPLACE, static_cast<xcb_window_t>(window_->winId()),
        typeProperty, XCB_ATOM_ATOM, 32, 1, &requestedType);
    xcb_generic_error_t *error = xcb_request_check(connection, changeCookie);
    if (error) {
        std::free(error);
        return false;
    }
    xcb_flush(connection);
    if (dockPresentation_)
        window_->requestActivate();
    return true;
#else
    return false;
#endif
}

} // namespace remote::platform
