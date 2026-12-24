#pragma once

#include <QtGlobal>

namespace remote {

class NetworkQualityMonitor final {
public:
    enum class Level { Stable, Degraded, QualityReduced };

    struct Sample {
        quint32 roundTripMilliseconds = 0;
        quint32 bandwidthKilobitsPerSecond = 0;
    };

    void reset() noexcept;
    [[nodiscard]] bool addSample(Sample sample) noexcept;
    [[nodiscard]] Level level() const noexcept { return m_level; }

private:
    [[nodiscard]] static Level classify(Sample sample) noexcept;

    Level m_level = Level::Stable;
    Level m_candidate = Level::Stable;
    unsigned m_candidateCount = 0;
};

} // namespace remote
