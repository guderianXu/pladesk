#pragma once

#include "agent/AgentAudioProtocol.h"

#include <cstddef>
#include <cstdint>
#include <map>

namespace remote::agent {

class AgentAudioJitterBuffer final {
  public:
    enum class Result { NotReady, Frame, Gap };

    struct Output {
        Result result = Result::NotReady;
        AgentAudioFrame frame;
    };

    static constexpr std::size_t TargetPackets = 3;
    static constexpr std::size_t MaximumPackets = 24;

    [[nodiscard]] bool push(AgentAudioFrame frame);
    [[nodiscard]] Output take();
    void reset() noexcept;

    [[nodiscard]] std::size_t size() const noexcept { return m_frames.size(); }
    [[nodiscard]] std::uint64_t duplicatePackets() const noexcept { return m_duplicates; }
    [[nodiscard]] std::uint64_t latePackets() const noexcept { return m_late; }
    [[nodiscard]] std::uint64_t skippedPackets() const noexcept { return m_skipped; }

  private:
    [[nodiscard]] std::int64_t extend(std::uint32_t sequence) noexcept;

    std::map<std::int64_t, AgentAudioFrame> m_frames;
    std::int64_t m_highest = 0;
    std::int64_t m_expected = 0;
    bool m_haveHighest = false;
    bool m_started = false;
    std::uint64_t m_duplicates = 0;
    std::uint64_t m_late = 0;
    std::uint64_t m_skipped = 0;
};

} // namespace remote::agent
