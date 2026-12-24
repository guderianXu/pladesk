#pragma once

#include <cstdint>
#include <optional>

namespace remote::host {

enum class WindowsHostSessionState { NoSession, Interactive, Locked, Disconnected };
enum class WindowsHostWtsEvent {
    ActiveSessionChanged,
    SessionLocked,
    SessionUnlocked,
    SessionDisconnected,
    SessionLogoff
};
enum class WindowsHostSessionHostAction { None, Stop, Start, Rebuild };
enum class WindowsHostDesktopKind { Default, Winlogon };

struct WindowsHostTransition {
    WindowsHostSessionState state = WindowsHostSessionState::NoSession;
    std::optional<std::uint32_t> activeSessionId;
    bool serviceOnline = true;
    bool sessionHostInteractive = false;
    WindowsHostSessionHostAction sessionHostAction = WindowsHostSessionHostAction::None;
    WindowsHostSessionHostAction secureHostAction = WindowsHostSessionHostAction::None;
    WindowsHostDesktopKind desktop = WindowsHostDesktopKind::Default;
};

// Platform-neutral WTS policy. The service maps real WTS notifications into
// these events; this object never captures a desktop or injects input.
class WindowsHostStateMachine final {
  public:
    [[nodiscard]] WindowsHostTransition apply(WindowsHostWtsEvent event, std::uint32_t sessionId);
    [[nodiscard]] WindowsHostTransition snapshot() const noexcept;

  private:
    [[nodiscard]] WindowsHostTransition transition(
        WindowsHostSessionHostAction sessionAction,
        WindowsHostSessionHostAction secureAction = WindowsHostSessionHostAction::None) const;

    WindowsHostSessionState m_state = WindowsHostSessionState::NoSession;
    std::optional<std::uint32_t> m_activeSessionId;
};

} // namespace remote::host
