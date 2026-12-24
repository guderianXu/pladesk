#pragma once

#include <chrono>
#include <cstdint>

namespace remote {

class ReconnectPolicy final {
public:
    static constexpr std::uint32_t maximumAttempts = 5;

    // FreeRDP performs the current reconnect immediately and applies this
    // delay only after it fails, before advancing to the next attempt.
    [[nodiscard]] static constexpr std::chrono::milliseconds
    delayAfterFailure(std::uint32_t zeroBasedAttempt) noexcept
    {
        if (zeroBasedAttempt >= maximumAttempts - 1)
            return std::chrono::milliseconds::zero();
        constexpr std::uint32_t maximumShift = 3;
        const std::uint32_t shift = zeroBasedAttempt < maximumShift
            ? zeroBasedAttempt : maximumShift;
        return std::chrono::milliseconds(1000U << shift);
    }
};

} // namespace remote
