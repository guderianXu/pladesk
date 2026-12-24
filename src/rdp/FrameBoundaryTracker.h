#pragma once

#include <cstddef>

namespace remote {

// Decides when a group of RDP drawing operations represents a complete frame.
// The tracker is deliberately independent of Qt and FreeRDP so callback glue
// can be tested without a live connection.
class FrameBoundaryTracker final {
public:
    enum class MarkerSource {
        Surface,
        AltSec,
    };

    enum class MarkerAction {
        Begin,
        End,
    };

    // Returns true when the caller should publish the current framebuffer.
    // `dirty` is ignored for BEGIN markers. A failed BEGIN is not opened; a
    // failed END still closes its matching boundary but cannot publish.
    [[nodiscard]] bool onMarker(MarkerSource source,
                                MarkerAction action,
                                bool originalCallbackSucceeded,
                                bool dirty) noexcept;

    // Called after the original EndPaint callback. Dirty paints inside one or
    // more frame markers are accumulated until the outermost END marker.
    [[nodiscard]] bool onEndPaint(bool originalCallbackSucceeded,
                                  bool dirty) noexcept;

    [[nodiscard]] bool markerActive() const noexcept;
    void reset() noexcept;

private:
    [[nodiscard]] std::size_t &depth(MarkerSource source) noexcept;
    [[nodiscard]] std::size_t totalDepth() const noexcept;

    std::size_t m_surfaceDepth = 0;
    std::size_t m_altSecDepth = 0;
    bool m_dirtyWhileMarked = false;
    bool m_suppressNextEndPaint = false;
};

} // namespace remote
