#pragma once

#include <cstdint>

namespace remote::agent {

// Pure policy used by the Wayland Portal runtime and unit tests. Source type
// values are defined by org.freedesktop.portal.ScreenCast.
struct AgentWaylandHeadlessPolicy final {
    static constexpr std::uint32_t MonitorSource = 1U;
    static constexpr std::uint32_t VirtualSource = 4U;

    [[nodiscard]] static constexpr bool
    shouldStartVirtual(bool hasPhysicalOutput, std::uint32_t availableSourceTypes) noexcept {
        return !hasPhysicalOutput &&
               (availableSourceTypes & VirtualSource) != 0;
    }

    [[nodiscard]] static constexpr bool
    canFallbackToVirtual(bool automaticFallbackEnabled, bool usingPhysicalSource,
                         std::uint32_t availableSourceTypes) noexcept {
        return automaticFallbackEnabled && usingPhysicalSource &&
               (availableSourceTypes & VirtualSource) != 0;
    }
};

} // namespace remote::agent
