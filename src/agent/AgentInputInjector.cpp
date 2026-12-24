#include "AgentInputInjector.h"

#include <QString>

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
#include "agent/AgentWaylandPortal.h"
#endif

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_XTEST_INPUT)
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

#if defined(Q_OS_WIN)
#include "AgentWindowsKeyMap.h"
#include "host/WindowsSecureDesktopClient.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <utility>

namespace remote::agent {
namespace {

constexpr std::uint32_t AllCapabilities = AgentInputCanPointerMove | AgentInputCanPointerButtons |
                                          AgentInputCanWheel | AgentInputCanKeys |
                                          AgentInputCanText;

class UnavailableAgentInputInjector final : public AgentInputInjector {
  public:
    explicit UnavailableAgentInputInjector(AgentInputBackendInfo info)
        : AgentInputInjector(std::move(info)) {}

  private:
    AgentInputInjectionResult injectNative(const AgentInputMessage &) override {
        return result(false, backendInfo().error);
    }
};

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_WAYLAND_PORTAL)
class WaylandPortalInputInjector final : public AgentInputInjector {
  public:
    WaylandPortalInputInjector()
        : AgentInputInjector({AgentInputBackend::WaylandPortal,
                              AgentInputCanPointerMove | AgentInputCanPointerButtons |
                                  AgentInputCanWheel | AgentInputCanKeys,
                              {}}) {}
    ~WaylandPortalInputInjector() override { (void)releaseAll(); }

  private:
    AgentInputInjectionResult injectNative(const AgentInputMessage &message) override {
        QString error;
        const bool accepted = AgentWaylandPortal::instance().inject(message, &error);
        return result(accepted, std::move(error));
    }
};
#endif

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_XTEST_INPUT)

unsigned int x11Button(const AgentPointerButton button) {
    switch (button) {
    case AgentPointerButton::Primary:
        return Button1;
    case AgentPointerButton::Middle:
        return Button2;
    case AgentPointerButton::Secondary:
        return Button3;
    case AgentPointerButton::Back:
        return 8;
    case AgentPointerButton::Forward:
        return 9;
    }
    return 0;
}

KeySym x11KeySym(const std::uint16_t usage) {
    if (usage >= 0x04 && usage <= 0x1d)
        return XK_a + (usage - 0x04);
    if (usage >= 0x1e && usage <= 0x26)
        return XK_1 + (usage - 0x1e);
    if (usage == 0x27)
        return XK_0;
    switch (usage) {
    case 0x28:
        return XK_Return;
    case 0x29:
        return XK_Escape;
    case 0x2a:
        return XK_BackSpace;
    case 0x2b:
        return XK_Tab;
    case 0x2c:
        return XK_space;
    case 0x2d:
        return XK_minus;
    case 0x2e:
        return XK_equal;
    case 0x2f:
        return XK_bracketleft;
    case 0x30:
        return XK_bracketright;
    case 0x31:
        return XK_backslash;
    case 0x33:
        return XK_semicolon;
    case 0x34:
        return XK_apostrophe;
    case 0x35:
        return XK_grave;
    case 0x36:
        return XK_comma;
    case 0x37:
        return XK_period;
    case 0x38:
        return XK_slash;
    case 0x39:
        return XK_Caps_Lock;
    case 0x3a:
        return XK_F1;
    case 0x3b:
        return XK_F2;
    case 0x3c:
        return XK_F3;
    case 0x3d:
        return XK_F4;
    case 0x3e:
        return XK_F5;
    case 0x3f:
        return XK_F6;
    case 0x40:
        return XK_F7;
    case 0x41:
        return XK_F8;
    case 0x42:
        return XK_F9;
    case 0x43:
        return XK_F10;
    case 0x44:
        return XK_F11;
    case 0x45:
        return XK_F12;
    case 0x49:
        return XK_Insert;
    case 0x4a:
        return XK_Home;
    case 0x4b:
        return XK_Page_Up;
    case 0x4c:
        return XK_Delete;
    case 0x4d:
        return XK_End;
    case 0x4e:
        return XK_Page_Down;
    case 0x4f:
        return XK_Right;
    case 0x50:
        return XK_Left;
    case 0x51:
        return XK_Down;
    case 0x52:
        return XK_Up;
    case 0x53:
        return XK_Num_Lock;
    case 0x54:
        return XK_KP_Divide;
    case 0x55:
        return XK_KP_Multiply;
    case 0x56:
        return XK_KP_Subtract;
    case 0x57:
        return XK_KP_Add;
    case 0x58:
        return XK_KP_Enter;
    case 0x59:
        return XK_KP_End;
    case 0x5a:
        return XK_KP_Down;
    case 0x5b:
        return XK_KP_Page_Down;
    case 0x5c:
        return XK_KP_Left;
    case 0x5d:
        return XK_KP_Begin;
    case 0x5e:
        return XK_KP_Right;
    case 0x5f:
        return XK_KP_Home;
    case 0x60:
        return XK_KP_Up;
    case 0x61:
        return XK_KP_Page_Up;
    case 0x62:
        return XK_KP_Insert;
    case 0x63:
        return XK_KP_Delete;
    case 0xe0:
        return XK_Control_L;
    case 0xe1:
        return XK_Shift_L;
    case 0xe2:
        return XK_Alt_L;
    case 0xe3:
        return XK_Super_L;
    case 0xe4:
        return XK_Control_R;
    case 0xe5:
        return XK_Shift_R;
    case 0xe6:
        return XK_Alt_R;
    case 0xe7:
        return XK_Super_R;
    default:
        return NoSymbol;
    }
}

class X11AgentInputInjector final : public AgentInputInjector {
  public:
    X11AgentInputInjector() : AgentInputInjector({AgentInputBackend::X11, 0, {}}) {
        m_display = XOpenDisplay(nullptr);
        if (!m_display) {
            setFailure(
                QStringLiteral("无法打开 X11 显示；输入注入需要有效的 X11 会话。"));
            return;
        }
        int eventBase = 0;
        int errorBase = 0;
        int major = 0;
        int minor = 0;
        if (!XTestQueryExtension(m_display, &eventBase, &errorBase, &major, &minor)) {
            setFailure(QStringLiteral("X11 XTEST 扩展不可用。"));
            XCloseDisplay(m_display);
            m_display = nullptr;
            return;
        }
        setReady();
    }

    ~X11AgentInputInjector() override {
        static_cast<void>(releaseAll());
        if (m_display)
            XCloseDisplay(m_display);
    }

  private:
    void setReady() {
        m_ready = true;
        m_info = {AgentInputBackend::X11, AllCapabilities, {}};
    }
    void setFailure(QString error) {
        m_info = {AgentInputBackend::Unsupported, 0, std::move(error)};
    }

    AgentInputInjectionResult injectNative(const AgentInputMessage &message) override {
        if (!m_ready || !m_display)
            return result(false, backendInfo().error);
        bool ok = false;
        switch (message.type) {
        case AgentInputType::PointerMove:
            ok = move(message.pointerMove.x, message.pointerMove.y);
            break;
        case AgentInputType::PointerButton:
            ok = move(message.pointerButton.x, message.pointerButton.y) &&
                 XTestFakeButtonEvent(m_display, x11Button(message.pointerButton.button),
                                      message.pointerButton.action == AgentButtonAction::Press,
                                      CurrentTime) != 0;
            break;
        case AgentInputType::Wheel:
            ok = move(message.wheel.x, message.wheel.y) && wheel(message.wheel);
            break;
        case AgentInputType::Key:
            ok = key(message.key.usage, message.key.action != AgentKeyAction::Release);
            break;
        case AgentInputType::Text:
            ok = text(message.text.utf8);
            break;
        case AgentInputType::ReleaseAll:
            return result(true);
        }
        if (ok)
            XFlush(m_display);
        return result(ok, ok ? QString() : QStringLiteral("XTEST 拒绝了输入事件。"));
    }

    bool move(const std::uint16_t x, const std::uint16_t y) const {
        const int screen = DefaultScreen(m_display);
        const int width = DisplayWidth(m_display, screen);
        const int height = DisplayHeight(m_display, screen);
        if (width <= 0 || height <= 0)
            return false;
        const auto px = static_cast<int>((static_cast<std::uint64_t>(x) * (width - 1)) / 65535U);
        const auto py = static_cast<int>((static_cast<std::uint64_t>(y) * (height - 1)) / 65535U);
        return XTestFakeMotionEvent(m_display, screen, px, py, CurrentTime) != 0;
    }
    bool key(const std::uint16_t usage, const bool pressed) const {
        const auto keySym = x11KeySym(usage);
        const auto keyCode = keySym == NoSymbol ? 0 : XKeysymToKeycode(m_display, keySym);
        return keyCode != 0 && XTestFakeKeyEvent(m_display, keyCode, pressed, CurrentTime) != 0;
    }
    bool wheel(const AgentWheelInput &input) const {
        const auto click = [this](const unsigned int button, const int count) {
            for (int index = 0; index < count; ++index) {
                if (!XTestFakeButtonEvent(m_display, button, True, CurrentTime) ||
                    !XTestFakeButtonEvent(m_display, button, False, CurrentTime))
                    return false;
            }
            return true;
        };
        return (input.vertical == 0 ||
                click(input.vertical > 0 ? 4 : 5, std::abs(input.vertical))) &&
               (input.horizontal == 0 ||
                click(input.horizontal > 0 ? 6 : 7, std::abs(input.horizontal)));
    }
    bool text(const QByteArray &utf8) const {
        // XTEST can faithfully synthesize this portable subset only; non-ASCII text needs IME
        // integration, which XTEST does not expose safely.
        for (const auto character : utf8) {
            const auto byte = static_cast<unsigned char>(character);
            const auto keyCode =
                ((byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || byte == ' ')
                    ? XKeysymToKeycode(m_display, static_cast<KeySym>(byte))
                    : 0;
            if (keyCode == 0 || !XTestFakeKeyEvent(m_display, keyCode, True, CurrentTime) ||
                !XTestFakeKeyEvent(m_display, keyCode, False, CurrentTime))
                return false;
        }
        return true;
    }
    Display *m_display = nullptr;
    bool m_ready = false;
};

#endif

#if defined(Q_OS_WIN)
class WindowsAgentInputInjector final : public AgentInputInjector {
  public:
    WindowsAgentInputInjector()
        : AgentInputInjector({AgentInputBackend::Windows, AllCapabilities, {}}) {}
    ~WindowsAgentInputInjector() override {
        (void)releaseAll();
    }

  private:
    AgentInputInjectionResult injectNative(const AgentInputMessage &message) override {
        auto &secureDesktop = remote::host::WindowsSecureDesktopClient::instance();
        if (secureDesktop.active()) {
            if (secureDesktop.sendInput(message))
                return result(true);
            return result(
                false,
                QStringLiteral("Windows 安全桌面输入桥拒绝了此事件。"));
        }
        INPUT input{};
        input.type = INPUT_MOUSE;
        switch (message.type) {
        case AgentInputType::PointerMove:
            input.mi.dx = message.pointerMove.x;
            input.mi.dy = message.pointerMove.y;
            input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
            break;
        case AgentInputType::PointerButton: {
            input.mi.dx = message.pointerButton.x;
            input.mi.dy = message.pointerButton.y;
            input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
            const bool down = message.pointerButton.action == AgentButtonAction::Press;
            switch (message.pointerButton.button) {
            case AgentPointerButton::Primary:
                input.mi.dwFlags |= down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
                break;
            case AgentPointerButton::Middle:
                input.mi.dwFlags |= down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
                break;
            case AgentPointerButton::Secondary:
                input.mi.dwFlags |= down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
                break;
            case AgentPointerButton::Back:
                input.mi.dwFlags |= down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
                input.mi.mouseData = XBUTTON1;
                break;
            case AgentPointerButton::Forward:
                input.mi.dwFlags |= down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
                input.mi.mouseData = XBUTTON2;
                break;
            }
            break;
        }
        case AgentInputType::Wheel:
            input.mi.dx = message.wheel.x;
            input.mi.dy = message.wheel.y;
            input.mi.dwFlags =
                MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK |
                (message.wheel.vertical != 0 ? MOUSEEVENTF_WHEEL : MOUSEEVENTF_HWHEEL);
            input.mi.mouseData = static_cast<DWORD>(
                (message.wheel.vertical != 0 ? message.wheel.vertical : message.wheel.horizontal) *
                WHEEL_DELTA);
            break;
        case AgentInputType::Key: {
            input.type = INPUT_KEYBOARD;
            const auto mapped = AgentWindowsKeyMap::keyInput(
                message.key.usage, message.key.action == AgentKeyAction::Release);
            if (!mapped)
                return result(false,
                              QStringLiteral("此 USB HID 用法没有对应的 Windows 扫描码。"));
            input.ki.wScan = mapped->scanCode;
            input.ki.dwFlags = KEYEVENTF_SCANCODE | (mapped->extended ? KEYEVENTF_EXTENDEDKEY : 0) |
                               (mapped->keyUp ? KEYEVENTF_KEYUP : 0);
            break;
        }
        case AgentInputType::Text: {
            const auto text = QString::fromUtf8(message.text.utf8);
            for (const auto unit : text) {
                INPUT unicode{};
                unicode.type = INPUT_KEYBOARD;
                unicode.ki.wScan = unit.unicode();
                unicode.ki.dwFlags = KEYEVENTF_UNICODE;
                if (SendInput(1, &unicode, sizeof(unicode)) != 1)
                    return result(false,
                                  QStringLiteral("SendInput 注入 Unicode 文本失败。"));
                unicode.ki.dwFlags |= KEYEVENTF_KEYUP;
                if (SendInput(1, &unicode, sizeof(unicode)) != 1)
                    return result(false,
                                  QStringLiteral("SendInput 释放 Unicode 文本失败。"));
            }
            return result(true);
        }
        case AgentInputType::ReleaseAll:
            return result(true);
        }
        return SendInput(1, &input, sizeof(input)) == 1
                   ? result(true)
                   : result(false, QStringLiteral("SendInput 拒绝了输入事件。"));
    }
};
#endif

} // namespace

AgentInputInjector::AgentInputInjector(AgentInputBackendInfo info) : m_info(std::move(info)) {}

AgentInputBackend AgentInputInjector::nativePlatform() noexcept {
#if defined(Q_OS_ANDROID) || defined(Q_OS_MACOS)
    return AgentInputBackend::ControllerOnly;
#elif defined(Q_OS_WIN)
    return AgentInputBackend::Windows;
#elif defined(Q_OS_LINUX)
#if defined(REMOTE_HAS_WAYLAND_PORTAL)
    if (AgentWaylandPortal::shouldUse())
        return AgentInputBackend::WaylandPortal;
#endif
    return AgentInputBackend::X11;
#else
    return AgentInputBackend::Unsupported;
#endif
}

std::unique_ptr<AgentInputInjector> AgentInputInjector::createNative() {
#if defined(Q_OS_ANDROID)
    return std::make_unique<UnavailableAgentInputInjector>(AgentInputBackendInfo{
        AgentInputBackend::ControllerOnly, 0,
        QStringLiteral(
            "Android agents are controller-only; host input injection is unsupported.")});
#elif defined(Q_OS_MACOS)
    return std::make_unique<UnavailableAgentInputInjector>(AgentInputBackendInfo{
        AgentInputBackend::ControllerOnly, 0,
        QStringLiteral("当前 Agent 不支持 macOS 主机输入注入。")});
#elif defined(Q_OS_WIN)
    return std::make_unique<WindowsAgentInputInjector>();
#elif defined(Q_OS_LINUX)
    if (qEnvironmentVariable("XDG_SESSION_TYPE")
                .compare(QStringLiteral("wayland"), Qt::CaseInsensitive) == 0 ||
        qEnvironmentVariableIsSet("WAYLAND_DISPLAY")) {
#if defined(REMOTE_HAS_WAYLAND_PORTAL)
        return std::make_unique<WaylandPortalInputInjector>();
#else
        return std::make_unique<UnavailableAgentInputInjector>(AgentInputBackendInfo{
            AgentInputBackend::Unsupported, 0,
            QStringLiteral(
                "Wayland host input injection was not included in this build.")});
#endif
    }
#if defined(REMOTE_HAS_XTEST_INPUT)
    // XOpenDisplay and XTestQueryExtension below are both required before activation.
    return std::make_unique<X11AgentInputInjector>();
#else
    return std::make_unique<UnavailableAgentInputInjector>(
        AgentInputBackendInfo{AgentInputBackend::Unsupported, 0,
                              QStringLiteral("Linux X11 输入注入需要 XTEST。")});
#endif
#else
    return std::make_unique<UnavailableAgentInputInjector>(AgentInputBackendInfo{
        AgentInputBackend::Unsupported, 0,
        QStringLiteral("当前主机平台没有可用的输入注入后端。")});
#endif
}

AgentInputInjectionResult AgentInputInjector::result(const bool accepted, QString error) const {
    return {accepted, m_info.backend, m_info.capabilities,
            accepted ? QString() : (error.isEmpty() ? m_info.error : std::move(error))};
}

bool AgentInputInjector::supports(const AgentInputMessage &message) const noexcept {
    const std::uint32_t capability = [message]() -> std::uint32_t {
        switch (message.type) {
        case AgentInputType::PointerMove:
            return AgentInputCanPointerMove;
        case AgentInputType::PointerButton:
            return AgentInputCanPointerButtons;
        case AgentInputType::Wheel:
            return AgentInputCanWheel;
        case AgentInputType::Key:
            return AgentInputCanKeys;
        case AgentInputType::Text:
            return AgentInputCanText;
        case AgentInputType::ReleaseAll:
            return 0U;
        }
        return 0U;
    }();
    return capability != 0 && (m_info.capabilities & capability) == capability;
}

AgentInputInjectionResult AgentInputInjector::inject(const AgentInputMessage &message) {
    if (message.type == AgentInputType::ReleaseAll)
        return releaseAll();
    if (!supports(message))
        return result(false, m_info.error.isEmpty()
                                 ? QStringLiteral("当前不支持此输入能力。")
                                 : m_info.error);
    auto nativeResult = injectNative(message);
    if (nativeResult.accepted)
        updatePressedState(message);
    return nativeResult;
}

AgentInputInjectionResult AgentInputInjector::releaseAll() {
    if (!hasPressedInput())
        return result(m_info.capabilities != 0);
    for (std::uint16_t usage = 0; usage < m_pressedKeys.size(); ++usage) {
        if (!m_pressedKeys[usage])
            continue;
        AgentInputMessage message;
        message.type = AgentInputType::Key;
        message.key = {usage, 0, AgentKeyAction::Release};
        const auto release = injectNative(message);
        if (!release.accepted)
            return release;
        m_pressedKeys[usage] = false;
    }
    for (std::uint8_t index = 0; index != 5; ++index) {
        if ((m_pressedButtons & (1U << index)) == 0)
            continue;
        AgentInputMessage message;
        message.type = AgentInputType::PointerButton;
        message.pointerButton = {static_cast<AgentPointerButton>(index + 1),
                                 AgentButtonAction::Release,
                                 static_cast<std::uint8_t>(m_pressedButtons & ~(1U << index)),
                                 m_lastPointerX, m_lastPointerY};
        const auto release = injectNative(message);
        if (!release.accepted)
            return release;
        m_pressedButtons &= static_cast<std::uint8_t>(~(1U << index));
    }
    return result(true);
}

bool AgentInputInjector::hasPressedInput() const noexcept {
    return m_pressedButtons != 0 || std::any_of(m_pressedKeys.begin(), m_pressedKeys.end(),
                                                [](const bool pressed) { return pressed; });
}

void AgentInputInjector::updatePressedState(const AgentInputMessage &message) noexcept {
    if (message.type == AgentInputType::PointerMove) {
        m_lastPointerX = message.pointerMove.x;
        m_lastPointerY = message.pointerMove.y;
    } else if (message.type == AgentInputType::PointerButton) {
        m_lastPointerX = message.pointerButton.x;
        m_lastPointerY = message.pointerButton.y;
        const auto bit = static_cast<std::uint8_t>(message.pointerButton.button) - 1;
        if (message.pointerButton.action == AgentButtonAction::Release)
            m_pressedButtons &= static_cast<std::uint8_t>(~(1U << bit));
        else
            m_pressedButtons |= static_cast<std::uint8_t>(1U << bit);
    } else if (message.type == AgentInputType::Wheel) {
        m_lastPointerX = message.wheel.x;
        m_lastPointerY = message.wheel.y;
    } else if (message.type == AgentInputType::Key) {
        if (message.key.action == AgentKeyAction::Release)
            m_pressedKeys[message.key.usage] = false;
        else
            m_pressedKeys[message.key.usage] = true;
    }
}

} // namespace remote::agent
