#include "agent/AgentRtpVideoTransport.h"

#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
#include <rtc/frameinfo.hpp>
#include <rtc/track.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace remote::agent {

AgentRtpVideoTransport::AgentRtpVideoTransport(AgentTransport &dataChannelFallback,
                                                 TimestampClock timestampClock)
    : m_dataChannelFallback(dataChannelFallback),
      m_timestampClock(timestampClock ? std::move(timestampClock)
                                      : [] { return std::chrono::steady_clock::now(); }),
      m_timestampOrigin(m_timestampClock()) {}

bool AgentRtpVideoTransport::attachTrack(std::shared_ptr<rtc::Track> track) {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    if (!track)
        return false;
    std::lock_guard lock(m_mutex);
    m_track = std::move(track);
    return true;
#else
    Q_UNUSED(track)
    return false;
#endif
}

void AgentRtpVideoTransport::detachTrack() {
    std::lock_guard lock(m_mutex);
    m_track.reset();
}

std::uint32_t AgentRtpVideoTransport::nextTimestampLocked(
    const std::chrono::steady_clock::time_point now) {
    const auto elapsed = now - m_timestampOrigin;
    const auto wholeSeconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
    const auto fractional = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed - wholeSeconds);
    const auto ticks = static_cast<std::uint64_t>(wholeSeconds.count()) * VideoClockRate +
                       static_cast<std::uint64_t>(fractional.count()) * VideoClockRate /
                           static_cast<std::uint64_t>(std::nano::den);
    // The 32-bit RTP clock is specified to wrap. Do not clamp a long-lived
    // steady-clock elapsed value: truncation is the modulo-2^32 conversion.
    const auto candidate = static_cast<std::uint32_t>(ticks);
    if (!m_hasTimestamp) {
        m_hasTimestamp = true;
        m_lastTimestamp = candidate;
    } else {
        // Back-to-back submissions can have the same steady-clock tick. Keep
        // those strictly forward while preserving natural RTP wrap on later
        // clock values.
        m_lastTimestamp = candidate == m_lastTimestamp ? m_lastTimestamp + 1U : candidate;
    }
    return m_lastTimestamp;
}

AgentRtpVideoTransport::Submission AgentRtpVideoTransport::sendH264AccessUnit(
    QByteArray accessUnit, const std::vector<QByteArray> &fallbackPayloads) {
    Submission result;
    if (accessUnit.isEmpty() || accessUnit.size() < 0 ||
        static_cast<std::size_t>(accessUnit.size()) > MaximumAccessUnitBytes) {
        result.reason = Reason::InvalidAccessUnit;
        return result;
    }

    std::shared_ptr<rtc::Track> track;
    {
        std::lock_guard lock(m_mutex);
        result.rtpTimestamp = nextTimestampLocked(m_timestampClock());
        track = m_track;
    }

#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    if (track && track->isOpen()) {
        try {
            const std::uint64_t packetCountBefore =
                m_dataChannelFallback.h264OutboundRtpPackets();
            if (m_dataChannelFallback.sendH264RtpFrame(accessUnit, result.rtpTimestamp) &&
                m_dataChannelFallback.h264OutboundRtpPackets() > packetCountBefore) {
                result.route = Route::Rtp;
                result.reason = Reason::None;
                return result;
            }
            result.reason = Reason::RtpSendFailed;
        } catch (...) {
            // A failed send is intentionally not retained locally. Fall
            // through to the existing bounded DataChannel video batch.
            result.reason = Reason::RtpSendFailed;
        }
    } else if (!track) {
        result.reason = Reason::TrackUnavailable;
    } else {
        result.reason = Reason::TrackClosed;
    }
#else
    Q_UNUSED(track)
    result.reason = Reason::MediaUnavailable;
#endif

    if (m_dataChannelFallback.sendVideoBatch(fallbackPayloads)) {
        result.route = Route::DataChannel;
        return result;
    }
    result.route = Route::Rejected;
    result.reason = Reason::DataChannelRejected;
    return result;
}

} // namespace remote::agent
