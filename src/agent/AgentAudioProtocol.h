#pragma once

#include <QByteArray>

#include <cstdint>
#include <optional>

namespace remote::agent {

enum class AgentAudioCodecId : std::uint8_t { Opus = 1 };

struct AgentAudioFrame {
    AgentAudioCodecId codec = AgentAudioCodecId::Opus;
    std::uint8_t channels = 2;
    std::uint16_t sampleCount = 960;
    std::uint32_t sequence = 0;
    std::uint32_t timestamp = 0;
    QByteArray payload;
};

class AgentAudioProtocol final {
  public:
    static constexpr std::uint32_t SampleRate = 48'000;
    static constexpr qsizetype MaximumPayloadBytes = 4 * 1024;
    static constexpr qsizetype HeaderBytes = 20;

    [[nodiscard]] static std::optional<QByteArray> encode(const AgentAudioFrame &frame);
    [[nodiscard]] static std::optional<AgentAudioFrame> decode(const QByteArray &packet);
    [[nodiscard]] static bool validSampleCount(std::uint16_t samples) noexcept;
};

} // namespace remote::agent
