#include "host/WindowsHostSessionSelector.h"

namespace remote::host {

std::optional<std::uint32_t>
WindowsHostSessionSelector::select(const std::vector<WindowsHostSessionCandidate> &sessions,
                                   const std::optional<std::uint32_t> preferredSessionId) noexcept {
    if (preferredSessionId) {
        for (const auto &session : sessions) {
            if (session.active && session.sessionId != 0 &&
                session.sessionId == *preferredSessionId)
                return session.sessionId;
        }
    }

    std::optional<std::uint32_t> remote;
    std::optional<std::uint32_t> console;
    for (const auto &session : sessions) {
        if (!session.active || session.sessionId == 0)
            continue;
        auto &selected = session.remote ? remote : console;
        if (!selected || session.sessionId > *selected)
            selected = session.sessionId;
    }
    return remote ? remote : console;
}

} // namespace remote::host
