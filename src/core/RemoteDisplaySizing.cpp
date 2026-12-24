#include "core/RemoteDisplaySizing.h"

#include <algorithm>
#include <cstdint>

namespace remote {

EffectiveRemoteDisplayLayout remoteDisplayLayout(const std::uint32_t baseWidth,
                                                 const std::uint32_t baseHeight,
                                                 const std::uint32_t contentScaleFactor,
                                                 const RemoteScalingMode mode) noexcept {
    const std::uint32_t boundedScale =
        std::clamp(contentScaleFactor, std::uint32_t{100}, std::uint32_t{500});
    const std::uint32_t boundedWidth =
        std::clamp(baseWidth, kMinimumRemoteFramebufferWidth, kMaximumRemoteFramebufferDimension);
    const std::uint32_t boundedHeight =
        std::clamp(baseHeight, kMinimumRemoteFramebufferHeight, kMaximumRemoteFramebufferDimension);

    if (mode == RemoteScalingMode::ServerDpi) {
        return {boundedWidth & ~std::uint32_t{1}, boundedHeight, boundedScale, boundedScale};
    }

    // RDPEDISP's DPI fields are advisory and some servers ignore them. In the
    // default compatibility mode, make the visible size deterministic by
    // reducing the remote workspace and letting Qt Quick scale the complete
    // framebuffer to the viewport. For example, 3840x2160 at 200% becomes a
    // 1920x1080 remote workspace rendered across the same local viewport.
    const std::uint64_t scaledWidth = static_cast<std::uint64_t>(boundedWidth) * 100 / boundedScale;
    const std::uint64_t scaledHeight =
        static_cast<std::uint64_t>(boundedHeight) * 100 / boundedScale;
    const std::uint32_t width =
        std::clamp(static_cast<std::uint32_t>(scaledWidth), kMinimumRemoteFramebufferWidth,
                   kMaximumRemoteFramebufferDimension) &
        ~std::uint32_t{1};
    const std::uint32_t height =
        std::clamp(static_cast<std::uint32_t>(scaledHeight), kMinimumRemoteFramebufferHeight,
                   kMaximumRemoteFramebufferDimension);

    return {width, height, boundedScale, 100};
}

} // namespace remote
