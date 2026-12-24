#include "rdp/FallbackFrameCoalescer.h"

#include <algorithm>

namespace remote {

void FallbackFrameCoalescer::schedule(const TimePoint now) noexcept
{
    if (!m_pending) {
        m_pending = true;
        m_firstUpdate = now;
    }
    m_lastUpdate = now;
}

bool FallbackFrameCoalescer::consumeIfDue(const TimePoint now) noexcept
{
    if (!m_pending || now < deadline())
        return false;
    cancel();
    return true;
}

std::optional<FallbackFrameCoalescer::Duration>
FallbackFrameCoalescer::delayUntil(const TimePoint now) const noexcept
{
    if (!m_pending)
        return std::nullopt;
    return std::max(deadline() - now, Duration::zero());
}

void FallbackFrameCoalescer::cancel() noexcept
{
    m_pending = false;
    m_firstUpdate = {};
    m_lastUpdate = {};
}

FallbackFrameCoalescer::TimePoint FallbackFrameCoalescer::deadline() const noexcept
{
    return std::min(m_lastUpdate + quietWindow, m_firstUpdate + maximumLatency);
}

} // namespace remote
