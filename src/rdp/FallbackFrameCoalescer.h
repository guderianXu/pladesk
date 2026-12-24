#pragma once

#include <chrono>
#include <optional>

namespace remote {

// EndPaint is a transport update boundary, not necessarily a complete visual
// frame. Servers without protocol frame markers can therefore expose partially
// composed desktops. This state machine waits briefly for adjacent paint blocks
// while enforcing a strict maximum latency for continuous motion.
class FallbackFrameCoalescer final {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;

    static constexpr Duration quietWindow = std::chrono::milliseconds{8};
    static constexpr Duration maximumLatency = std::chrono::milliseconds{24};

    void schedule(TimePoint now) noexcept;
    [[nodiscard]] bool consumeIfDue(TimePoint now) noexcept;
    [[nodiscard]] std::optional<Duration> delayUntil(TimePoint now) const noexcept;
    [[nodiscard]] bool pending() const noexcept { return m_pending; }
    void cancel() noexcept;

private:
    [[nodiscard]] TimePoint deadline() const noexcept;

    bool m_pending = false;
    TimePoint m_firstUpdate{};
    TimePoint m_lastUpdate{};
};

} // namespace remote
