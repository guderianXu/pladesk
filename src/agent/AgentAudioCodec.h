#pragma once

#include "agent/AgentAudioProtocol.h"

#include <QByteArray>
#include <QString>

#include <memory>
#include <optional>

namespace remote::agent {

struct AgentAudioCodecStatus {
    bool available = false;
    QString backend;
    QString error;
};

// Converts fixed 48 kHz signed-16 interleaved PCM to/from bounded Opus
// packets. Platform capture/playback backends therefore share one format and
// do not each implement codec-specific resampling.
class AgentAudioCodec final {
  public:
    struct Impl;

    AgentAudioCodec();
    ~AgentAudioCodec();

    AgentAudioCodec(const AgentAudioCodec &) = delete;
    AgentAudioCodec &operator=(const AgentAudioCodec &) = delete;

    static constexpr int BytesPerSample = 2;
    static constexpr int DefaultFrameSamples = 960;
    [[nodiscard]] static constexpr bool compiled() noexcept {
#ifdef REMOTE_HAS_FFMPEG_AUDIO
        return true;
#else
        return false;
#endif
    }

    [[nodiscard]] AgentAudioCodecStatus status() const;
    [[nodiscard]] std::optional<QByteArray> encodePcm(const QByteArray &pcm,
                                                      std::uint8_t channels,
                                                      std::uint16_t sampleCount =
                                                          DefaultFrameSamples);
    [[nodiscard]] std::optional<QByteArray> decodeOpus(const QByteArray &opus,
                                                       std::uint8_t channels,
                                                       std::uint16_t sampleCount =
                                                           DefaultFrameSamples);

  private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace remote::agent
