#include "core/NetworkQualityMonitor.h"

namespace remote {

void NetworkQualityMonitor::reset() noexcept
{
    m_level = Level::Stable;
    m_candidate = Level::Stable;
    m_candidateCount = 0;
}

bool NetworkQualityMonitor::addSample(const Sample sample) noexcept
{
    // FreeRDP reports zero for unavailable measurements, not a healthy link.
    if (!sample.roundTripMilliseconds && !sample.bandwidthKilobitsPerSecond)
        return false;

    const Level observed = classify(sample);
    if (observed == m_level) {
        m_candidate = m_level;
        m_candidateCount = 0;
        return false;
    }

    if (observed != m_candidate) {
        m_candidate = observed;
        m_candidateCount = 1;
    } else {
        ++m_candidateCount;
    }

    // Enter a warning quickly, but require more evidence before declaring a
    // recovery. This prevents a single good sample from hiding real jitter.
    const unsigned required = observed == Level::Stable ? 3U : 2U;
    if (m_candidateCount < required)
        return false;

    m_level = observed;
    m_candidateCount = 0;
    return true;
}

NetworkQualityMonitor::Level NetworkQualityMonitor::classify(const Sample sample) noexcept
{
    const bool hasRtt = sample.roundTripMilliseconds > 0;
    const bool hasBandwidth = sample.bandwidthKilobitsPerSecond > 0;
    if ((hasRtt && sample.roundTripMilliseconds >= 350)
        || (hasBandwidth && sample.bandwidthKilobitsPerSecond < 2000)) {
        return Level::QualityReduced;
    }
    if ((hasRtt && sample.roundTripMilliseconds >= 180)
        || (hasBandwidth && sample.bandwidthKilobitsPerSecond < 5000)) {
        return Level::Degraded;
    }
    return Level::Stable;
}

} // namespace remote
