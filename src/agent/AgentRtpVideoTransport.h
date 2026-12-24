#pragma once

#include "AgentTransport.h"

#include <QByteArray>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace rtc {
class Track;
}

namespace remote::agent {

// A deliberately narrow hand-off point for encoded H.264 access units.  It
// does not negotiate a media m-line or configure a packetizer; callers hand it
// a negotiated, H.264-configured rtc::Track when media support is available.
// Until then the already-authenticated video DataChannel remains the fallback.
class AgentRtpVideoTransport final {
  public:
    using TimestampClock = std::function<std::chrono::steady_clock::time_point()>;

    static constexpr std::uint32_t VideoClockRate = 90'000;
    static constexpr std::size_t MaximumAccessUnitBytes = 1024 * 1024;

    enum class Route { Rtp, DataChannel, Rejected };
    enum class Reason {
        None,
        MediaUnavailable,
        TrackUnavailable,
        TrackClosed,
        RtpSendFailed,
        InvalidAccessUnit,
        DataChannelRejected,
    };

    struct Submission {
        Route route = Route::Rejected;
        Reason reason = Reason::InvalidAccessUnit;
        std::uint32_t rtpTimestamp = 0;
    };

    explicit AgentRtpVideoTransport(AgentTransport &dataChannelFallback,
                                    TimestampClock timestampClock = {});

    AgentRtpVideoTransport(const AgentRtpVideoTransport &) = delete;
    AgentRtpVideoTransport &operator=(const AgentRtpVideoTransport &) = delete;

    [[nodiscard]] static constexpr bool mediaAvailable() noexcept {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        return true;
#else
        return false;
#endif
    }

    // The track must already represent a negotiated H.264 media section and
    // have its RTP/SRTP media handler installed by the negotiation owner.
    // This class never queues a failed RTP frame: it immediately selects the
    // supplied DataChannel payload batch instead.
    bool attachTrack(std::shared_ptr<rtc::Track> track);
    void detachTrack();

    // fallbackPayloads are the caller's existing complete DataChannel frame
    // fragments. They are sent only if the RTP path is unavailable, unready,
    // or throws; no packet-loss or jitter value is inferred here.
    [[nodiscard]] Submission sendH264AccessUnit(
        QByteArray accessUnit, const std::vector<QByteArray> &fallbackPayloads);

  private:
    [[nodiscard]] std::uint32_t nextTimestampLocked(std::chrono::steady_clock::time_point now);

    AgentTransport &m_dataChannelFallback;
    std::mutex m_mutex;
    std::shared_ptr<rtc::Track> m_track;
    TimestampClock m_timestampClock;
    std::chrono::steady_clock::time_point m_timestampOrigin;
    std::uint32_t m_lastTimestamp = 0;
    bool m_hasTimestamp = false;
};

} // namespace remote::agent
