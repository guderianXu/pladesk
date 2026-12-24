#pragma once

#include <cstdint>
#include <optional>

namespace remote {

struct RemoteDisplayLayout {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t desktopScaleFactor = 100;

    bool operator==(const RemoteDisplayLayout &) const = default;
};

// RDPEDISP capability notifications can be repeated whenever the graphics
// stack is reactivated. Keep those notifications from retransmitting a layout
// that already caused the reactivation in the first place.
class DisplayLayoutRequestGate final {
public:
    void initialize(RemoteDisplayLayout applied) noexcept;
    void request(RemoteDisplayLayout requested) noexcept;
    [[nodiscard]] bool shouldTransmit() const noexcept;
    [[nodiscard]] RemoteDisplayLayout requested() const noexcept { return m_requested; }
    void markTransmitted() noexcept;
    void markApplied(RemoteDisplayLayout applied) noexcept;
    void resetTransport() noexcept;

private:
    RemoteDisplayLayout m_applied;
    RemoteDisplayLayout m_requested;
    std::optional<RemoteDisplayLayout> m_lastTransmitted;
    bool m_pending = false;
};

} // namespace remote
