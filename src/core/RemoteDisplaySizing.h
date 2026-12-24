#pragma once

#include <cstdint>

namespace remote {

inline constexpr std::uint32_t kMinimumRemoteFramebufferWidth = 320;
inline constexpr std::uint32_t kMinimumRemoteFramebufferHeight = 200;
inline constexpr std::uint32_t kMaximumRemoteFramebufferDimension = 8192;

enum class RemoteScalingMode { Compatibility, ServerDpi };

struct EffectiveRemoteDisplayLayout {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t contentScaleFactor = 100;
    std::uint32_t protocolDesktopScaleFactor = 100;
};

[[nodiscard]] EffectiveRemoteDisplayLayout remoteDisplayLayout(std::uint32_t baseWidth,
                                                               std::uint32_t baseHeight,
                                                               std::uint32_t contentScaleFactor,
                                                               RemoteScalingMode mode) noexcept;

} // namespace remote
