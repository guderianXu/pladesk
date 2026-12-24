#include "agent/AgentAudioJitterBuffer.h"

#include <iterator>
#include <utility>

namespace remote::agent {

std::int64_t AgentAudioJitterBuffer::extend(const std::uint32_t sequence) noexcept {
    if (!m_haveHighest) {
        m_haveHighest = true;
        m_highest = sequence;
        return m_highest;
    }
    const auto delta = static_cast<std::int32_t>(sequence - static_cast<std::uint32_t>(m_highest));
    const std::int64_t extended = m_highest + delta;
    if (extended > m_highest)
        m_highest = extended;
    return extended;
}

bool AgentAudioJitterBuffer::push(AgentAudioFrame frame) {
    const std::int64_t sequence = extend(frame.sequence);
    if (m_started && sequence < m_expected) {
        ++m_late;
        return false;
    }
    if (!m_frames.emplace(sequence, std::move(frame)).second) {
        ++m_duplicates;
        return false;
    }
    while (m_frames.size() > MaximumPackets) {
        const auto newest = std::prev(m_frames.end())->first;
        const std::int64_t keepFrom = newest - static_cast<std::int64_t>(TargetPackets) + 1;
        auto stale = m_frames.begin();
        while (stale != m_frames.end() && stale->first < keepFrom)
            stale = m_frames.erase(stale);
        if (m_started && m_expected < keepFrom) {
            m_skipped += static_cast<std::uint64_t>(keepFrom - m_expected);
            m_expected = keepFrom;
        }
        if (m_frames.size() > MaximumPackets)
            m_frames.erase(m_frames.begin());
    }
    return true;
}

AgentAudioJitterBuffer::Output AgentAudioJitterBuffer::take() {
    if (!m_started) {
        if (m_frames.size() < TargetPackets)
            return {};
        m_expected = m_frames.begin()->first;
        m_started = true;
    }
    if (const auto current = m_frames.find(m_expected); current != m_frames.end()) {
        Output output;
        output.result = Result::Frame;
        output.frame = std::move(current->second);
        m_frames.erase(current);
        ++m_expected;
        return output;
    }
    if (m_frames.size() >= TargetPackets && !m_frames.empty() &&
        m_frames.begin()->first > m_expected) {
        ++m_expected;
        ++m_skipped;
        return {Result::Gap, {}};
    }
    return {};
}

void AgentAudioJitterBuffer::reset() noexcept {
    m_frames.clear();
    m_highest = 0;
    m_expected = 0;
    m_haveHighest = false;
    m_started = false;
    m_duplicates = 0;
    m_late = 0;
    m_skipped = 0;
}

} // namespace remote::agent
