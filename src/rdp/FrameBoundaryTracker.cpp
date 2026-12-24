#include "rdp/FrameBoundaryTracker.h"

namespace remote {

bool FrameBoundaryTracker::onMarker(const MarkerSource source,
                                    const MarkerAction action,
                                    const bool originalCallbackSucceeded,
                                    const bool dirty) noexcept
{
    if (action == MarkerAction::Begin) {
        if (originalCallbackSucceeded)
            ++depth(source);
        return false;
    }

    std::size_t &sourceDepth = depth(source);
    if (sourceDepth > 0)
        --sourceDepth;

    // A nested or unmatched marker cannot terminate a different source's
    // active frame. Preserve valid dirty work for the eventual outermost END.
    if (markerActive()) {
        if (originalCallbackSucceeded)
            m_dirtyWhileMarked = m_dirtyWhileMarked || dirty;
        return false;
    }

    const bool shouldPublish = originalCallbackSucceeded
        && (m_dirtyWhileMarked || dirty);
    m_dirtyWhileMarked = false;

    if (shouldPublish)
        m_suppressNextEndPaint = true;
    return shouldPublish;
}

bool FrameBoundaryTracker::onEndPaint(const bool originalCallbackSucceeded,
                                      const bool dirty) noexcept
{
    if (markerActive()) {
        if (originalCallbackSucceeded)
            m_dirtyWhileMarked = m_dirtyWhileMarked || dirty;
        return false;
    }

    // A marker END can publish while it is being processed inside this paint.
    // Consume exactly the following EndPaint notification to avoid sending the
    // same framebuffer twice, regardless of whether that callback succeeded.
    if (m_suppressNextEndPaint) {
        m_suppressNextEndPaint = false;
        return false;
    }

    return originalCallbackSucceeded && dirty;
}

bool FrameBoundaryTracker::markerActive() const noexcept
{
    return totalDepth() != 0;
}

void FrameBoundaryTracker::reset() noexcept
{
    m_surfaceDepth = 0;
    m_altSecDepth = 0;
    m_dirtyWhileMarked = false;
    m_suppressNextEndPaint = false;
}

std::size_t &FrameBoundaryTracker::depth(const MarkerSource source) noexcept
{
    return source == MarkerSource::Surface ? m_surfaceDepth : m_altSecDepth;
}

std::size_t FrameBoundaryTracker::totalDepth() const noexcept
{
    return m_surfaceDepth + m_altSecDepth;
}

} // namespace remote
