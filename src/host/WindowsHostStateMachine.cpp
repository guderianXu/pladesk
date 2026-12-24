#include "host/WindowsHostStateMachine.h"

namespace remote::host {

WindowsHostTransition
WindowsHostStateMachine::transition(const WindowsHostSessionHostAction sessionAction,
                                    const WindowsHostSessionHostAction secureAction) const {
    return {m_state,
            m_activeSessionId,
            true,
            m_state == WindowsHostSessionState::Interactive,
            sessionAction,
            secureAction,
            m_state == WindowsHostSessionState::Locked ? WindowsHostDesktopKind::Winlogon
                                                       : WindowsHostDesktopKind::Default};
}

WindowsHostTransition WindowsHostStateMachine::snapshot() const noexcept {
    return transition(WindowsHostSessionHostAction::None);
}

WindowsHostTransition WindowsHostStateMachine::apply(const WindowsHostWtsEvent event,
                                                     const std::uint32_t sessionId) {
    const bool currentSession = m_activeSessionId && *m_activeSessionId == sessionId;
    switch (event) {
    case WindowsHostWtsEvent::ActiveSessionChanged: {
        if (sessionId == 0) {
            const bool hadHost = m_activeSessionId.has_value();
            const bool hadSecureHost = m_state == WindowsHostSessionState::Locked;
            m_activeSessionId.reset();
            m_state = WindowsHostSessionState::NoSession;
            return transition(hadHost ? WindowsHostSessionHostAction::Stop
                                      : WindowsHostSessionHostAction::None,
                              hadSecureHost ? WindowsHostSessionHostAction::Stop
                                            : WindowsHostSessionHostAction::None);
        }
        if (currentSession && m_state == WindowsHostSessionState::Interactive)
            return snapshot();
        const bool hadSession = m_activeSessionId.has_value();
        const bool hadSecureHost = m_state == WindowsHostSessionState::Locked;
        m_activeSessionId = sessionId;
        m_state = WindowsHostSessionState::Interactive;
        return transition(hadSession ? WindowsHostSessionHostAction::Rebuild
                                     : WindowsHostSessionHostAction::Start,
                          hadSecureHost ? WindowsHostSessionHostAction::Stop
                                        : WindowsHostSessionHostAction::None);
    }
    case WindowsHostWtsEvent::SessionLocked:
        if (!currentSession)
            return snapshot();
        if (m_state == WindowsHostSessionState::Locked)
            return snapshot();
        m_state = WindowsHostSessionState::Locked;
        return transition(WindowsHostSessionHostAction::None, WindowsHostSessionHostAction::Start);
    case WindowsHostWtsEvent::SessionUnlocked:
        if (!currentSession || m_state != WindowsHostSessionState::Locked)
            return snapshot();
        m_state = WindowsHostSessionState::Interactive;
        return transition(WindowsHostSessionHostAction::None, WindowsHostSessionHostAction::Stop);
    case WindowsHostWtsEvent::SessionDisconnected:
        if (!currentSession)
            return snapshot();
        {
            const bool hadSecureHost = m_state == WindowsHostSessionState::Locked;
            m_state = WindowsHostSessionState::Disconnected;
            return transition(WindowsHostSessionHostAction::Stop,
                              hadSecureHost ? WindowsHostSessionHostAction::Stop
                                            : WindowsHostSessionHostAction::None);
        }
    case WindowsHostWtsEvent::SessionLogoff:
        if (!currentSession)
            return snapshot();
        {
            const bool hadSecureHost = m_state == WindowsHostSessionState::Locked;
            m_activeSessionId.reset();
            m_state = WindowsHostSessionState::NoSession;
            return transition(WindowsHostSessionHostAction::Stop,
                              hadSecureHost ? WindowsHostSessionHostAction::Stop
                                            : WindowsHostSessionHostAction::None);
        }
    }
    return snapshot();
}

} // namespace remote::host
