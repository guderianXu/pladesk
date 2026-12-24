#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace remote::host {

struct WindowsHostSessionCandidate {
    std::uint32_t sessionId = 0;
    bool active = false;
    bool remote = false;
};

// Pure, deterministic policy used by the LocalSystem service. A WTS event's
// session is preferred while it remains active; otherwise an active RDP
// session wins over the physical console. This avoids binding capture to a
// stale console after an RDP logon.
class WindowsHostSessionSelector final {
  public:
    [[nodiscard]] static std::optional<std::uint32_t>
    select(const std::vector<WindowsHostSessionCandidate> &sessions,
           std::optional<std::uint32_t> preferredSessionId = std::nullopt) noexcept;
};

} // namespace remote::host
