#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace remote::platform {

inline constexpr std::uint32_t WindowsVirtualDisplayMagic = 0x44564d52U; // "RMVD"
inline constexpr std::uint32_t WindowsVirtualDisplayProtocolVersion = 1;
inline constexpr std::size_t WindowsVirtualDisplayMaximumModes = 32;
inline constexpr std::uint32_t WindowsVirtualDisplayDeviceType = 0x8337;
inline constexpr std::uint32_t WindowsVirtualDisplayQueryFunction = 0x800;
inline constexpr std::uint32_t WindowsVirtualDisplaySetModeFunction = 0x801;

// {9F7DE716-748A-4DF7-8A11-3A5DE2A98475}. Keep this byte representation
// platform-neutral so the application, driver and validation tests share one
// protocol definition without pulling Windows headers into portable tests.
inline constexpr std::array<std::uint8_t, 16> WindowsVirtualDisplayInterfaceBytes = {
    0x16, 0xe7, 0x7d, 0x9f, 0x8a, 0x74, 0xf7, 0x4d, 0x8a, 0x11, 0x3a, 0x5d, 0xe2, 0xa9, 0x84, 0x75};

struct WindowsVirtualDisplayModeWire {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t refreshHz = 0;
    std::uint32_t dpiScale = 0;
    bool operator==(const WindowsVirtualDisplayModeWire &) const = default;
};

struct WindowsVirtualDisplayCapabilitiesWire {
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t modeCount = 0;
    std::uint32_t active = 0;
    WindowsVirtualDisplayModeWire activeMode{};
    std::array<WindowsVirtualDisplayModeWire, WindowsVirtualDisplayMaximumModes> modes{};
};

struct WindowsVirtualDisplaySetModeWire {
    std::uint32_t magic = WindowsVirtualDisplayMagic;
    std::uint32_t version = WindowsVirtualDisplayProtocolVersion;
    std::uint32_t enabled = 0;
    WindowsVirtualDisplayModeWire mode{};
};

[[nodiscard]] constexpr bool
validWindowsVirtualDisplayMode(const WindowsVirtualDisplayModeWire &mode) noexcept {
    return mode.width >= 640 && mode.width <= 7680 && mode.height >= 480 && mode.height <= 4320 &&
           mode.refreshHz >= 30 && mode.refreshHz <= 240 && mode.dpiScale >= 100 &&
           mode.dpiScale <= 300;
}

[[nodiscard]] constexpr bool validWindowsVirtualDisplayCapabilities(
    const WindowsVirtualDisplayCapabilitiesWire &capabilities) noexcept {
    if (capabilities.magic != WindowsVirtualDisplayMagic ||
        capabilities.version != WindowsVirtualDisplayProtocolVersion ||
        capabilities.modeCount == 0 || capabilities.modeCount > WindowsVirtualDisplayMaximumModes ||
        capabilities.active > 1)
        return false;
    for (std::size_t index = 0; index < capabilities.modeCount; ++index) {
        if (!validWindowsVirtualDisplayMode(capabilities.modes[index]))
            return false;
    }
    return capabilities.active == 0 || validWindowsVirtualDisplayMode(capabilities.activeMode);
}

[[nodiscard]] constexpr std::optional<WindowsVirtualDisplayModeWire>
selectWindowsVirtualDisplayMode(const WindowsVirtualDisplayCapabilitiesWire &capabilities,
                                const std::uint32_t width, const std::uint32_t height,
                                const std::uint32_t dpiScale,
                                const std::uint32_t maximumRefreshHz) noexcept {
    if (!validWindowsVirtualDisplayCapabilities(capabilities) || width == 0 || height == 0 ||
        dpiScale == 0 || maximumRefreshHz == 0)
        return std::nullopt;
    std::optional<WindowsVirtualDisplayModeWire> selected;
    for (std::size_t index = 0; index < capabilities.modeCount; ++index) {
        const auto mode = capabilities.modes[index];
        if (mode.width != width || mode.height != height || mode.dpiScale != dpiScale ||
            mode.refreshHz > maximumRefreshHz)
            continue;
        if (!selected || mode.refreshHz > selected->refreshHz)
            selected = mode;
    }
    return selected;
}

static_assert(sizeof(WindowsVirtualDisplayModeWire) == 16);
static_assert(sizeof(WindowsVirtualDisplaySetModeWire) == 28);
static_assert(sizeof(WindowsVirtualDisplayCapabilitiesWire) == 544);

} // namespace remote::platform
