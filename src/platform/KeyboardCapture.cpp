#include "platform/KeyboardCapture.h"

#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QWindow>

#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
#include <QtGui/qpa/qplatformnativeinterface.h>
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0) && defined(QT_FEATURE_wayland) && QT_FEATURE_wayland == 1
#include <QtGui/qguiapplication_platform.h>
#include <QtGui/qpa/qplatformwindow_p.h>
#define REMOTE_NATIVE_WAYLAND_INTERFACES 1
#endif

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include "keyboard-shortcuts-inhibit-client-protocol.h"
#endif

#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
#include <QtGui/qguiapplication_platform.h>

#include <xcb/xcb.h>

#include <cstdlib>
#endif

namespace remote {

#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
class WaylandShortcutInhibitor final {
public:
    explicit WaylandShortcutInhibitor(KeyboardCapture *owner)
        : m_owner(owner)
    {
    }

    ~WaylandShortcutInhibitor()
    {
        release();
        if (m_manager)
            zwp_keyboard_shortcuts_inhibit_manager_v1_destroy(m_manager);
    }

    bool capture(QWindow *window, QString *error)
    {
        if (!window || !ensureManager(error))
            return false;

#if defined(REMOTE_NATIVE_WAYLAND_INTERFACES)
        auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
        auto *platformWindow = window->nativeInterface<QNativeInterface::Private::QWaylandWindow>();
        auto *seat = app ? app->seat() : nullptr;
        auto *surface = platformWindow ? platformWindow->surface() : nullptr;
#else
        auto *native = QGuiApplication::platformNativeInterface();
        auto *seat = static_cast<wl_seat *>(
            native->nativeResourceForIntegration(QByteArrayLiteral("wl_seat")));
        // Asking Qt for the surface also ensures that the visible QWindow has
        // obtained its native Wayland object before the protocol request.
        auto *surface = static_cast<wl_surface *>(
            native->nativeResourceForWindow(QByteArrayLiteral("surface"), window));
#endif
        if (!seat || !surface) {
            if (error)
                *error = KeyboardCapture::tr(
                    "Wayland 未提供接管键盘所需的输入设备或窗口表面。");
            return false;
        }

        if (m_inhibitor && m_surface == surface)
            return true;

        release();
        m_surface = surface;
        m_inhibitor = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(
            m_manager, surface, seat);
        if (!m_inhibitor) {
            m_surface = nullptr;
            if (error)
                *error = KeyboardCapture::tr(
                    "Wayland 合成器拒绝了键盘快捷键接管请求。");
            return false;
        }

        static constexpr zwp_keyboard_shortcuts_inhibitor_v1_listener listener = {
            &WaylandShortcutInhibitor::handleActive,
            &WaylandShortcutInhibitor::handleInactive,
        };
        zwp_keyboard_shortcuts_inhibitor_v1_add_listener(m_inhibitor, &listener, this);
        wl_display_flush(m_display);
        return true;
    }

    void release()
    {
        if (m_inhibitor) {
            zwp_keyboard_shortcuts_inhibitor_v1_destroy(m_inhibitor);
            m_inhibitor = nullptr;
            if (m_display)
                wl_display_flush(m_display);
        }
        m_surface = nullptr;
    }

private:
    bool ensureManager(QString *error)
    {
        if (m_manager)
            return true;

#if defined(REMOTE_NATIVE_WAYLAND_INTERFACES)
        auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
        m_display = app ? app->display() : nullptr;
#else
        auto *native = QGuiApplication::platformNativeInterface();
        m_display = native ? static_cast<wl_display *>(
                                 native->nativeResourceForIntegration(
                                     QByteArrayLiteral("wl_display")))
                           : nullptr;
#endif
        if (!m_display) {
            if (error)
                *error = KeyboardCapture::tr(
                    "Qt 未提供当前 Wayland 显示连接。");
            return false;
        }

        // Discover the protocol on an isolated temporary queue. This avoids
        // consuming QtWayland's own pending events during the registry roundtrip.
        wl_event_queue *queue = wl_display_create_queue(m_display);
        wl_registry *registry = wl_display_get_registry(m_display);
        if (!queue || !registry) {
            if (registry)
                wl_registry_destroy(registry);
            if (queue)
                wl_event_queue_destroy(queue);
            if (error)
                *error = KeyboardCapture::tr("无法读取 Wayland 合成器能力。");
            return false;
        }

        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(registry), queue);
        static constexpr wl_registry_listener registryListener = {
            &WaylandShortcutInhibitor::handleGlobal,
            &WaylandShortcutInhibitor::handleGlobalRemove,
        };
        wl_registry_add_listener(registry, &registryListener, this);
        const int roundtripResult = wl_display_roundtrip_queue(m_display, queue);
        if (m_manager) {
            // Future active/inactive events must be dispatched by Qt's normal
            // Wayland event loop, so move the persistent proxy to the default queue.
            wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(m_manager), nullptr);
        }
        wl_registry_destroy(registry);
        wl_event_queue_destroy(queue);

        if (roundtripResult < 0 && m_manager) {
            zwp_keyboard_shortcuts_inhibit_manager_v1_destroy(m_manager);
            m_manager = nullptr;
        }
        if (!m_manager) {
            if (error)
                *error = KeyboardCapture::tr(
                    "当前 Wayland 合成器不支持由聚焦窗口接管系统快捷键。");
            return false;
        }
        return true;
    }

    static void handleGlobal(void *data, wl_registry *registry, uint32_t name,
                             const char *interface, uint32_t version)
    {
        auto *self = static_cast<WaylandShortcutInhibitor *>(data);
        if (!self->m_manager &&
            qstrcmp(interface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name) == 0) {
            self->m_manager = static_cast<zwp_keyboard_shortcuts_inhibit_manager_v1 *>(
                wl_registry_bind(registry, name,
                                 &zwp_keyboard_shortcuts_inhibit_manager_v1_interface,
                                 qMin(version, uint32_t{1})));
        }
    }

    static void handleGlobalRemove(void *, wl_registry *, uint32_t) {}

    static void handleActive(void *data, zwp_keyboard_shortcuts_inhibitor_v1 *)
    {
        auto *self = static_cast<WaylandShortcutInhibitor *>(data);
        self->m_owner->setError({});
        self->m_owner->setActive(true);
    }

    static void handleInactive(void *data, zwp_keyboard_shortcuts_inhibitor_v1 *)
    {
        auto *self = static_cast<WaylandShortcutInhibitor *>(data);
        self->m_owner->setActive(false);
    }

    KeyboardCapture *m_owner = nullptr;
    wl_display *m_display = nullptr;
    wl_surface *m_surface = nullptr;
    zwp_keyboard_shortcuts_inhibit_manager_v1 *m_manager = nullptr;
    zwp_keyboard_shortcuts_inhibitor_v1 *m_inhibitor = nullptr;
};
#else
// Keep the pimpl type complete on platforms where the Wayland backend is not
// compiled; the pointer remains null there.
class WaylandShortcutInhibitor final {};
#endif

namespace {

#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
constexpr char xwaylandMayGrabKeyboardAtom[] = "_XWAYLAND_MAY_GRAB_KEYBOARD";

bool advertiseXWaylandKeyboardGrab(xcb_connection_t *connection,
                                   const xcb_window_t window,
                                   const bool allowed,
                                   QString *errorMessage)
{
    if (!connection || window == XCB_WINDOW_NONE)
        return false;

    xcb_generic_error_t *xcbError = nullptr;
    const xcb_intern_atom_cookie_t atomCookie = xcb_intern_atom(
        connection, 0, sizeof(xwaylandMayGrabKeyboardAtom) - 1,
        xwaylandMayGrabKeyboardAtom);
    xcb_intern_atom_reply_t *atomReply =
        xcb_intern_atom_reply(connection, atomCookie, &xcbError);
    if (xcbError || !atomReply) {
        const int errorCode = xcbError ? xcbError->error_code : 0;
        std::free(xcbError);
        std::free(atomReply);
        if (errorMessage) {
            *errorMessage = KeyboardCapture::tr(
                                "无法向 XWayland 申请系统快捷键接管（协议错误 %1）。")
                                .arg(errorCode);
        }
        return false;
    }

    const xcb_atom_t atom = atomReply->atom;
    std::free(atomReply);
    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(connection));
    if (!screens.data) {
        if (errorMessage)
            *errorMessage = KeyboardCapture::tr("XWayland 未提供根窗口，无法接管 Win 键。");
        return false;
    }

    xcb_client_message_event_t event{};
    event.response_type = XCB_CLIENT_MESSAGE;
    event.format = 32;
    event.window = window;
    event.type = atom;
    event.data.data32[0] = allowed ? 1U : 0U;
    event.data.data32[1] = XCB_CURRENT_TIME;
    const xcb_void_cookie_t sendCookie = xcb_send_event_checked(
        connection, 0, screens.data->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
        reinterpret_cast<const char *>(&event));
    xcbError = xcb_request_check(connection, sendCookie);
    if (xcbError) {
        const int errorCode = xcbError->error_code;
        std::free(xcbError);
        if (errorMessage) {
            *errorMessage = KeyboardCapture::tr(
                                "XWayland 拒绝了系统快捷键接管请求（协议错误 %1）。")
                                .arg(errorCode);
        }
        return false;
    }
    xcb_flush(connection);
    return true;
}

QString grabFailureMessage(uint8_t status)
{
    switch (status) {
    case XCB_GRAB_STATUS_ALREADY_GRABBED:
        return KeyboardCapture::tr("键盘已被其他应用占用。");
    case XCB_GRAB_STATUS_INVALID_TIME:
        return KeyboardCapture::tr("X11 键盘接管使用了无效时间戳。");
    case XCB_GRAB_STATUS_NOT_VIEWABLE:
        return KeyboardCapture::tr("接管键盘前，远程桌面窗口必须可见。");
    case XCB_GRAB_STATUS_FROZEN:
        return KeyboardCapture::tr("键盘已被另一个 X11 客户端冻结。");
    default:
        return KeyboardCapture::tr("X11 拒绝了键盘接管请求（状态 %1）。")
            .arg(status);
    }
}
#endif

} // namespace

KeyboardCapture::KeyboardCapture(QObject *parent)
    : QObject(parent)
{
#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
    if (qGuiApp && QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
        m_wayland = std::make_unique<WaylandShortcutInhibitor>(this);
#endif
}

KeyboardCapture::~KeyboardCapture()
{
    release();
}

bool KeyboardCapture::supported() const
{
#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
    if (qGuiApp && QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
        return true;
#endif
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
    return qGuiApp && QGuiApplication::platformName() == QStringLiteral("xcb")
        && qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
#else
    return false;
#endif
}

bool KeyboardCapture::capture(QWindow *window)
{
    if (window && m_window == window)
        return true;

    if (m_window)
        release();
    setError({});

    if (!window) {
        setError(tr("接管键盘需要有效的远程桌面窗口。"));
        return false;
    }

#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
    if (qGuiApp && QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        QString error;
        if (!m_wayland)
            m_wayland = std::make_unique<WaylandShortcutInhibitor>(this);
        if (!m_wayland->capture(window, &error)) {
            setError(error);
            return false;
        }

        m_window = window;
        m_windowDestroyedConnection = connect(window, &QObject::destroyed, this, [this] {
            release();
        });
        qGuiApp->installEventFilter(this);
        // activeChanged is emitted only after the compositor confirms that
        // shortcuts are inhibited for this focused surface.
        return true;
    }
#endif

#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
    if (!qGuiApp || QGuiApplication::platformName() != QStringLiteral("xcb")) {
        setError(tr("当前显示后端不支持系统快捷键接管。"));
        return false;
    }

    auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    xcb_connection_t *connection = x11 ? x11->connection() : nullptr;
    if (!connection || xcb_connection_has_error(connection)) {
        setError(tr("Qt 未提供可用的 X11 连接，无法接管键盘。"));
        return false;
    }

    const auto nativeWindow = static_cast<xcb_window_t>(window->winId());
    if (nativeWindow == XCB_WINDOW_NONE) {
        setError(tr("远程桌面窗口没有原生 X11 句柄。"));
        return false;
    }

    // Mutter deliberately ignores an otherwise successful XGrabKeyboard from
    // an untrusted XWayland client. Mark this concrete window as a remote-viewer
    // style client before taking the grab so Super/Win and other compositor
    // shortcuts are delivered to PlaDesk instead of the local desktop.
    QString authorizationError;
    if (!advertiseXWaylandKeyboardGrab(connection, nativeWindow, true,
                                       &authorizationError)) {
        setError(authorizationError);
        return false;
    }

    // Use Qt's XCB connection rather than opening a second X connection. The
    // Qt event dispatcher therefore receives the grabbed events as ordinary
    // key events and routes them to the focused Qt Quick item.
    const xcb_grab_keyboard_cookie_t cookie = xcb_grab_keyboard(
        connection, 1, nativeWindow, XCB_CURRENT_TIME,
        XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
    xcb_generic_error_t *xcbError = nullptr;
    xcb_grab_keyboard_reply_t *reply = xcb_grab_keyboard_reply(connection, cookie, &xcbError);

    if (xcbError) {
        const int errorCode = xcbError->error_code;
        std::free(xcbError);
        std::free(reply);
        setError(tr("X11 键盘接管失败，协议错误 %1。").arg(errorCode));
        return false;
    }
    if (!reply) {
        setError(tr("X11 未返回键盘接管结果。"));
        return false;
    }

    const uint8_t status = reply->status;
    std::free(reply);
    if (status != XCB_GRAB_STATUS_SUCCESS) {
        setError(grabFailureMessage(status));
        return false;
    }

    xcb_flush(connection);
    m_window = window;
    m_nativeConnection = reinterpret_cast<quintptr>(connection);
    m_nativeWindow = nativeWindow;
    m_windowDestroyedConnection = connect(window, &QObject::destroyed, this, [this] {
        release();
    });
    qGuiApp->installEventFilter(this);
    setActive(true);
    return true;
#else
    setError(tr("当前平台版本不支持系统级键盘接管。"));
    return false;
#endif
}

void KeyboardCapture::release()
{
#if defined(REMOTE_HAS_WAYLAND_SHORTCUT_INHIBIT)
    if (m_wayland)
        m_wayland->release();
#endif
#if defined(REMOTE_HAS_X11_KEYBOARD_CAPTURE) && QT_CONFIG(xcb)
    if (m_nativeConnection != 0) {
        auto *connection = reinterpret_cast<xcb_connection_t *>(m_nativeConnection);
        if (!xcb_connection_has_error(connection)) {
            xcb_ungrab_keyboard(connection, XCB_CURRENT_TIME);
            static_cast<void>(advertiseXWaylandKeyboardGrab(
                connection, static_cast<xcb_window_t>(m_nativeWindow), false, nullptr));
            xcb_flush(connection);
        }
    }
#endif

    if (qGuiApp)
        qGuiApp->removeEventFilter(this);
    disconnect(m_windowDestroyedConnection);
    m_windowDestroyedConnection = {};
    m_window.clear();
    m_nativeConnection = 0;
    m_nativeWindow = 0;
    setActive(false);
}

void KeyboardCapture::sendWinD()
{
    emit keyEvent(Qt::Key_Meta, true, false, {});
    emit keyEvent(Qt::Key_D, true, false, {});
    emit keyEvent(Qt::Key_D, false, false, {});
    emit keyEvent(Qt::Key_Meta, false, false, {});
}

bool KeyboardCapture::eventFilter(QObject *watched, QEvent *event)
{
    if (!m_active)
        return QObject::eventFilter(watched, event);

    if (watched == m_window
        && (event->type() == QEvent::Close || event->type() == QEvent::Hide)) {
        release();
        return QObject::eventFilter(watched, event);
    }

    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)
        && QGuiApplication::focusWindow() == m_window) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (event->type() == QEvent::KeyPress && key->key() == Qt::Key_Shift
            && key->modifiers().testFlags(Qt::ControlModifier | Qt::AltModifier)) {
            // Ctrl and Alt may already have reached the remote. The integration
            // should respond to this signal by releasing its logical modifiers.
            release();
            emit releaseShortcutTriggered();
            key->accept();
            return true;
        }

        // Once the native grab is active, route every key through one global
        // path. This keeps shortcuts remote-first even after a toolbar or the
        // floating full-screen control temporarily owns Qt Quick focus.
        emit keyEvent(key->key(), event->type() == QEvent::KeyPress,
                      key->isAutoRepeat(), key->text());
        key->accept();
        return true;
    }

    return QObject::eventFilter(watched, event);
}

void KeyboardCapture::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged();
}

void KeyboardCapture::setError(const QString &error)
{
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}

} // namespace remote
