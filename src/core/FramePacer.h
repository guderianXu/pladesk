#pragma once

#include <chrono>
#include <cstdint>

namespace remote {

// Limits frame presentation without delaying an already-established deadline.
// The caller owns the actual latest-frame mailbox and schedules wake() from a
// Schedule decision. FramePacer is intentionally independent of Qt and of the
// timer implementation used by the caller.
class FramePacer final {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;
    using AttemptId = std::uint64_t;
    using Ticket = std::uint64_t;

    enum class Action {
        Ignore,
        Present,
        Schedule,
    };

    struct Decision final {
        Action action = Action::Ignore;
        Duration delay = Duration::zero();
        Ticket ticket = 0;
    };

    static constexpr unsigned targetFramesPerSecond = 60;

    [[nodiscard]] static constexpr Duration framePeriod() noexcept
    {
        using OneFrame =
            std::chrono::duration<std::int64_t, std::ratio<1, targetFramesPerSecond>>;
        return std::chrono::ceil<Duration>(OneFrame{1});
    }

    void start(AttemptId attempt) noexcept;
    void stop() noexcept;

    [[nodiscard]] Decision frameAvailable(AttemptId attempt, TimePoint now) noexcept;
    [[nodiscard]] Decision wake(AttemptId attempt, Ticket ticket, TimePoint now) noexcept;

private:
    [[nodiscard]] static constexpr Decision ignore() noexcept { return {}; }
    [[nodiscard]] static constexpr Decision present() noexcept
    {
        return {Action::Present, Duration::zero(), 0};
    }

    [[nodiscard]] Decision schedule(Duration delay) noexcept;
    [[nodiscard]] Ticket issueTicket() noexcept;
    void markPresented(TimePoint now) noexcept;

    bool m_active = false;
    bool m_hasPresented = false;
    AttemptId m_attempt = 0;
    // A nonzero ticket represents the single pending mailbox presentation.
    Ticket m_scheduledTicket = 0;
    Ticket m_lastIssuedTicket = 0;
    TimePoint m_deadline{};
};

} // namespace remote
